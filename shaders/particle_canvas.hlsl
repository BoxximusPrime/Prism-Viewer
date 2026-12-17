// Under temporal antialiasing the script particles are drawn after the resolve and kept out of its history
// (src/renderer.cpp, TemporalAA::canvas). They are drawn onto this: the resolved image, with the scene's glow in its
// alpha where the history keeps depth, brought to the window's size as bloom.hlsl would have read it.
Texture2D<float4> resolvedImage : register(t0);
Texture2D<float4> scene : register(t1); // this frame's jittered scene target: its alpha is each face's glow
SamplerState linearClamp : register(s0);
cbuffer Canvas : register(b0) {
    float2 glowOffset; // from the resolved image to the jittered one, in UV
    float2 texel;      // one pixel of the window, in UV
};

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    return float4(id==2 ? 3 : -1,id==1 ? 3 : -1,0,1);
}
float4 ps_main(float4 position : SV_Position) : SV_Target {
    float3 color=resolvedImage.Load(int3(int2(position.xy),0)).rgb;
    return float4(color,scene.SampleLevel(linearClamp,position.xy*texel+glowOffset,0).a);
}
