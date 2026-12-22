// The experimental physical sky (doc/environment-settings.md, section 21; Hillaire 2020, "A Scalable and
// Production Ready Sky and Atmosphere Rendering Technique"): an Earth-sized planet whose Rayleigh, Mie and
// ozone layers take their strengths and hues from the sky's own haze values (src/sky_lighting.cpp,
// physical_atmosphere). Built by physical_sky.hlsl into a sky-view table for the camera's height; this
// file holds what the tables and their readers share, the lookup, and the haze toward surfaces.
//
// The includer declares physicalRayleigh (rgb: the tables' Rayleigh extinction per metre at sea level, all
// of which scatters; w: the haze's), physicalSun (xyz: toward the sun; w: the haze's Henyey-Greenstein g),
// physicalMoon (xyz: toward the moon; w: the camera's distance from the planet's centre, metres),
// physicalSunSource and physicalMoonSource (rgb: each body as a source for the sky; the sun's w is the
// fixed gain in absolute mode, zero when matched); with ATMOSPHERE_TABLES, physicalSkyView,
// physicalSummary and the sampler PHYSICAL_SAMPLER; with ATMOSPHERE_TRANSMITTANCE also
// physicalTransmittance.
static const float physicalGround=6360000,physicalTop=6460000,physicalRayleighHeight=8000,physicalMieHeight=1200;
static const float physicalOzoneCentre=25000,physicalOzoneHalfWidth=15000;
static const float3 physicalOzone=float3(.650e-6,1.881e-6,.085e-6);
static const float physicalPi=3.14159265;
// The sky-view table: columns cover the whole circle of azimuth with the first and last on the same
// direction, so a clamped sampler has no seam; rows run from the horizon (which dips below level as the
// camera rises) to the zenith, closer together near the horizon. Slices, each per unit of its body's
// light: 0 the sun's Rayleigh single scattering; 1 the sun's haze single scattering without its phase;
// 2 the moon's Rayleigh single scattering; 3 the sun's light scattered more than once; 4 the moon's haze
// single scattering without its phase; 5 the moon's light scattered more than once.
static const uint physicalViewWidth=256,physicalViewHeight=128,physicalTransmittanceWidth=256,physicalTransmittanceHeight=64;
float physical_horizon(float r) {return -acos(saturate(physicalGround/r));}
float2 physical_view_uv(float3 view,float r)
{
    float horizon=physical_horizon(r),elevation=asin(clamp(view.y,-1,1));
    float v=sqrt(saturate((elevation-horizon)/(physicalPi/2-horizon)));
    float azimuth=atan2(view.z,view.x);azimuth+=azimuth<0 ? 2*physicalPi : 0;
    return float2((azimuth/(2*physicalPi)*(physicalViewWidth-1)+.5)/physicalViewWidth,(v*(physicalViewHeight-1)+.5)/physicalViewHeight);
}
float3 physical_view_direction(uint2 texel,float r)
{
    float horizon=physical_horizon(r),v=texel.y/float(physicalViewHeight-1),azimuth=texel.x/float(physicalViewWidth-1)*2*physicalPi;
    // Just above the horizon, so the lowest row's rays pass over the ground instead of grazing it.
    float elevation=max(horizon+v*v*(physicalPi/2-horizon),horizon+2e-4),c=cos(elevation);
    return float3(c*cos(azimuth),sin(elevation),c*sin(azimuth));
}
float physical_rayleigh_phase(float c) {return 3/(16*physicalPi)*(1+c*c);}
float physical_mie_phase(float c,float g) {return (1-g*g)/(4*physicalPi*pow(max(1+g*g-2*g*c,1e-4),1.5));}
bool physical_hits_ground(float r,float mu) {return mu<0 && r*r*(mu*mu-1)+physicalGround*physicalGround>=0;}
float physical_to_top(float r,float mu) {return max(0,-r*mu+sqrt(max(0,r*r*(mu*mu-1)+physicalTop*physicalTop)));}
// Texel centres at the ends of the range, so a table covers it exactly.
float physical_sub_uv(float x,uint size) {return (x*(size-1)+.5)/size;}
// The transmittance table (Bruneton's mapping): from a distance r from the centre toward elevation cosine mu.
float2 physical_transmittance_uv(float r,float mu)
{
    float H=sqrt(physicalTop*physicalTop-physicalGround*physicalGround),rho=sqrt(max(0,r*r-physicalGround*physicalGround));
    float d=physical_to_top(r,mu),dMin=physicalTop-r,dMax=rho+H;
    return float2(physical_sub_uv(saturate((d-dMin)/max(dMax-dMin,1e-3)),physicalTransmittanceWidth),physical_sub_uv(saturate(rho/H),physicalTransmittanceHeight));
}
// The haze table (built by physical_sky.hlsl, haze; read by scene.hlsl, physical_haze): for every direction from
// the eye, what the haze toward a surface that way takes from the tables and the summary's gains. None of it
// depends on the surface, so it is worked out once a frame here and not at every lit pixel. Columns as the
// sky-view table's; rows from straight down to straight up, closer together near level, where the sky and the
// whole ray's depth change fastest, by a mapping the pixel finds with two square roots. Slices, for the texel's
// direction `dir` and `level`, the level direction on its compass bearing:
// 0 rgb physical_sky_surface(dir, dir); a the whole ray's optical depth toward dir, green, at least 1e-4;
// 1 rgb what the whole ray toward dir, thickened as the haze is, takes out, at least 1e-4; a the same toward level, red;
// 2 rgb physical_sky_surface(level, dir); a what the whole ray toward level takes out, green;
// 3 rgb physical_sky_surface_lit(dir, dir); a what the whole ray toward level takes out, blue;
// 4 rgb physical_sky_surface_lit(level, dir).
static const uint physicalHazeWidth=256,physicalHazeHeight=128;
float2 physical_haze_uv(float3 dir)
{
    float y=clamp(dir.y,-1,1),v=sqrt(1-sqrt(1-abs(y)));
    float azimuth=atan2(dir.z,dir.x);azimuth+=azimuth<0 ? 2*physicalPi : 0;
    return float2((azimuth/(2*physicalPi)*(physicalHazeWidth-1)+.5)/physicalHazeWidth,((y<0 ? .5-.5*v : .5+.5*v)*(physicalHazeHeight-1)+.5)/physicalHazeHeight);
}
// A texel's direction; never quite straight up or down, so that its compass bearing stays the column's.
float3 physical_haze_direction(uint2 texel)
{
    float v=texel.y/float(physicalHazeHeight-1)*2-1,azimuth=texel.x/float(physicalHazeWidth-1)*2*physicalPi;
    float y=1-(1-v*v)*(1-v*v),c=sqrt(max(1-y*y,1e-12));
    return float3(c*cos(azimuth),v<0 ? -y : y,c*sin(azimuth));
}
#ifdef ATMOSPHERE_TABLES
// The look, set in Settings (src/physical_sky_settings.h) and passed by the summary pass to every lookup
// (physical_sky.hlsl, summary): physical_look_a() is the highlight curve's start, strength and whitening and
// the glow's strength; physical_look_b() the sun core's share and Henyey-Greenstein g, and the colour match.
// The summary pass itself reads them from its constants (PHYSICAL_LOOK_CONSTANTS).
#ifndef PHYSICAL_LOOK_CONSTANTS
float4 physical_look_a() {return physicalSummary[6];}
float4 physical_look_b() {return physicalSummary[7];}
#endif
// The sun's haze glow seen at lookup: the glow's lobe (g from the sky's glow) and a narrow core that makes the
// sun's bright spot. The moon's haze takes the glow's lobe alone, also at lookup.
float physical_glow_phase(float c,float g)
{
    float2 core=physical_look_b().xy;
    return (1-core.x)*physical_mie_phase(c,g)+core.x*physical_mie_phase(c,core.y);
}
float physical_halo() {return physical_look_a().w*min(8*atmosphereLight.w,2);}
// The sun's light and the moon's at the summary pass's gains (physical_sky.hlsl): [5].rgb both gains together, and in
// the w of [1] to [3] the sun's share of them per channel, all of it while the sun is up.
float3 physical_sun_share() {return float3(physicalSummary[1].w,physicalSummary[2].w,physicalSummary[3].w);}
float3 physical_sky_light(float3 sun,float3 moon)
{
    float3 share=physical_sun_share();
    return (sun*share+moon*(1-share))*physicalSummary[5].rgb;
}
// The highlight curve: the physical sky near a low sun is many times brighter than far from it, and under a
// classic sky's fixed exposure all of that would clip to a flat white disc. Luminance, in units of the
// display's white, passes unchanged up to the start and above it grows only logarithmically,
// start + k * ln(1 + (L - start) / k) with k = strength * start, which leaves the start with slope 1, so there is
// no break in the gradient for the eye to pick out as a contour, and brightness keeps falling away from the
// sun across the whole bright area; and as it is compressed (which also begins with slope 0) the colour goes
// toward white of the same luminance, by whitening * (1 - sqrt(compression)), as an overexposed source does.
float physical_highlight_level(float l)
{
    float4 look=physical_look_a();float k=max(look.y*look.x,1e-4);
    return l>look.x ? look.x+k*log(1+(l-look.x)/k) : l;
}
float3 physical_highlight(float3 color,float white)
{
    float l=dot(color,float3(.2126,.7152,.0722))/white;
    if(!(l>physical_look_a().x))return color;
    float shown=physical_highlight_level(l),compression=shown/l;
    return lerp(color*compression,(shown*white).xxx,saturate(physical_look_a().z*(1-sqrt(compression))));
}
// The physical sky toward `view` before its gains, each times its source: `sun` the sun's Rayleigh single and
// multiple scattering, `moon` everything the moon gives, its haze with the glow's lobe toward `view`, `glow` the
// sun's haze single scattering with the glow's phase, which depends only on the angle to the sun and is sharp
// near it. The moon's haze takes the Glow setting and the sky's moon_brightness (one half counts in full), as the
// sun's glow takes its gain: at the sky's gain alone its lobe made the halo brighter than the moon in it.
void physical_sky_parts_at(float2 uv,float3 view,out float3 sun,out float3 moon,out float3 glow)
{
    sun=(physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,0),0).rgb+physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,3),0).rgb)*physicalSunSource.rgb;
    moon=(physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,2),0).rgb+physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,5),0).rgb+
          physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,4),0).rgb*(physical_mie_phase(dot(view,physicalMoon.xyz),physicalSun.w)*physical_halo()))*physicalMoonSource.rgb;
    glow=physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,1),0).rgb*physical_glow_phase(dot(view,physicalSun.xyz),physicalSun.w)*physicalSunSource.rgb;
}
void physical_sky_parts(float3 view,out float3 sun,out float3 moon,out float3 glow) {physical_sky_parts_at(physical_view_uv(view,physicalMoon.w),view,sun,moon,glow);}
// The same read from the table toward `table`, with both bodies' haze lobes toward `view` (the haze toward
// surfaces, scene.hlsl).
void physical_sky_parts_from(float3 table,float3 view,out float3 sun,out float3 moon,out float3 glow)
{
    physical_sky_parts_at(physical_view_uv(table,physicalMoon.w),view,sun,moon,glow);
}
// The physical sky at given gains: the sun's and the moon's per channel, the glow's a single number so it keeps its
// physical colour; then the highlight curve, against `white`, the level that shows as white.
float3 physical_sky_at(float3 view,float3 gainSun,float3 gainMoon,float gainGlow,float white)
{
    float3 sun,moon,glow;physical_sky_parts(view,sun,moon,glow);
    return physical_highlight(sun*gainSun+moon*gainMoon+glow*gainGlow,white);
}
// The level that shows as white, which the summary pass finds from the exposure in force (physical_sky.hlsl).
#ifndef PHYSICAL_LOOK_CONSTANTS
float physical_white() {return max(physicalSummary[7].w,1e-3);}
#endif
// The narrow core of the sun's glow toward `view`, before the gains: the sun's bright spot.
float3 physical_glow_core_from(float3 table,float3 view)
{
    float2 uv=physical_view_uv(table,physicalMoon.w),core=physical_look_b().xy;
    return physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,1),0).rgb*core.x*physical_mie_phase(dot(view,physicalSun.xyz),core.y)*physicalSunSource.rgb;
}
float3 physical_glow_core(float3 view) {return physical_glow_core_from(view,view);}
// The physical sky as haze in front of something solid (a surface, a cloud) sends it: without the glow's core.
// The air along a line toward the sun that ends at a surface lies in that surface's shadow, so the sun's spot,
// which comes from just that line, never shows over it. Read toward `table`, the glow toward `view`.
float3 physical_sky_surface(float3 table,float3 view)
{
    float3 sun,moon,glow;physical_sky_parts_from(table,view,sun,moon,glow);
    return physical_highlight(physical_sky_light(sun,moon)+max(glow-physical_glow_core_from(table,view),0)*physicalSummary[0].z,physical_white());
}
// The part of physical_sky_surface(table, view) that the body casting the shadows scattered once: the sun while
// it is up (physical_sky_sunlit without the core), the moon after it sets (scene_lighting.cpp, light_direction);
// compressed as physical_sky_surface compresses the whole.
float3 physical_sky_surface_lit(float3 table,float3 view)
{
    float2 uv=physical_view_uv(table,physicalMoon.w);
    float3 lit;
    [branch] if(physicalSun.y<0 && physicalMoon.y>=0) {
        float3 rayleigh=physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,2),0).rgb;
        float3 haze=physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,4),0).rgb*(physical_mie_phase(dot(view,physicalMoon.xyz),physicalSun.w)*physical_halo());
        lit=physical_sky_light(0,(rayleigh+haze)*physicalMoonSource.rgb);
    } else {
        float3 rayleigh=physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,0),0).rgb;
        float3 haze=physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,1),0).rgb*(1-physical_look_b().x)*physical_mie_phase(dot(view,physicalSun.xyz),physicalSun.w);
        lit=physical_sky_light(rayleigh*physicalSunSource.rgb,0)+haze*physicalSummary[0].z*physicalSunSource.rgb;
    }
    float3 sun,moon,glow;physical_sky_parts_from(table,view,sun,moon,glow);
    float l=dot(physical_sky_light(sun,moon)+max(glow-physical_glow_core_from(table,view),0)*physicalSummary[0].z,float3(.2126,.7152,.0722))/physical_white();
    return l>physical_look_a().x ? lit*physical_highlight_level(l)/l : lit;
}
// The physical sky at the summary pass's gains (physical_sky_light, and [0].z the glow's).
float3 physical_sky(float3 view)
{
    float3 sun,moon,glow;physical_sky_parts(view,sun,moon,glow);
    return physical_highlight(physical_sky_light(sun,moon)+glow*physicalSummary[0].z,physical_white());
}
// The part of physical_sky(view) that is sunlight scattered once on its way to the eye: what air in the
// sun's shadow does not send. Compressed as physical_sky compresses the whole.
float3 physical_sky_sunlit(float3 view)
{
    float2 uv=physical_view_uv(view,physicalMoon.w);
    float3 rayleigh=physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,0),0).rgb;
    float3 haze=physicalSkyView.SampleLevel(PHYSICAL_SAMPLER,float3(uv,1),0).rgb*physical_glow_phase(dot(view,physicalSun.xyz),physicalSun.w);
    float3 sunlit=physical_sky_light(rayleigh*physicalSunSource.rgb,0)+haze*physicalSummary[0].z*physicalSunSource.rgb;
    float3 sun,moon,glow;physical_sky_parts(view,sun,moon,glow);
    float l=dot(physical_sky_light(sun,moon)+glow*physicalSummary[0].z,float3(.2126,.7152,.0722))/physical_white();
    return l>physical_look_a().x ? sunlit*physical_highlight_level(l)/l : sunlit;
}
#endif
// The haze toward a surface: the extinction per metre at the camera's height, and the optical depth over
// `distance` metres toward `dir` through the two exponential layers on a flat ground (ozone is too high to
// matter this close).
float3 physical_local_extinction()
{
    float h=max(physicalMoon.w-physicalGround,0);
    return physicalRayleigh.rgb*exp(-h/physicalRayleighHeight)+physicalRayleigh.w*exp(-h/physicalMieHeight);
}
float3 physical_haze_depth(float3 dir,float distance)
{
    float h=max(physicalMoon.w-physicalGround,0);
    // (1 - e^-x)/x along the ray, which falls to 1 for a level one.
    float x=dir.y*distance/physicalRayleighHeight,y=dir.y*distance/physicalMieHeight;
    float rayleigh=abs(x)>1e-4 ? (1-exp(-x))/x : 1-x/2,mie=abs(y)>1e-4 ? (1-exp(-y))/y : 1-y/2;
    return distance*(physicalRayleigh.rgb*exp(-h/physicalRayleighHeight)*rayleigh+physicalRayleigh.w*exp(-h/physicalMieHeight)*mie);
}
#ifdef ATMOSPHERE_TRANSMITTANCE
// What comes through along the whole of the sky's ray toward `dir` from the camera, the ray the sky table
// was built along: below the horizon, the horizon's (the sky there is the horizon's too).
float3 physical_whole_ray(float3 dir)
{
    float r=physicalMoon.w,horizon=physical_horizon(r)+2e-4;
    float mu=sin(max(asin(clamp(dir.y,-1,1)),horizon));
    return physicalTransmittance.SampleLevel(PHYSICAL_SAMPLER,physical_transmittance_uv(r,mu),0).rgb;
}
// How much dimmer a body toward `dir` is than one overhead: the sun, moon and stars (sky_bodies.hlsl).
float3 physical_dimming(float3 dir)
{
    float3 zenith=physicalTransmittance.SampleLevel(PHYSICAL_SAMPLER,physical_transmittance_uv(physicalMoon.w,1),0).rgb;
    return physical_whole_ray(dir)/max(zenith,1e-6);
}
#endif
