// Locate an already classified game button in the unmodified current display frame.
Texture2D<float4> frame : register(t0);
RWTexture2D<float4> matches : register(u0);
cbuffer Search : register(b0) {
    uint2 seed; uint diameter; uint radius;
    uint4 rowsA; uint4 rowsB; // 7x7 normalized face signature, one nibble per sample
    uint index; uint2 extent; uint reserved;
};
groupshared uint scores[256];
groupshared int2 places[256];
groupshared int2 coarse;
groupshared int2 runnerUp;
groupshared uint runnerScore;
groupshared int2 winner;
groupshared uint winnerScore;
float luma(int2 p) { return dot(frame.Load(int3(p,0)).rgb, float3(.299,.587,.114)); }
float referenceAt(int x, int y) {
    uint row=y<4 ? rowsA[y] : rowsB[y-4];
    return ((row>>(4*x))&15)/15.;
}
float matchAt(int2 c, int d) {
    if (any(c < d/2+2) || any(c >= int2(extent)-d/2-2)) return 1;
    // The native light disk has a dark keyline. Text and flat bright backgrounds
    // fail these cheap probes before the inner glyph needs to be read.
    int a=max(1,(int)round(d*.42)), b=max(a+1,(int)round(d*.54));
    float4 inner=float4(luma(c+int2(a,0)),luma(c-int2(a,0)),luma(c+int2(0,a)),luma(c-int2(0,a)));
    float4 outer=float4(luma(c+int2(b,0)),luma(c-int2(b,0)),luma(c+int2(0,b)),luma(c-int2(0,b)));
    if (dot(float4(inner-outer>.085),float4(1,1,1,1))<2) return 1;
    float samples[49]; float lo=1, hi=0;
    float4 darkest=1, lightest=0, refLow=1, refHigh=0;
    [unroll] for (int y=-3;y<=3;++y) [unroll] for (int x=-3;x<=3;++x) {
        if (x*x+y*y>12) continue;
        float v=luma(c+int2(x*d/9,y*d/9));
        samples[(y+3)*7+x+3]=v; lo=min(lo,v); hi=max(hi,v);
        uint q=(x>0)+2*(y>0);
        float ref=referenceAt(x+3,y+3);
        refLow[q]=min(refLow[q],ref); refHigh[q]=max(refHigh[q],ref);
        darkest[q]=min(darkest[q],v); lightest[q]=max(lightest[q],v);
    }
    if (hi-lo<.125) return 1;
    float e=0, localError=0;
    float4 inverseRange=1/max(lightest-darkest,.125);
    float4 inverseReference=1/max(refHigh-refLow,.125);
    [unroll] for (int j=0;j<7;++j) {
        [unroll] for (int i=0;i<7;++i) {
            if ((i-3)*(i-3)+(j-3)*(j-3)>12) continue;
            float expected=referenceAt(i,j), value=samples[j*7+i];
            e+=abs((value-lo)/(hi-lo)-expected);
            uint q=(i>3)+2*(j>3);
            localError+=abs((value-darkest[q])*inverseRange[q]-(expected-refLow[q])*inverseReference[q]);
        }
    }
    // An actor can dim just one side of a still legible prompt. Use the local
    // fit only when each sector contains its own visible ink and face.
    if (all(lightest-darkest>.125) && all(refHigh-refLow>.125)) e=min(e,localError+.55);
    return e/37.;
}

float3 faceBand(int2 center, int d, float2 direction) {
    // The sampled disk can be a pixel off-center. A radial pair avoids
    // taking the black outline (or the tip of the printed glyph) as paint.
    float3 a=frame.Load(int3(center+int2(round(direction*(.35*d))),0)).rgb;
    float3 b=frame.Load(int3(center+int2(round(direction*(.40*d))),0)).rgb;
    return max(a,b);
}
void storeAppearance(int2 center, int d) {
    // Read the unprinted band between the symbol and its rim. In a shaded
    // quadrant the reference can contain no "white" samples at all.
    [unroll] for (int q=0;q<4;++q) {
        int2 direction=int2((q&1)?1:-1,(q&2)?1:-1);
        float3 a=faceBand(center,d,direction*float2(.94,.34));
        float3 b=faceBand(center,d,direction*float2(.71,.71));
        float3 c=faceBand(center,d,direction*float2(.34,.94));
        float3 paint=max(min(a,b),min(max(a,b),c));
        float ink=1; float3 brightest=0, nextBrightest=0;
        [unroll] for (int j=0;j<=3;++j) [unroll] for (int i=0;i<=3;++i) {
            if (i*i+j*j>12) continue;
            int2 offset=int2(i,j)*direction;
            float3 color=frame.Load(int3(center+offset*d/9,0)).rgb;
            ink=min(ink,dot(color,float3(.299,.587,.114)));
            if (i && j) {
                nextBrightest=max(nextBrightest,min(brightest,color));
                brightest=max(brightest,color);
            }
        }
        // If the annulus hit a black stroke or rim, two independent interior
        // samples must corroborate the brighter face before restoring it.
        if (dot(paint,float3(.299,.587,.114)) < .4*dot(nextBrightest,float3(.299,.587,.114)))
            paint=nextBrightest;
        matches[uint2(index,1+q)]=float4(paint,ink);
    }
}

