Texture2D<float4> scene : register(t0);
Texture2D<float> sceneDepth : register(t1);
SamplerState meterSampler : register(s0);
RWStructuredBuffer<float> luminance : register(u0);
RWStructuredBuffer<float> exposure : register(u1);
cbuffer Settings : register(b0) {float dt,minimumExposure,maximumExposure,resetHistory;};
groupshared float samples[256];

void reduce(uint lane) {
    GroupMemoryBarrierWithGroupSync();
    for(uint stride=128;stride>0;stride>>=1) {
        if(lane<stride)samples[lane]+=samples[lane+stride];
        GroupMemoryBarrierWithGroupSync();
    }
}
[numthreads(16,16,1)]
void meter(uint3 pixel:SV_DispatchThreadID,uint3 group:SV_GroupID,uint lane:SV_GroupIndex) {
    // SL meters the central 60%, biased toward the ground (D3D's Y points down), surfaces at half their light
    // (RenderDiffuseLuminanceScale 0.5) and the sky and clouds in full (luminanceF.glsl). Second Life tells them
    // apart by the deferred buffer's flags, which its forward-drawn surfaces (water, fullbright) never write, so
    // they count as what lies behind them; here the depth tells, from before the water surface where it was drawn
    // (WaterRenderer's copy, Renderer::draw), so water over the void or the sky counts in full and over the sea
    // floor at half, as in Second Life; the far water's .9999999 counts in full where the depth is the final one.
    // A fullbright face with only sky behind it Second Life counts in full, and this at half.
    float2 uv=(float2(pixel.xy)+.5)/256*.6+float2(.2,.3);
    float3 color=scene.SampleLevel(meterSampler,uv,0).rgb;
    color=float3(isfinite(color.x) ? max(color.x,0) : 0,
                 isfinite(color.y) ? max(color.y,0) : 0,
                 isfinite(color.z) ? max(color.z,0) : 0);
    uint2 size;sceneDepth.GetDimensions(size.x,size.y);
    float weight=sceneDepth.Load(int3(min(uint2(uv*size),size-1),0))>=.9999998 ? 1 : .5;
    samples[lane]=dot(min(color,60000),float3(.2126,.7152,.0722))*weight;
    reduce(lane);
    if(lane==0)luminance[group.y*16+group.x]=samples[0]/256;
}
[numthreads(256,1,1)]
void adapt(uint lane:SV_GroupIndex) {
    samples[lane]=luminance[lane];
    reduce(lane);
    if(lane==0) {
        // SL's bounded brightness response, at its shipped RenderDynamicExposureCoefficient of 0.5 (0.175 is only
        // the code's fallback), and 90% convergence over two seconds.
        float brightness=saturate((samples[0]/256)/.5);
        float target=lerp(maximumExposure,minimumExposure,brightness*brightness);
        float previous=resetHistory!=0 ? 1 : exposure[0];
        exposure[0]=lerp(previous,target,1-exp(-1.1512925465*dt));
    }
}
