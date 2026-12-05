// Locate an already classified game button in the unmodified current display frame.
Texture2D<float4> frame : register(t0);
RWTexture2D<float4> matches : register(u0);
cbuffer Search : register(b0) {
    uint2 seed; uint diameter; uint radius;
    uint4 rowsA; uint3 rowsB; uint hasBottomStroke; // seven packed signature rows, then the button flag
    uint index; uint2 extent; uint shoulder;
};
groupshared uint scores[256];
groupshared int2 places[256];
groupshared int2 coarse;
groupshared int2 runnerUp;
groupshared uint runnerScore;
groupshared int2 winner;
groupshared uint winnerScore;
float luma(int2 p) { return dot(frame.Load(int3(p,0)).rgb, float3(.299,.587,.114)); }
// Same label evidence as the CPU recognizer. Only needed on a tinted action.
bool hasRightLabel(int2 c, int d) {
    // A status badge may sit between the button and the text.
    int step=max(1,d/16);
    int2 topLeft=c-d/2;
    int from=topLeft.x+d+step, to=min(int(extent.x),from+3*d);
    uint edges=0;
    [loop] for(int y=topLeft.y+d/4;y<topLeft.y+3*d/4;y+=step) {
        [loop] for(int x=from+step;x<to;x+=step) {
            float light=luma(int2(x,y));
            if(light>170./255. && light-luma(int2(x-step,y))>85./255.) {
                if(++edges>=5) return true;
            }
        }
    }
    return false;
}
bool matchesPromptColor(int2 c, int d) {
    int a=(int)round(.34*d), b=(int)round(.14*d);
    float3 paper[8];
    uint neutral=0;
    [unroll] for (uint i=0;i<8;++i) {
        int2 off=(i&4 ? int2(a,b) : int2(b,a))*int2(i&1 ? 1 : -1,i&2 ? 1 : -1);
        float3 rgb=frame.Load(int3(c+off,0)).rgb;
        paper[i]=rgb;
        neutral+=max(rgb.r,max(rgb.g,rgb.b))-min(rgb.r,min(rgb.g,rgb.b))<=12.01/255.;
    }
    if(neutral>=3) return true;
    bool bumper=shoulder==1;
    if(!hasBottomStroke && !bumper) return false;
    // A bumper has a vertical letter stem to the left of the center.
    int2 stroke=bumper ? int2(-1,0) : int2(0,1);
    float3 ink=frame.Load(int3(c+stroke*(int)round(.16*d),0)).rgb;
    [unroll] for(uint j=1;j<=4;++j) {
        float3 rgb=frame.Load(int3(c+stroke*(int)round((.16+.04*j)*d),0)).rgb;
        if(dot(rgb-ink,float3(.299,.587,.114))<0) ink=rgb;
    }
    uint matching=0;
    [unroll] for(uint k=0;k<8;++k) {
        float3 rgb=paper[k], delta=rgb-ink;
        float low=min(delta.r,min(delta.g,delta.b)), high=max(delta.r,max(delta.g,delta.b));
        matching+=low>=64./255. && 3*(high-low)<=low &&
                  4*min(rgb.r,min(rgb.g,rgb.b))>=3*max(rgb.r,max(rgb.g,rgb.b));
    }
    if(matching<3) return false;
    return hasRightLabel(c,d);
}
float shopChroma(int2 c, int2 axis, int d, float radiusFraction) {
    float3 rgb=frame.Load(int3(c+axis*(int)round(d*radiusFraction),0)).rgb;
    return min(rgb.g,rgb.b)-rgb.r;
}
// Match the CPU's POI veto on the final candidate: a fresh camera frame may
// have moved a genuine action's seed over a nearby shop marker.
bool hasShopRing(int2 c, int d) {
    int arcs=0;
    static const int2 axes[4]={int2(1,0),int2(-1,0),int2(0,1),int2(0,-1)};
    [unroll] for (int i=0;i<4;++i) {
        int2 axis=axes[i];
        if (any(c+axis*d<0) || any(c+axis*d>=int2(extent))) continue;
        float peak=max(max(shopChroma(c,axis,d,.65),shopChroma(c,axis,d,.73)),
                       max(shopChroma(c,axis,d,.80),shopChroma(c,axis,d,.88)));
        float outside=max(0.,max(shopChroma(c,axis,d,.58),shopChroma(c,axis,d,.98)));
        arcs+=peak>outside+35./255.;
    }
    return arcs>=3;
}
float referenceAt(int x, int y) {
    uint row=y<4 ? rowsA[y] : rowsB[y-4];
    return ((row>>(4*x))&15)/15.;
}
float matchAt(int2 c, int d) {
    if (any(c < d/2+2) || any(c >= int2(extent)-d/2-2)) return 1;
    // The native light disk has a dark keyline. Text and flat bright backgrounds
    // fail these cheap probes before the inner glyph needs to be read.
    int a=max(1,(int)round(d*.42)), b=max(a+1,(int)round(d*.54));
    int ay=shoulder==1 ? (int)round(d*.30) : a, by=shoulder==1 ? (int)round(d*.43) : b;
    float4 inner=float4(luma(c+int2(a,0)),luma(c-int2(a,0)),luma(c+int2(0,ay)),luma(c-int2(0,ay)));
    float4 outer=float4(luma(c+int2(b,0)),luma(c-int2(b,0)),luma(c+int2(0,by)),luma(c-int2(0,by)));
    if (dot(float4(inner-outer>.085),float4(1,1,1,1))<2) {
        // A dark disabled button can have a one-pixel keyline against bright scenery.
        b=(int)round(d*.50); by=shoulder==1 ? (int)round(d*.39) : b;
        outer=min(outer,float4(luma(c+int2(b,0)),luma(c-int2(b,0)),luma(c+int2(0,by)),luma(c-int2(0,by))));
    }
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

// Recheck the winning position on this displayed frame. A cached seed can
// land on adjacent lettering after the camera moves. Allow two transitions
// across the paper band for a partially shaded button, as in the CPU scan.
bool hasButtonFace(int2 center, int d) {
    static const float2 rays[4] = {float2(1,0),float2(.9239,.3827),float2(.7071,.7071),float2(.3827,.9239)};
    int margin=(int)ceil(.56*d);
    if (any(center<margin) || any(center>=int2(extent)-margin)) return false;
    float first=0, previous=0, peak=0, variation=0, largest=0, second=0;
    uint rim=0;
    [unroll] for (uint i=0;i<16;++i) {
        float2 ray=rays[i%4];
        if (i&4) ray=float2(-ray.y,ray.x);
        ray*=i&8 ? -d : d;
        float paper=max(luma(center+int2(round(.38*ray))),luma(center+int2(round(.42*ray))));
        float edge=min(luma(center+int2(round(.49*ray))),min(luma(center+int2(round(.525*ray))),luma(center+int2(round(.55*ray)))));
        rim+=paper-edge>20./255.;
        peak=max(peak,paper);
        float jump=i==0 ? 0 : abs(paper-previous);
        second=max(second,min(largest,jump)); largest=max(largest,jump); variation+=jump;
        if (i==0) first=paper;
        previous=paper;
    }
    float jump=abs(first-previous);
    second=max(second,min(largest,jump)); largest=max(largest,jump);
    return rim>=9 && variation+jump-largest-second < peak*(rim>=14 ? 2.85 : 1.65);
}

// Measure the perimeter of the native disk on the current presentation frame.
// The glyph match supplies only a search center. Opposite 45-degree edge pairs
// locate the disk independently of the sampling phase of that glyph.
bool fitCorners(int2 center, int d, out float3 face) {
    face=0;
    int first=(int)round(.297*d), last=(int)round(.396*d);
    float4 crossing=0;
    [unroll] for (uint q=0;q<4;++q) {
        int2 s=int2((q&1)?1:-1,(q&2)?1:-1);
        int2 ex=int2(s.x,0), ey=int2(0,s.y);
        float sum=0, moment=0, strength=0;
        for (int k=first;k<=last;++k) {
            int2 p=center+s*k;
            float normal=luma(p-s)-luma(p+s);
            float tangent=luma(p-ex+ey)-luma(p+ex-ey);
            float gx=normal+tangent+2*(luma(p-ex)-luma(p+ex));
            float gy=normal-tangent+2*(luma(p-ey)-luma(p+ey));
            float evidence=min(gx,gy);
            if (evidence>.46*max(gx,gy)) {
                float weight=max(evidence,0);
                strength=max(strength,weight);
                moment+=k*weight;
                sum+=weight;
            }
        }
        if (strength>41./255.) crossing[q]=moment/sum;
    }
    if (dot(float4(crossing>0),float4(1,1,1,1))<3) return false;
    bool descending=crossing.x>0 && crossing.w>0;
    bool ascending=crossing.y>0 && crossing.z>0;
    float span=descending && ascending ? dot(crossing,float4(.5,.5,.5,.5)) :
        descending ? crossing.x+crossing.w : crossing.y+crossing.z;
    // A silhouette may obscure one corner. The complete opposite pair still
    // measures the diameter and determines the missing crossing.
    float se=descending ? crossing.w-crossing.x :
        crossing.w>0 ? 2*crossing.w-span : span-2*crossing.x;
    float ne=ascending ? crossing.y-crossing.z :
        crossing.y>0 ? 2*crossing.y-span : span-2*crossing.z;
    face=float3(float2(center)+.5+.5*float2(se+ne,se-ne),span*1.41421356);
    return true;
}

float stripLuma(int2 pixel, int2 along) {
    return luma(pixel-along)+2*luma(pixel)+luma(pixel+along);
}
// A narrow strip across each axis gives the antialiased edge position between
// texel centers. It is independent of which corner supplied the initial fit.
float4 axisCrossings(float3 face) {
    int2 c=int2(floor(face.xy));
    int r=(int)round(face.z*.5);
    float4 crossings=0;
    if(any(c<r+4) || any(c>=int2(extent)-r-4)) return crossings;
    [unroll] for (uint i=0;i<4;++i) {
        int2 axis=i<2 ? int2(1,0) : int2(0,1);
        int2 dir=(i&1) ? axis : -axis;
        int2 across=axis.yx;
        r=(int)round(face.z*(shoulder==1 && i>=2 ? .39 : .50));
        float a=stripLuma(c+dir*(r-3),across), sum=0, moment=0;
        [unroll] for (int k=-3;k<=2;++k) {
            float b=stripLuma(c+dir*(r+k+1),across);
            float edge=max(0,a-b);
            sum+=edge; moment+=edge*(r+k+.5);
            a=b;
        }
        if (sum>.32) crossings[i]=moment/sum;
    }
    return crossings;
}

bool locateFace(int2 center, int d, out float3 face) {
    face=0;
    if (shoulder) {
        face=float3(float2(center)+.5,d);
        float4 edges=axisCrossings(face);
        float width=edges.x+edges.y, height=edges.z+edges.w;
        float2 ratio=shoulder==1 ? float2(.64,.91) : float2(.85,1.17);
        if (any(edges<=0) || width<.88*d || width>1.12*d || height<ratio.x*width || height>ratio.y*width)
            return false;
        face.xy+=.5*float2(edges.y-edges.x,edges.w-edges.z);
        face.z=width;
        return true;
    }
    if (!fitCorners(center,d,face)) return false;
    // A growing prompt can have a larger paper disk than the last CPU sample.
    if (!hasButtonFace(int2(floor(face.xy)),(int)round(face.z)) && !hasButtonFace(center,d)) return false;
    float4 edges=axisCrossings(face);
    float2 origin=floor(face.xy)+.5;
    if (all(edges.xy>0)) face.x=origin.x+.5*(edges.y-edges.x);
    if (all(edges.zw>0)) face.y=origin.y+.5*(edges.w-edges.z);
    if (all(edges>0)) face.z=dot(edges,float4(.5,.5,.5,.5));
    return true;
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
        if(distinct && (verified || (!shoulder && score<14400))) {
            float3 face;
            if(locateFace(center,diameter,face)) {
                int2 fitted=int2(floor(face.xy));
                int size=(int)round(face.z);
                if ((verified || matchAt(fitted,size)<8800./65535.) && matchesPromptColor(fitted,size) &&
                    (shoulder || !hasShopRing(fitted,size))) {
                    found=float4(face,1);
                    storeAppearance(fitted,size);
                }
            }
        }
        matches[uint2(index,0)]=found;
    }
}