// At a known nearby target, verify the polarity of the strokes as a second
// measure when a character's silhouette cuts across the face. Missing buttons
// and lookalikes must still produce the expected dark-to-light transitions.
bool hasStrokes(int2 center, int d) {
    uint edges=0, agreed=0;
    [unroll] for (int y=-3;y<=3;++y) [unroll] for (int x=-3;x<=3;++x) {
        if (x*x+y*y>12) continue;
        int2 a=int2(x,y);
        float ref=referenceAt(x+3,y+3);
        [unroll] for(int axis=0;axis<2;++axis) {
            int2 b=a+(axis==0 ? int2(1,0) : int2(0,1));
            if (dot(b,b)>12 || any(b>3)) continue;
            float gradient=referenceAt(b.x+3,b.y+3)-ref;
            if (abs(gradient)<.59) continue;
            float contrast=luma(center+b*d/9)-luma(center+a*d/9);
            edges++;
            if (contrast*sign(gradient)>.065) agreed++;
        }
    }
    return edges>=6 && agreed*5>=edges*4;
}
uint rankAt(int2 c,int d) {
    // Distance is only a tie breaker between equally good pixel matches.
    return (uint)round(matchAt(c,d)*65535)*65536u + min(65535u,(uint)dot(float2(c-int2(seed)),float2(c-int2(seed))));
}
void reduce(uint lane) {
    GroupMemoryBarrierWithGroupSync();
    for(uint n=128;n;n>>=1) {
        if(lane<n && scores[lane+n]<scores[lane]) { scores[lane]=scores[lane+n]; places[lane]=places[lane+n]; }
        GroupMemoryBarrierWithGroupSync();
    }
}
[numthreads(16,16,1)]
void main(uint3 tid:SV_GroupThreadID,uint lane:SV_GroupIndex) {
    int step=max(2,(int)diameter/12);
    uint best=0xffffffff, second=0xffffffff; int2 at=seed, alt=seed;
    for(int y=-int(radius)+int(tid.y)*step;y<=int(radius);y+=16*step)
        for(int x=-int(radius)+int(tid.x)*step;x<=int(radius);x+=16*step) {
            int2 c=int2(seed)+int2(x,y); uint score=rankAt(c,diameter);
            if(score<best){second=best;alt=at;best=score;at=c;}
            else if(score<second){second=score;alt=c;}
        }
    scores[lane]=best; places[lane]=at; reduce(lane);
    if(lane==0) coarse=places[0];
    GroupMemoryBarrierWithGroupSync();
    if(length(float2(at-coarse))<=diameter*.8){at=alt;best=second;}
    scores[lane]=length(float2(at-coarse))>diameter*.8 ? best : 0xffffffff;
    places[lane]=at;reduce(lane);
    if(lane==0){runnerUp=places[0];runnerScore=scores[0]>>16;}
    GroupMemoryBarrierWithGroupSync();
    // Re-evaluate the sub-grid center. Sampling always uses this same frame.
    int2 c=coarse+int2(tid.xy)-8; uint fine=rankAt(c,diameter);
    scores[lane]=fine;places[lane]=c;reduce(lane);
    if(lane==0){winner=places[0];winnerScore=scores[0]>>16;}
    GroupMemoryBarrierWithGroupSync();
    // Two similar buttons can occupy different phases of the coarse grid. Compare
    // their refined scores before choosing, so crossing prompts cannot trade labels.
    if(runnerScore<20000){
        int2 other=runnerUp+int2(tid.xy)-8;
        scores[lane]=rankAt(other,diameter); places[lane]=other;reduce(lane);
    }
    if(lane==0){
        uint alternative=runnerScore<20000 ? (scores[0]>>16) : 65535;
        uint score=min(winnerScore,alternative);
        int2 center=winnerScore<=alternative ? winner : places[0];
        bool distinct=max(winnerScore,alternative)>score+2000;
        if (!distinct) {
            // Stacked action lists can show the same button on two separate rows.
            // Keep an already aligned row only when the other hit is clearly farther away.
            float a=length(float2(winner-int2(seed))), b=length(float2(places[0]-int2(seed)));
            distinct=min(a,b)<diameter*.45 && max(a,b)>diameter*1.2;
            center=a<b ? winner : places[0];
            score=a<b ? winnerScore : alternative;
        }
        float4 found=0;
        bool verified=score<8800;
        if (!verified && distinct && score<14400 && length(float2(center-int2(seed)))<diameter*.85)
            verified=hasStrokes(center,diameter);
        if(verified && distinct) {
            found=float4(float2(center)+.5,diameter,1);
            storeAppearance(center,diameter);
        }
        matches[uint2(index,0)]=found;
    }
}
