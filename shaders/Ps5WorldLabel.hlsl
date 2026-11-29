// Only the opaque interior of the native face is redrawn; the hold ring stays in the video.
Texture2D<float4> matches : register(t0);
cbuffer Label : register(b0) {
    float2 scale; float2 origin;
    uint index; uint key; uint face;
};
float4 vsMain(uint id:SV_VertexID):SV_Position {
    return float4(float2((id<<1)&2,id&2)*float2(2,-2)+float2(-1,1),0,1);
}
float stroke(float2 p,float2 a,float2 b){
    float2 v=b-a;return length(p-a-v*saturate(dot(p-a,v)/dot(v,v)));
}
float glyph(float2 p){
    if(key==6) { // C for a right-stick click. Round off both ends of the open arc.
        float2 q=float2(p.x,abs(p.y));
        float2 tip=float2(.8,.6)*.25;
        return q.y*.8 < q.x*.6 ? length(q-tip) : abs(length(q)-.25);
    }
    if(key==12 || key==16 || key==10 || key==14) { // Mouse1/2 and WheelUp/Down
        if(key==12) p.x=-p.x;
        if(key==10) p.y=-p.y;
        float2 box=abs(p)-float2(.07,.16);
        float body=abs(length(max(box,0))+min(max(box.x,box.y),0)-.10);
        if(key==12 || key==16) {
            float divider=stroke(p,float2(-.16,-.025),float2(.16,-.025));
            if(p.x>=0 && p.y<-.025 && length(max(box,0))<.10) return 0;
            return min(body,divider);
        }
        return min(body,min(stroke(p,float2(0,-.13),float2(0,.11)),
                            stroke(float2(abs(p.x),p.y),float2(0,.11),float2(.08,.035))));
    }
    if(key==11) { // W, throttle in driving mode
        float2 q=float2(abs(p.x),p.y);
        return min(stroke(q,float2(.24,-.20),float2(.14,.20)),stroke(q,float2(.14,.20),float2(0,-.10)));
    }
    if(key==15) { // S, brake in driving mode
        float top=stroke(p,float2(.15,-.19),float2(-.13,-.19));
        float bottom=stroke(p,float2(-.15,.19),float2(.13,.19));
        return min(min(top,bottom),min(stroke(p,float2(-.13,-.19),float2(-.14,-.055)),
            min(stroke(p,float2(-.14,-.055),float2(.14,.055)),stroke(p,float2(.14,.055),float2(.13,.19)))));
    }
    if(key==9) {
        float t=min(stroke(p,float2(-.34,-.19),float2(-.10,-.19)),stroke(p,float2(-.22,-.19),float2(-.22,.18)));
        float a=min(abs(length(p-float2(0,.068))-.091),stroke(p,float2(.09,-.025),float2(.09,.17)));
        float b=min(abs(length(p-float2(.255,.068))-.091),stroke(p,float2(.164,-.20),float2(.164,.16)));
        return min(t,min(a,b));
    }
    if(key==0 || key==7) { // Interaction before or during a conversation.
        float f=min(stroke(p,float2(-.18,-.30),float2(-.18,.30)),
            min(stroke(p,float2(-.18,-.30),float2(.19,-.30)),stroke(p,float2(-.18,-.025),float2(.12,-.025))));
        return key==7 ? min(f,stroke(p,float2(-.18,.30),float2(.19,.30))) : f;
    }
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
    if(face!=0) {
        // The last digit reaches into the flat sides of a trigger face.
        float halfWidth=face==2 && abs(p.y)<.25 ? .445 : .41;
        if(any(abs(p)>float2(halfWidth,face==1 ? .275 : .30))) discard;
    } else if(dot(p,p)>.45*.45) discard;
    float2 blend=smoothstep(-.17,.17,p);
    float4 upper=lerp(matches.Load(int3(index,1,0)),matches.Load(int3(index,2,0)),blend.x);
    float4 lower=lerp(matches.Load(int3(index,3,0)),matches.Load(int3(index,4,0)),blend.x);
    float4 paint=lerp(upper,lower,blend.y);
    float d=glyph(p), aa=max(fwidth(d)*.6,.004), weight=(key<=2 || key==6 || key==7)?.052:.031;
    return float4(lerp(paint.aaa,paint.rgb,smoothstep(weight-aa,weight+aa,d)),1);
}
