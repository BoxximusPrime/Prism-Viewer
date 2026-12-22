Texture2D<uint> selection : register(t0);
Texture2D<float> selectedDepth : register(t1);
Texture2D<float> sceneDepth : register(t2);
// The selection's arrival (Renderer::draw, the outline): `unproject` takes a pixel and the selection's depth back to
// eye-relative space; `sphere` bounds what was selected (eye-relative centre, radius); `arrival` is x how far through
// (0 to 1, 1 or more when done), y a clock in seconds, zw where the colours run round on screen (the pointer, else the
// selection's centre); `origin.xy` the pointer as the selection began, where the light starts when it is over the selection.
// `sight`: what is further than w from xyz (the head, eye-relative) has no outline (RLV's @camdraw...); w 0 for no limit.
cbuffer Selection : register(b0) { row_major float4x4 unproject; float4 sphere; float4 arrival; float4 origin; float4 sight; };

// The scene's depth is drawn with the temporal antialiasing jitter and the selection's without it, so a
// pixel is only hidden by what covers its whole 3x3 neighbourhood. Comparing single pixels flips at
// silhouettes and on sloped faces from frame to frame, and the outline flickers.
float farthestScene(int2 p,uint width,uint height) {
    float depth=0;
    [unroll] for(int y=-1;y<=1;++y) [unroll] for(int x=-1;x<=1;++x)
        depth=max(depth,sceneDepth.Load(int3(clamp(p+int2(x,y),int2(0,0),int2(width-1,height-1)),0)));
    return depth;
}
bool hidden(int2 p,float depth,uint width,uint height) {
    if(sight.w<=0)return false;
    float4 at=mul(float4((p.x+.5)/width*2-1,1-(p.y+.5)/height*2,depth,1),unproject);
    return length(at.xyz/at.w-sight.xyz)>sight.w;
}
float3 spectrum(float hue) {return saturate(abs(frac(hue+float3(0,2./3,1./3))*6-3)-1);}

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    return float4(id==2 ? 3 : -1,id==1 ? 3 : -1,0,1);
}

// The selection's arrival, after the rez effect's band of split light: a shell of spectral light swells out
// through the selected object from the point clicked (its middle when the pointer was not on it) and leaves at its edges, with a short white flash; the outline
// starts wide in colours running round it and draws in to its usual width and colour.
float4 ps_main(float4 position : SV_Position) : SV_Target {
    int2 p=int2(position.xy);
    uint center=selection.Load(int3(p,0));
    uint width,height;selection.GetDimensions(width,height);
    float scene=farthestScene(p,width,height),depth=scene;
    if(center!=0)depth=min(depth,selectedDepth.Load(int3(p,0)));
    float t=saturate(arrival.x),clock=arrival.y;
    bool live=arrival.x<1;
    float ease=1-(1-t)*(1-t)*(1-t);
    int reach=live ? 5+int(round(4*(1-ease))) : 5;
    float2 around=position.xy-arrival.zw;
    float hue=atan2(around.y,around.x)/6.2831853+clock*.6;
    const int2 offsets[8]={int2(-1,0),int2(1,0),int2(0,-1),int2(0,1),
                           int2(-1,-1),int2(1,-1),int2(-1,1),int2(1,1)};
    for(int radius=1;radius<=9;++radius) {
        if(radius>reach)break;
        [unroll] for(int i=0;i<8;++i) {
            int stepSize=i<4 ? radius : (radius*181+128)/256;
            int2 q=clamp(p+offsets[i]*stepSize,int2(0,0),int2(width-1,height-1));
            uint id=selection.Load(int3(q,0));
            if(id==0 || id==center)continue;
            float sampleDepth=selectedDepth.Load(int3(q,0));
            if(sampleDepth>min(depth,farthestScene(q,width,height))+0.000001 || hidden(q,sampleDepth,width,height))continue;
            if(radius==reach)return float4(.018,.023,.03,1);
            float3 usual=(id&0x80000000u)!=0 ? float3(1,1,0) : float3(0,0.3,1);
            if(!live)return float4(usual,1);
            return float4(lerp(spectrum(hue)*.5+.05,usual,smoothstep(.35,1,t)),1);
        }
    }
    // Inside the selection, where it is seen.
    if(!live || center==0)discard;
    float own=selectedDepth.Load(int3(p,0));
    if(own>scene+0.000001 || hidden(p,own,width,height))discard;
    float2 ndc=float2((p.x+.5)/width*2-1,1-(p.y+.5)/height*2);
    float4 at=mul(float4(ndc,own,1),unproject);
    // From the surface point under the pointer, reaching as far as the selection's far side.
    float3 start=sphere.xyz;float extent=sphere.w;
    int2 o=int2(origin.xy);
    if(origin.x>=0 && o.x<int(width) && o.y>=0 && o.y<int(height) && selection.Load(int3(o,0))!=0) {
        float4 from=mul(float4((o.x+.5)/width*2-1,1-(o.y+.5)/height*2,selectedDepth.Load(int3(o,0)),1),unproject);
        start=from.xyz/from.w;extent=length(start-sphere.xyz)+sphere.w;
    }
    float r=length(at.xyz/at.w-start)/max(extent,.01);
    float front=ease*1.3,d=(r-front)/.16;
    float3 light=spectrum(.7-r*.55+clock*.15)*exp(-d*d)*.38*saturate((1-t)*5);
    light+=float3(1,.97,.9)*.065*(1-ease)*(1-ease);
    float a=saturate(max(light.r,max(light.g,light.b)));
    if(a<.004)discard;
    return float4(light/a,a);
}
