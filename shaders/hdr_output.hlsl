// HDR output (renderer.cpp, HdrOutput): the finished standard picture, with the interface over it, as scRGB for an HDR
// display. Where nothing is drawn over the scene, its light past white (tonemap.hlsl, ps_excess) goes back in; then
// all of it is scaled so the standard picture's white is paper white.
Texture2D<float4> picture : register(t0); // linear (an sRGB view); alpha is how much of the scene what is drawn over it covers
Texture2D<float4> excess : register(t1);
cbuffer Output : register(b0) {
    float paperWhite; // scRGB's 1 is 80 nits
    uint withExcess;  // 0 where the frame had no scene
    uint pq;          // HDR10 (PQ, BT.2020) in place of scRGB: DLSS frame generation's swap chain
};

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
    float2 corner=float2((id<<1)&2,id&2);
    return float4(corner*float2(2,-2)+float2(-1,1),0,1);
}
float4 ps_main(float4 position : SV_Position) : SV_Target
{
    int3 pixel=int3(position.xy,0);
    float4 shown=picture.Load(pixel);
    float3 past=withExcess ? excess.Load(pixel).rgb*(1-saturate(shown.a)) : 0;
    float3 scrgb=(shown.rgb+past)*paperWhite;
    if(!pq)return float4(scrgb,1);
    const float3x3 to2020={0.6274040,0.3292820,0.0433136, 0.0690970,0.9195400,0.0113612, 0.0163916,0.0880132,0.8955950};
    float3 y=pow(saturate(mul(to2020,scrgb)*(80./10000.)),0.1593017578125);
    return float4(pow((0.8359375+18.8515625*y)/(1+18.6875*y),78.84375),1);
}
