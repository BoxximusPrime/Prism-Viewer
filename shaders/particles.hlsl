// Script particles (src/particle_simulation.cpp builds the quads, src/renderer_particles.cpp draws them): one
// camera-facing quad per particle, drawn after the scene's blended faces (under temporal antialiasing, after the
// resolve: never jittered, never in its history), tested against the opaque depth, dimmed by the blended faces in
// front of it and blended as the script asked (PSYS_PART_BLEND_FUNC_*). Source alpha factors take the particle's
// coverage from the second output (dual-source blending), so that the target's alpha can carry the particle's glow
// as it carries every face's (scene.hlsl, surface_glow).
#include "scene.hlsl"
#include "oit.hlsli"
cbuffer ParticleView : register(b0,space10) {
    row_major float4x4 particleClip; // eye-relative position to clip
    float2 listScale;                // list pixels per target pixel: the lists are the scene's size
    uint scaleColor;                 // the source factor is not the coverage, so the dimming goes into the colour
    float eyeHeight;
};
Texture2D<float4> particleTexture : register(t0,space10);
SamplerState particleSampler : register(s0,space10);
// Exact transparency's per-pixel lists of blended fragments, or an empty one-pixel list without them.
Texture2D<uint> listHeads : register(t0,space11);
StructuredBuffer<OitNode> listNodes : register(t1,space11);

struct ParticleIn {
    float3 position : POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    float glow : GLOW;
    uint flags : FLAGS;
};
struct ParticleOut {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    float3 relative : TEXCOORD1;
    float glow : GLOW; // a ribbon's differs from one end to the other
    nointerpolation uint flags : FLAGS;
};
ParticleOut particles_vs(ParticleIn i)
{
    ParticleOut o;
    o.position=mul(float4(i.position,1),particleClip);
    o.uv=i.uv;o.color=i.color;o.relative=i.position;o.glow=i.glow;o.flags=i.flags;
    return o;
}

struct ParticleTargets {
    float4 color : SV_Target0;    // rgb: the particle's light; a: its glow times its coverage
    float4 coverage : SV_Target1; // a: its coverage, for the source alpha blend factors
};
ParticleTargets particles_ps(ParticleOut i)
{
    float through=oit_transmittance(listHeads,listNodes,uint2(i.position.xy*listScale),length(i.relative));
    if(through<1./256)discard;
    float4 image=particleTexture.Sample(particleSampler,i.uv); // an sRGB view: linear light
    float3 albedo=image.rgb*from_srgb(saturate(i.color.rgb));
    float alpha=image.a*i.color.a*through;
    float3 color;
    if((i.flags & 1u)!=0) color=albedo; // emissive (PSYS_PART_EMISSIVE_MASK): its own colour, unlit
    else {
        // Lit as the reference viewer lights a particle: as a card facing the eye, by the sky and the sun,
        // without shadows (its RenderParticleShadows is off by default).
        float3 n=normalize(-i.relative);
        float sun=saturate(dot(n,sunDirection.xyz));
        float3 light=diffuse_sky(n)+sunColor.rgb*sun;
        if(classic_sky()) light=from_srgb(atmosphere_amblit(n)*.9+to_srgb(sun.xxx)*atmosphereSunlit.rgb*1.35*.7)*1.1;
        color=albedo*light;
    }
    // Under the water it is seen through water, as the surfaces are (scene.hlsl, surface_haze), and what lights it came
    // down through it. From above the surface it keeps the air's haze: it is drawn after the water, not seen through it.
    float3 eye=float3(0,eyeHeight,0);float depth=waterLight.x-eyeHeight-i.relative.y;
    [branch] if(waterLight.w!=0 && eyeHeight<waterLight.x && depth>0) {
        if((i.flags & 1u)==0)color*=water_absorption(depth*waterDescent*water_under());
        color=water_fog(color,eye,i.relative);
    } else color=atmosphere_haze(color,i.relative);
    ParticleTargets result;
    result.color=float4(safe_hdr(color)*(scaleColor!=0 ? through : 1),saturate(i.glow)*alpha);
    result.coverage=float4(0,0,0,alpha);
    return result;
}
// Photo mode's depth of field: where a particle covers at least half the pixel, its depth, into the depth of the
// blended faces, so that the lens blurs it by its own distance rather than by what is behind it.
void particles_depth_ps(ParticleOut i)
{
    float through=oit_transmittance(listHeads,listNodes,uint2(i.position.xy*listScale),length(i.relative));
    if(particleTexture.Sample(particleSampler,i.uv).a*i.color.a*through<.5)discard;
}
