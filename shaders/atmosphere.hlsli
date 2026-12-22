// Second Life's sky and its haze toward surfaces (doc/environment-settings.md, sections 16.2 and 16.3),
// shared by the scene's shaders, the fog volume (fog_volume.hlsl) and reflection probe captures
// (probe_filter.hlsl). The includer declares sunDirection, the atmosphere* values (scene.hlsl's
// Lighting) and from_srgb.

// The light's direction as the sky reads it: elevation clamped at -0.1, not renormalised.
float3 atmosphere_light_norm() {return float3(sunDirection.x,max(sunDirection.y,-.1),sunDirection.z);}
#include "physical_sky.hlsli"
// Section 16.3, shared with reflection probe captures (probe_filter.hlsl): the sky seen in a direction, linear (skyF.glsl, then softenLightF.glsl's conversion).
// `norm` is where its light comes from (atmosphere_light_norm), `sunlight` that light's colour and `factor` its glow's.
float3 atmosphere_sky_second_life_lit(float3 view,float3 norm,float3 sunlight,float factor)
{
    // The ray meets the dome (radius 15000 m, centred 14400 m below the eye) from 50 m below the eye;
    // its length is then limited to max_y above the horizon and 32000 m below it.
    float b=14400*view.y,reach=-b+sqrt(b*b+15000*15000-14400*14400);
    float3 rel=float3(view.x*reach,view.y*reach+50,view.z*reach);
    float maxY=atmosphereBlueDensity.w;
    if(rel.y>0)rel*=maxY/rel.y; else if(rel.y<0)rel*=-32000/rel.y;
    float distance=length(rel);
    float3 dir=distance>0 ? rel/distance : float3(0,1,0);
    float3 blueDensity=atmosphereBlueDensity.rgb;float hazeDensity=atmosphereBlueHorizon.w;
    float3 lightAtten=(blueDensity+hazeDensity*.25)*(atmosphereHaze.y*maxY);
    float3 combined=max(abs(blueDensity)+abs(hazeDensity),1e-6);
    float3 blue=atmosphereBlueHorizon.rgb*(blueDensity/combined),haze=atmosphereHaze.x*(hazeDensity/combined);
    sunlight*=exp(-lightAtten/max(1e-6,max(0,dir.y)+norm.y));
    combined=exp(-combined*distance*atmosphereHaze.y);
    float glow=pow(max(1-dot(dir,norm),.001)*atmosphereGlow.x,atmosphereGlow.y);
    glow=factor<1 ? 0 : factor*(glow+.25);
    float3 ambient=atmosphereAmbient.rgb;
    float3 color=(blue*(sunlight+ambient)+haze*(sunlight*glow+ambient))*(1-combined);
    float3 cloudyAmbient=ambient+max(0,1-ambient)*atmosphereHaze.w*.5,shaded=sunlight*max(0,1-atmosphereHaze.w);
    float3 below=blue*(shaded+cloudyAmbient)+haze*(shaded*glow+cloudyAmbient);
    color+=(below-color)*(1-sqrt(sqrt(combined)));
    // A classic sky's pixels are brightened 1.1 times (softenLightF.glsl, final_scale).
    return from_srgb(clamp(color*2,0,5))*atmosphereFlags.z*(atmosphereFlags.y!=0 ? 1.1 : 1);
}
float3 atmosphere_sky_second_life(float3 view)
{
    return atmosphere_sky_second_life_lit(view,atmosphere_light_norm(),atmosphereLight.rgb*(atmosphereSunlit.w!=0 ? 1 : .7),atmosphereLight.w);
}
// The sky seen in a direction: Second Life's, or with the physical sky on (atmosphereGlow.z), the physical
// tables at the gains the summary pass found, blended toward Second Life's where there is too little
// physical light to scale (physical_sky.hlsl). Includers without the tables always get Second Life's.
float3 atmosphere_sky(float3 view)
{
#ifdef ATMOSPHERE_TABLES
    [branch] if(atmosphereGlow.z!=0) {
        float fallback=physicalSummary[0].y;float3 sky=physical_sky(view);
        [branch] if(fallback>0)sky=lerp(sky,atmosphere_sky_second_life(view),fallback);
        return sky;
    }
#endif
    return atmosphere_sky_second_life(view);
}
// How fast the haze toward surfaces thickens, per metre, in each colour channel.
float3 atmosphere_extinction()
{
    return max(atmosphereBlueDensity.rgb+atmosphereBlueHorizon.w,1e-6)*atmosphereHaze.y*atmosphereHaze.z;
}
// How much of `distance` metres in direction `dir` lies in the haze: none of it is above max_y or below -max_y.
float atmosphere_path(float3 dir,float distance)
{
    float maxY=atmosphereBlueDensity.w;
    return abs(dir.y)*distance>maxY ? maxY/abs(dir.y) : distance;
}
// What haze seen in direction `dir` adds once it is thick, before Second Life doubles it and converts
// it to linear: `sun` from the light, glow included, and `ambient` from the ambient light.
void atmosphere_haze_sources(float3 dir,out float3 sun,out float3 ambient)
{
    float3 norm=atmosphere_light_norm(),blueDensity=atmosphereBlueDensity.rgb;float hazeDensity=atmosphereBlueHorizon.w;
    float3 combined=max(blueDensity+hazeDensity,1e-6);
    float glow=dot(dir,norm)*max(0,dot(sunDirection.xyz,dir));
    glow=(clamp(pow(max(1-glow,.001)*atmosphereGlow.x,atmosphereGlow.y),-100000,100000)+.25)*atmosphereLight.w;
    float3 blue=atmosphereBlueHorizon.rgb*(blueDensity/combined),haze=atmosphereHaze.x*(hazeDensity/combined);
    sun=atmosphereSunlit.rgb*(1-atmosphereHaze.w)*(blue+haze*glow);
    ambient=(atmosphereAmbient.rgb+(1-atmosphereAmbient.rgb)*atmosphereHaze.w*.5)*(blue+haze);
}
// The fog volume reaches `range` metres from the eye in `slices` slices, which lie at the square of their
// index so that they are finest near the eye. The texture coordinate of `distance` along a view ray:
float fog_slice_coordinate(float distance,float range,float slices)
{
    return (sqrt(saturate(distance/range))*(slices-1)+.5)/slices;
}
