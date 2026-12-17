// Resolution scaling (renderer.cpp, Renderer::TemporalAA): the scene's depth, drawn smaller than the window, brought
// up to the window's size from the nearest scene pixel, for what is drawn over the finished image.
Texture2D<float> sceneDepth : register(t0);
cbuffer Upscale : register(b0) {float2 scale;}; // scene pixels per window pixel

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    return float4(id==2 ? 3 : -1,id==1 ? 3 : -1,0,1);
}
float ps_main(float4 position : SV_Position) : SV_Depth {
    return sceneDepth.Load(int3(int2(position.xy*scale),0));
}
