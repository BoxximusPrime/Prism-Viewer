cbuffer UiConstants : register(b0) {
    float2 viewport_size;
    float2 translation;
    float4 axes; // the RmlUi transform's 2D part: where the x (xy) and y (zw) axes go
};

struct VertexInput {
    float2 position : POSITION;
    float4 color : COLOR;
    float2 uv : TEXCOORD;
};

struct PixelInput {
    float4 position : SV_Position;
    float4 color : COLOR;
    float2 uv : TEXCOORD;
};

float3 from_srgb(float3 x)
{
    return lerp(x/12.92,pow((x+.055)/1.055,2.4),step(.04045,x));
}

PixelInput vs_main(VertexInput input)
{
    PixelInput output;
    float2 pixel = input.position.x * axes.xy + input.position.y * axes.zw + translation;
    output.position = float4(pixel.x * 2.0 / viewport_size.x - 1.0, 1.0 - pixel.y * 2.0 / viewport_size.y, 0.0, 1.0);
    float alpha=input.color.a;
    output.color=float4(alpha>0 ? from_srgb(saturate(input.color.rgb/alpha))*alpha : 0,alpha);
    output.uv = input.uv;
    return output;
}

Texture2D ui_texture : register(t0);
SamplerState ui_sampler : register(s0);

float4 ps_main(PixelInput input) : SV_Target
{
    return input.color * ui_texture.Sample(ui_sampler, input.uv);
}

// World-placed text (nameplates, hover text), drawn at the depth of the point it stands for (ui_renderer.cpp,
// translateZ) against the opaque depth, then dimmed by the blended faces in front of it, as particles are.
#include "oit.hlsli"
cbuffer WorldLists : register(b0,space1) {
    float4 world_projection; // camera_projection's x and y scales and its two depth terms
    float2 list_scale;       // list pixels per window pixel
};
Texture2D<uint> list_heads : register(t0,space1);
StructuredBuffer<OitNode> list_nodes : register(t1,space1);

float4 ps_world(PixelInput input) : SV_Target
{
    // The pixel's distance from the eye, from its depth and place on screen (the projection is right-handed).
    float ahead = world_projection.w / (input.position.z + world_projection.z);
    float2 ndc = float2(input.position.x * 2.0 / viewport_size.x - 1.0, 1.0 - input.position.y * 2.0 / viewport_size.y);
    float from_eye = ahead * length(float3(ndc / world_projection.xy, 1));
    return ps_main(input) * oit_transmittance(list_heads, list_nodes, uint2(input.position.xy * list_scale), from_eye);
}
