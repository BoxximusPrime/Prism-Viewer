// Frame generation's inputs (frame_generation.cpp), at the scene's size: each pixel's movement to where it was last
// frame, in the scene's UV and without the jitter, and its depth. The sky writes no motion of its own (temporal_aa.hlsl
// reprojects it by the camera's turn alone); here it is given that turn, or none on a frame with no history.
Texture2D<float> depth : register(t0);
Texture2D<float4> motion : register(t1);
RWTexture2D<float2> motionOut : register(u0);
RWTexture2D<float> depthOut : register(u1);
cbuffer Prepare : register(b0) {
    row_major float4x4 skyToPreviousClip;
    uint2 size;
    uint sky; // whether skyToPreviousClip holds this frame's turn
};

[numthreads(8,8,1)]
void main(uint3 thread : SV_DispatchThreadID) {
    if(any(thread.xy>=size))return;
    const float deviceDepth=depth.Load(int3(thread.xy,0));
    float2 moved=motion.Load(int3(thread.xy,0)).xy;
    if(deviceDepth>=1) {
        moved=0;
        const float2 uv=(thread.xy+.5)/size;
        const float4 old=mul(float4(uv*float2(2,-2)+float2(-1,1),1,1),skyToPreviousClip);
        if(sky && old.w>0)moved=old.xy/old.w*float2(.5,-.5)+.5-uv;
    }
    motionOut[thread.xy]=moved;depthOut[thread.xy]=deviceDepth;
}
