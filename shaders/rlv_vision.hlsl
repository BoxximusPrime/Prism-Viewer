// RLV's effects on the finished picture (doc/rlv.md, renderer_rlv.cpp): vision spheres, each a strength by distance from a
// point, and the overlay stretched over the view. The picture is read and written as it is displayed, so a grey of half
// strength over white is half white, as scripts expect. Pixels are the window's, whatever size the scene is drawn at.
#include "oit.hlsli"
struct Sphere {
    float3 centre;uint mode;          // relative to the eye
    float nearest,farthest,value_near,value_far;
    float4 param;
    uint extend,shells;uint2 unused;
};
cbuffer Vision : register(b0) {
    row_major float4x4 inverse;       // clip space without jitter to eye-relative positions
    float2 size,depth_size;           // the picture's, and the scene's that has the depth
    float2 jitter;                    // how far the scene was drawn off its place, in its own pixels
    uint count;                       // spheres; only the first can be other than a blend
    uint smooth;                      // 1: the depth moves with the jitter, so its edges are averaged
    uint2 axis;                       // variable blur: which way this pass goes
    uint lists,hdr;                   // whether there are blended layers; whether alpha hides light past white
    Sphere spheres[8];
};
Texture2D<float4> scene : register(t0);
Texture2D<float> depth : register(t1);
Texture2D<uint> heads : register(t2);
StructuredBuffer<OitNode> nodes : register(t3);
SamplerState linear_clamp : register(s0);

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    return float4(id==1 ? 3 : -1,id==2 ? -3 : 1,0,1);
}
float strength_at(Sphere s,float3 position,bool sky) {
    float d=sky ? 1e30 : length(position-s.centre);
    if(d<s.nearest)return (s.extend&2)!=0 ? s.value_near : 0;
    if(d>s.farthest)return (s.extend&1)!=0 ? s.value_far : 0;
    float span=s.farthest-s.nearest;
    float t=span>0 ? (d-s.nearest)/span : 1;
    // Forty shells one behind another, each a little denser than the last: what gets through falls as exp(-20 t^2).
    if(s.shells!=0)t=(1-exp(-20*t*t))/(1-exp(-20.));
    return lerp(s.value_near,s.value_far,t);
}
// The strength of every sphere at one of the depth's pixels: that of the solid surface there, and of the blended layers
// (hair, glass) before it by how much of each is seen.
void strengths_at(int2 pixel,inout float total[8],float weight) {
    float z=depth.Load(int3(pixel,0));
    float2 uv=(float2(pixel)+.5-jitter)/depth_size;
    bool sky=z>=1; // infinitely far; only its direction is used
    float4 far=mul(float4(uv.x*2-1,1-uv.y*2,sky ? .5 : z,1),inverse);
    float3 position=far.xyz/far.w;
    uint s;float back[8],value[8];
    for(s=0;s<8;++s)back[s]=value[s]=0;
    [loop] for(s=0;s<count;++s) {back[s]=strength_at(spheres[s],position,sky);if(spheres[s].mode==4)back[s]=float(back[s]!=0);value[s]=back[s];}
    if(lists!=0) {
        OitLayers layers=oit_layers(heads,nodes);
        uint stored=min(oit_stored(heads,layers,uint2(pixel)),12);
        if(stored!=0) {
            float away[12],seen[12];float3 ray=normalize(position);float solid=sky ? 1e30 : length(position)*1.0001;uint i,j;float through=1;
            for(i=0;i<stored;++i) {
                OitNode node=nodes[oit_node(layers,uint2(pixel),i)];
                away[i]=abs(node.depth);seen[i]=away[i]<solid ? saturate(f16tof32(node.ba>>16)) : 0;
            }
            float cover[12]=seen;
            for(i=0;i<stored;++i) {
                for(j=0;j<stored;++j)if(away[j]<away[i] || (away[j]==away[i] && j<i))seen[i]*=1-cover[j];
                through-=seen[i];
            }
            [loop] for(s=0;s<count;++s) {
                float sum=max(through,0)*back[s],least=back[s];
                for(i=0;i<stored;++i)if(seen[i]>.004) {
                    float one=strength_at(spheres[s],ray*away[i],false);if(spheres[s].mode==4)one=float(one!=0);
                    sum+=seen[i]*one;least=min(least,one);
                }
                // What is behind must not show through a pane held before the eyes: where that is the stronger one, a
                // layer in front counts only as far as it hides it (hair does, glass does not).
                float front=back[s]-least>1e-5 ? (back[s]-sum)/(back[s]-least) : 1;
                value[s]=lerp(back[s],sum,saturate((front-.8)/.18));
            }
        }
    }
    for(s=0;s<8;++s)total[s]+=weight*value[s];
}
void strengths(float2 place,out float total[8]) {
    for(uint i=0;i<8;++i)total[i]=0;
    float2 at=place/size*depth_size+jitter;
    int2 centre=int2(floor(at)),last=int2(depth_size)-1;
    if(smooth==0) {strengths_at(clamp(centre,0,last),total,1);return;}
    // Each frame's depth is a slightly different set of points. Weighing the points round this one by how near they fell
    // keeps an edge still, as the antialiasing keeps the picture's.
    float sum=0;
    [loop] for(int y=-1;y<=1;++y)[loop] for(int x=-1;x<=1;++x) {
        float2 off=float2(centre+int2(x,y))+.5-at;
        float weight=exp(-2.29*dot(off,off));
        strengths_at(clamp(centre+int2(x,y),0,last),total,weight);sum+=weight;
    }
    for(uint s=0;s<8;++s)total[s]/=sum;
}
float3 picture(float2 place) {return scene.SampleLevel(linear_clamp,place/size,0).rgb;}

