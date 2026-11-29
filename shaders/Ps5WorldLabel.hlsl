// Only the opaque interior of the native face is redrawn; the hold ring stays in the video.
Texture2D<float4> matches : register(t0);
cbuffer Label : register(b0) {
    float2 scale; float2 origin;
    uint index; uint key;
};
float4 vsMain(uint id:SV_VertexID):SV_Position {
    return float4(float2((id<<1)&2,id&2)*float2(2,-2)+float2(-1,1),0,1);
}
float stroke(float2 p,float2 a,float2 b){
    float2 v=b-a;return length(p-a-v*saturate(dot(p-a,v)/dot(v,v)));
}
float glyph(float2 p){
    if(key==9) {
        float t=min(stroke(p,float2(-.34,-.19),float2(-.10,-.19)),stroke(p,float2(-.22,-.19),float2(-.22,.18)));
        float a=min(abs(length(p-float2(0,.068))-.091),stroke(p,float2(.09,-.025),float2(.09,.17)));
        float b=min(abs(length(p-float2(.255,.068))-.091),stroke(p,float2(.164,-.20),float2(.164,.16)));
        return min(t,min(a,b));
    }
    if(key==0) return min(stroke(p,float2(-.18,-.30),float2(-.18,.30)),
        min(stroke(p,float2(-.18,-.30),float2(.19,-.30)),stroke(p,float2(-.18,-.025),float2(.12,-.025))));
    if(key==1) return min(stroke(p,float2(-.24,-.30),float2(.24,-.30)),stroke(p,float2(0,-.30),float2(0,.30)));
    if(key==2) return min(stroke(p,float2(-.21,-.29),float2(.21,.29)),stroke(p,float2(.21,-.29),float2(-.21,.29)));
    if(key==3) return min(stroke(p,float2(-.32,.09),float2(.32,.09)),stroke(abs(float2(p.x,0))+float2(0,p.y),float2(.32,-.10),float2(.32,.09)));
    float2 q=float2(p.x,abs(p.y));
    float back=min(stroke(q,float2(-.37,0),float2(-.14,.22)),min(stroke(q,float2(-.14,.22),float2(.34,.22)),stroke(q,float2(.34,0),float2(.34,.22))));
    return min(back,min(stroke(p,float2(-.04,-.085),float2(.14,.085)),stroke(p,float2(.14,-.085),float2(-.04,.085))));
}
float4 psMain(float4 pos:SV_Position):SV_Target {
    float4 hit=matches.Load(int3(index,0,0));
    if(hit.w==0) discard;
    float2 p=((pos.xy-origin)/scale-hit.xy)/hit.z;
    if(key==9) {
        if(any(abs(p)>float2(.41,.275))) discard;
    } else if(dot(p,p)>.45*.45) discard;
    float2 blend=smoothstep(-.17,.17,p);
    float4 upper=lerp(matches.Load(int3(index,1,0)),matches.Load(int3(index,2,0)),blend.x);
    float4 lower=lerp(matches.Load(int3(index,3,0)),matches.Load(int3(index,4,0)),blend.x);
    float4 paint=lerp(upper,lower,blend.y);
    float d=glyph(p), aa=max(fwidth(d)*.6,.004), weight=key<=2?.052:.031;
    return float4(lerp(paint.aaa,paint.rgb,smoothstep(weight-aa,weight+aa,d)),1);
}
