// DLSS's inputs (src/dlss.h), at the scene's size, from what temporal antialiasing reads (temporal_aa.hlsl). Motion: each
// pixel's movement to where it was last frame, in the scene's UV and without the jitter; the sky's from the camera's turn
// (it writes none of its own); and where a blended layer at least half opaque moves apart from what it covers, that
// layer's. Bias: how much of the pixel to take from this frame alone, all of it under water (which keeps no history) and
// the share of blended layers moving apart from what the pixel follows. Depth, and the exposure the scene is shown at.
#include "oit.hlsli"
Texture2D<float> depth : register(t0);
Texture2D<float4> motion : register(t1);
Texture2D<uint> oitHeads : register(t2);
StructuredBuffer<OitNode> oitNodes : register(t3);
StructuredBuffer<float> exposure : register(t4);
RWTexture2D<float2> motionOut : register(u0);
RWTexture2D<float> depthOut : register(u1);
RWTexture2D<float> biasOut : register(u2);
RWTexture2D<float> exposureOut : register(u3);
cbuffer Prepare : register(b0) {
    row_major float4x4 skyToPreviousClip;
    uint2 size;
    uint sky;   // whether skyToPreviousClip holds this frame's turn
    uint lists; // 1 when the transparency lists hold this frame's blended fragments
};
static const float leadAlpha=.5,reactive=.9;
static const uint transparentLayers=16;
float2 layer_motion(uint packed) {return float2(f16tof32(packed),f16tof32(packed>>16));}
// 0 when two screen motions (UV) agree to a quarter pixel, 1 from a pixel apart.
float differs(float2 a,float2 b) {return saturate((length((a-b)*size)-.25)/.75);}

[numthreads(8,8,1)]
void main(uint3 thread : SV_DispatchThreadID) {
    if(all(thread.xy==0)) {const float e=exposure[0];exposureOut[uint2(0,0)]=isfinite(e) && e>0 ? e : 1;}
    if(any(thread.xy>=size))return;
    const float deviceDepth=depth.Load(int3(thread.xy,0));
    const float4 own=motion.Load(int3(thread.xy,0));
    float2 moved=own.xy;
    if(deviceDepth>=1) {
        moved=0;
        const float2 uv=(thread.xy+.5)/size;
        const float4 old=mul(float4(uv*float2(2,-2)+float2(-1,1),1,1),skyToPreviousClip);
        if(sky && old.w>0)moved=old.xy/old.w*float2(.5,-.5)+.5-uv;
    }
    float mismatch=0;
    [branch] if(lists) {
        float alphas[transparentLayers];uint motions[transparentLayers];
        uint count=0,chosen=0;float through=1,strongest=0,strongestDepth=0;
        OitLayers layers=oit_layers(oitHeads,oitNodes);
        for(uint stored=min(oit_stored(oitHeads,layers,thread.xy),transparentLayers);count<stored;++count) {
            OitNode node=oitNodes[oit_node(layers,thread.xy,count)];
            alphas[count]=saturate(f16tof32(node.ba>>16));motions[count]=node.motion;through*=1-alphas[count];
            const float layerDepth=abs(node.depth);
            if(node.motion!=oitUnknownMotion && (alphas[count]>strongest || (strongest>0 && alphas[count]==strongest && layerDepth<strongestDepth)))
                {strongest=alphas[count];strongestDepth=layerDepth;chosen=count;}
        }
        float2 follow=moved;
        if(strongest>=leadAlpha && differs(layer_motion(motions[chosen]),follow)>0)follow=layer_motion(motions[chosen]);
        float agreeing=1;
        for(uint layer=0;layer<count;++layer)
            agreeing*=1-alphas[layer]*(motions[layer]==oitUnknownMotion ? 1 : differs(layer_motion(motions[layer]),follow));
        mismatch=1-agreeing*(1-through*differs(moved,follow));
        moved=follow;
    }
    motionOut[thread.xy]=moved;depthOut[thread.xy]=deviceDepth;
    biasOut[thread.xy]=saturate(max(1-own.w,reactive*mismatch));
}