float4 ps_main(float4 place : SV_Position) : SV_Target {
    float total[8];strengths(place.xy,total);
    float4 here=scene.Load(int3(place.xy,0));
    float3 color=here.rgb;float cover=0;
    [loop] for(uint i=0;i<count;++i) {
        Sphere s=spheres[i];float strength=total[i];
        if(strength==0)continue;
        if(s.mode==0) {color=saturate(lerp(color,s.param.rgb,strength));cover=lerp(cover,1,saturate(strength));continue;}
        cover=1;
        if(s.mode==1) {
            // Three points each way, `strength` pixels apart, the nearer ones heavier.
            float3 sum=color*4;
            for(int k=1;k<=3;++k) {
                float step=k*strength;
                sum+=(4-k)*(picture(place.xy+float2(step,0))+picture(place.xy-float2(step,0))+picture(place.xy+float2(0,step))+picture(place.xy-float2(0,step)));
            }
            color=sum/28;
        } else if(s.mode==2) {
            int radius=min(int(min(s.param.x,127.)*.5),int(ceil(strength*3)));
            if(strength<=0 || radius<1) {cover=0;continue;}
            // Pixels are taken two at a time, between them by their weights.
            float3 sum=color;float weights=1;float fall=-.5/(strength*strength);
            [loop] for(int k=1;k<=radius;k+=2) {
                float a=exp(fall*k*k),b=k+1<=radius ? exp(fall*(k+1)*(k+1)) : 0,both=a+b;
                if(both<1e-6)break;
                float2 off=float2(axis)*(k+b/both);
                sum+=both*(picture(place.xy+off)+picture(place.xy-off));weights+=2*both;
            }
            color=sum/weights;
        } else if(s.mode==3) {
            float3 shifted=float3(picture(place.xy+s.param.xy).r,color.g,picture(place.xy+s.param.zw).b);
            color=saturate(lerp(color,shifted,strength));
        } else if(s.mode==4) {
            float2 block=s.param.xy;
            if(!(block.x>=1 && block.y>=1)) {cover=0;continue;}
            float2 corner=floor(place.xy/block)*block,end=min(corner+block,size);
            float3 sum=0;
            for(uint n=0;n<16;++n)sum+=picture(lerp(corner,end,(float2(n&3,n>>2)+.5)/4));
            color=lerp(color,sum/16,saturate(strength));
        }
    }
    // The light past white that HDR adds is hidden by alpha. Without HDR alpha stays: a cut-out picture's cover is in it.
    return float4(color,hdr!=0 ? max(here.a,cover) : here.a);
}

// ---- The overlay: one picture over the whole view.
cbuffer Overlay : register(b1) { float4 tint; float2 view; };
float4 overlay_ps(float4 place : SV_Position) : SV_Target {return scene.Sample(linear_clamp,place.xy/view)*tint;}
