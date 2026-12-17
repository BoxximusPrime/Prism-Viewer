cbuffer GlassConstants : register(b0) {
    float2 source_size;
    float opacity;
    float opaque;
    float4 bounds;
    float4 radii;
    float4 tint;
    float4 edge;
    float4 material; // edge width, shadow softness, shadow opacity, blur enabled
    float4 shadow_offset; // xy in physical pixels
};

Texture2D<float4> source_texture : register(t0);
Texture2D<float4> backdrop_texture : register(t1);
RWTexture2D<float4> blurred_texture : register(u0);
SamplerState linear_sampler : register(s0);

[numthreads(8, 8, 1)]
void cs_downsample(uint3 id : SV_DispatchThreadID)
{
    uint2 target_size = (uint2(source_size) + 1) / 2;
    if (any(id.xy >= target_size)) return;
    int2 center = int2(id.xy * 2);
    int2 maximum = int2(source_size) - 1;
    blurred_texture[id.xy] = (source_texture.Load(int3(clamp(center,0,maximum),0)) +
        source_texture.Load(int3(clamp(center+int2(1,0),0,maximum),0)) +
        source_texture.Load(int3(clamp(center+int2(0,1),0,maximum),0)) +
        source_texture.Load(int3(clamp(center+int2(1,1),0,maximum),0))) * 0.25;
}

float4 blur_axis(int2 position, int2 axis)
{
    const float weights[5] = {0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216};
    int2 maximum = int2(source_size) - 1;
    float4 sum = source_texture.Load(int3(clamp(position,0,maximum),0)) * weights[0];
    [unroll] for (int i = 1; i <= 4; ++i) {
        sum += source_texture.Load(int3(clamp(position+axis*i,0,maximum),0)) * weights[i];
        sum += source_texture.Load(int3(clamp(position-axis*i,0,maximum),0)) * weights[i];
    }
    return sum;
}

[numthreads(8, 8, 1)]
void cs_horizontal(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(source_size))) return;
    blurred_texture[id.xy] = blur_axis(int2(id.xy),int2(1,0));
}

[numthreads(8, 8, 1)]
void cs_vertical(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(source_size))) return;
    blurred_texture[id.xy] = blur_axis(int2(id.xy),int2(0,1));
}

struct GlassPixel {
    float4 position : SV_Position;
    float2 uv : TEXCOORD;
};

GlassPixel vs_glass(uint vertex : SV_VertexID)
{
    float2 positions[3] = {float2(-1, -1), float2(-1, 3), float2(3, -1)};
    GlassPixel result;
    result.position = float4(positions[vertex], 0, 1);
    result.uv = float2((positions[vertex].x + 1) * 0.5, (1 - positions[vertex].y) * 0.5);
    return result;
}

float rounded_distance(float2 position)
{
    float2 center = (bounds.xy + bounds.zw) * 0.5;
    float2 half_size = (bounds.zw - bounds.xy) * 0.5;
    float radius = position.y < center.y ? (position.x < center.x ? radii.x : radii.y)
                                         : (position.x < center.x ? radii.w : radii.z);
    radius = clamp(radius,0.0,min(half_size.x,half_size.y));
    float2 q = abs(position - center) - (half_size - radius);
    return length(max(q,0.0)) + min(max(q.x,q.y),0.0) - radius;
}

float4 ps_glass(GlassPixel input) : SV_Target
{
    float distance = rounded_distance(input.position.xy);
    float coverage = saturate(0.5-distance);
    float inside_edge = saturate(0.5-distance-material.x);
    float3 backdrop = 0;
    if (!opaque) {
        backdrop = material.w ? backdrop_texture.Sample(linear_sampler,input.uv).rgb
                              : source_texture.Sample(linear_sampler,input.uv).rgb;
    }
    float height = saturate((input.position.y-bounds.y)/max(1,bounds.w-bounds.y));
    float3 surface = lerp(backdrop,tint.rgb * lerp(1.08,0.94,height),opaque ? 1 : tint.a);
    surface = lerp(surface,edge.rgb,(coverage-inside_edge)*edge.a);
    float shadow_distance = rounded_distance(input.position.xy-shadow_offset.xy);
    float falloff = material.y > 0 ? exp(-0.5*pow(max(0,shadow_distance)/material.y,2)) : saturate(0.5-shadow_distance);
    float shadow = material.z * falloff * (1-coverage);
    return float4(surface * coverage * opacity,(coverage+shadow)*opacity);
}
