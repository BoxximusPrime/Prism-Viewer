#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace prism {
struct WaterSettings {
    float wave_scale=0.25f;
    float wave_strength=0.55f;
    float ripples=1.0f; // the waves from a few centimetres to half a metre, over the broad waves and the chop
    float wave_speed=0.65f;
    float shallow_damping=1.0f;
    float clarity=0.35f;
    float underwater_clarity=2.3f; // with the eye under the water, how much further it sees and how much less the depth dims
    float roughness=0.13f;
    float glitter=0.0f; // the wave slopes finer than the wave texture shows, which spread the sun's glint
    float reflections=1.0f;
    float refraction=1.0f;
    float foam=0.0f;
    float caustics=0.6f;
    float caustic_speed=1.85f; // how fast the caustics move, on their own clock
    float caustic_size=0.55f;  // their cells, about 1.2 m at 1
    // Under the water: the sunlight the water scatters toward the eye, in shafts (0 leaves it out).
    float god_rays=3.0f;
    bool nearby_reflections=true;
    // The scene mirrored in the water plane, drawn again as the frames go by (Renderer::draw), which the
    // surface then shows in place of the reflection probes and the nearby reflections. Its picture is this
    // share of the window's size each way.
    bool planar_reflections=true;
    bool cloud_reflections=true; // the clouds in the sky it reflects (Renderer::draw_cloud_panorama)
    float planar_resolution=1.0f;
    // The picture is drawn only while the water in view covers at least this percentage of it; below, the surface
    // shows the probes, the sky and the nearby reflections.
    float planar_minimum=2.0f;
    // Wakes (shaders/water_wake.hlsl): the waves raised by what moves through the surface. Their height (0
    // leaves them out), how fast they travel, how long they and their foam last, and how much foam is left.
    float wakes=1.0f;
    float wake_speed=1.0f;
    float wake_life=1.0f;
    float wake_foam=1.0f;
    // How much of a region's or parcel's own Second Life water Prism's takes (water_look): 0 leaves Prism's own everywhere.
    float region=1.0f;
    bool operator==(const WaterSettings&) const = default;
};
// Something standing in the water's surface, for the wakes: the outline of what it displaces there, as an
// ellipse in the renderer's x and z (`length` along the direction whose cosine and sine these are, `width`
// across it; both half sizes, zero when it is not in the surface).
struct WaterOutline {
    float x=0,z=0,cos=1,sin=0,length=0,width=0;
    bool operator==(const WaterOutline&) const = default;
};
// An outline now and a frame ago, and how far below the surface the thing reaches (metres).
struct WaterWake {WaterOutline now,before;float depth=0;};
inline constexpr std::size_t water_wake_limit=64; // water_wake.hlsl's arrays
inline constexpr float water_wake_reach=60;       // metres from the eye, past which nothing raises one
struct WaterControl {
    const char* id; const char* key; float WaterSettings::*member; float fallback,minimum,maximum;
};
inline constexpr WaterControl water_controls[]{
    {"water-wave-scale","graphics.water.wave_scale",&WaterSettings::wave_scale,0.25f,0.1f,4.0f},
    {"water-wave-strength","graphics.water.wave_strength",&WaterSettings::wave_strength,0.55f,0.0f,2.0f},
    {"water-ripples","graphics.water.ripples",&WaterSettings::ripples,1.0f,0.0f,3.0f},
    {"water-wave-speed","graphics.water.wave_speed",&WaterSettings::wave_speed,0.65f,0.0f,3.0f},
    {"water-shallow-damping","graphics.water.shallow_damping",&WaterSettings::shallow_damping,1.0f,0.0f,1.0f},
    {"water-clarity","graphics.water.clarity",&WaterSettings::clarity,0.35f,0.25f,4.0f},
    {"water-underwater-clarity","graphics.water.underwater_clarity",&WaterSettings::underwater_clarity,2.3f,0.25f,4.0f},
    {"water-roughness","graphics.water.roughness",&WaterSettings::roughness,0.13f,0.02f,0.5f},
    {"water-glitter","graphics.water.glitter",&WaterSettings::glitter,0.0f,0.0f,4.0f},
    {"water-reflections","graphics.water.reflections",&WaterSettings::reflections,1.0f,0.0f,1.0f},
    {"water-refraction","graphics.water.refraction",&WaterSettings::refraction,1.0f,0.0f,2.0f},
    {"water-foam","graphics.water.foam",&WaterSettings::foam,0.0f,0.0f,2.0f},
    {"water-caustics","graphics.water.caustics",&WaterSettings::caustics,0.6f,0.0f,3.0f},
    {"water-caustic-speed","graphics.water.caustic_speed",&WaterSettings::caustic_speed,1.85f,0.0f,3.0f},
    {"water-caustic-size","graphics.water.caustic_size",&WaterSettings::caustic_size,0.55f,0.25f,4.0f},
    {"water-god-rays","graphics.water.god_rays",&WaterSettings::god_rays,3.0f,0.0f,3.0f},
    {"water-planar-resolution","graphics.water.planar_resolution",&WaterSettings::planar_resolution,1.0f,0.25f,1.0f},
    {"water-planar-minimum","graphics.water.planar_minimum",&WaterSettings::planar_minimum,2.0f,0.0f,10.0f},
    {"water-wakes","graphics.water.wakes",&WaterSettings::wakes,1.0f,0.0f,3.0f},
    {"water-wake-speed","graphics.water.wake_speed",&WaterSettings::wake_speed,1.0f,0.25f,3.0f},
    {"water-wake-life","graphics.water.wake_life",&WaterSettings::wake_life,1.0f,0.25f,4.0f},
    {"water-wake-foam","graphics.water.wake_foam",&WaterSettings::wake_foam,1.0f,0.0f,3.0f},
    {"water-region","graphics.water.region",&WaterSettings::region,1.0f,0.0f,1.0f},
};
inline WaterSettings bounded_water_settings(WaterSettings value) {
    for(const auto& control:water_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
// A region's or parcel's own Second Life water (doc/environment-settings.md, sections 4 and 16.6, phase 7), as the
// renderer gets it: the values as stored, Second Life space (x east, y north). The defaults are Second Life's default water.
struct RegionWater {
    std::array<float,3> fog_color{.0156f,.149f,.2509f}; // sRGB
    float fog_density=2,underwater_fog_mod=.25f,fresnel_scale=.3999f,fresnel_offset=.5f;
    float scale_above=.0299f,scale_below=.2f,blur_multiplier=.04f;
    std::array<float,3> normal_scale{2,2,2};
    std::array<float,2> wave1{1.04999f,-.42f},wave2{1.10999f,-1.16f};
    bool operator==(const RegionWater&) const = default;
};
// What Prism's water takes from a region's. Prism's own water stands for Second Life's default water, so the default
// changes nothing; a creator's water moves Prism's as far as it differs from the default, and the user's sliders then act
// on the result as they do on Prism's own.
struct WaterLook {
    // The colour deep water takes, times the light that reaches it (scene.hlsl water_inscatter), and the share of the
    // light it absorbs per metre at clarity 1, red, green and blue.
    std::array<float,3> colour{.025f,.18f,.22f},absorption{.33f,.1125f,.0525f};
    // With the eye under the water its absorption is taken this many times what it is from above, before the user's
    // underwater clarity.
    float underwater=1;
    // Second Life's reflection weight, its scale and offset (water.hlsl): the default's leave Prism's Fresnel as it is.
    float fresnel_scale=.3999f,fresnel_offset=.5f;
    // How much more the waves tilt the reflected ray across render x and z than Prism's own waves do.
    float tilt_x=1,tilt_z=1;
    // The waves' turn from Prism's own direction (render x toward z), as a cosine and a sine.
    float turn_cos=1,turn_sin=0;
    // Times the user's wave and caustic speed and refraction (the latter by the side the eye is on); added to their roughness.
    float wave_speed=1,refraction_above=1,refraction_below=1,roughness=0;
    bool operator==(const WaterLook&) const = default;
};
// Second Life's fog colour is sRGB; in linear light, deep water as bright as a matte surface of that colour takes this
// many times it (scene.hlsl water_inscatter's light is the sky's and a share of the sun's, not the sun on a flat face).
inline constexpr float region_water_colour_scale=3.0f;
// The grey absorption per metre that stands for Second Life's at its default density (twice its 0.98 per unit, as
// Prism's own water is murkier than Second Life's default).
inline constexpr float region_water_absorption=.08f;
inline float water_linear(float c) {return c<=.04045f ? c/12.92f : std::pow((c+.055f)/1.055f,2.4f);}
// `share`: WaterSettings::region.
inline WaterLook water_look(const RegionWater& region,float share) {
    WaterLook look;const RegionWater standard;
    share=std::isfinite(share) ? std::clamp(share,0.f,1.f) : 1.f;
    if(!(share>0))return look;
    const auto value=[](float v,float fallback,float low,float high) {return std::isfinite(v) ? std::clamp(v,low,high) : fallback;};
    // The colour: the further the creator's is from the default, the more of Prism's own it replaces. Second Life's deep
    // water shows its fog colour times (kd / (kd + ks es))^(1/1.7) (waterFogF.glsl), taken here at an ordinary sun and look.
    float apart=0;std::array<float,3> fog{};
    for(int i=0;i<3;++i) {fog[i]=value(region.fog_color[i],standard.fog_color[i],0,1);apart+=(fog[i]-standard.fog_color[i])*(fog[i]-standard.fog_color[i]);}
    const float t=std::clamp((std::sqrt(apart)-.02f)/.13f,0.f,1.f),weight=share*t*t*(3-2*t);
    const float density=value(region.fog_density,2,.001f,100),deep=std::pow(density/(density+.35f),1/1.7f);
    // The density: Second Life's fog veils what lies behind it as if its absorption grew as the density to the 0.7th
    // (the 1/1.7 power above); grey where the creator's colour is.
    const float thicker=std::clamp(std::pow(density/2,.7f*share),.01f,50.f);
    for(int i=0;i<3;++i) {
        look.colour[i]=std::lerp(look.colour[i],region_water_colour_scale*water_linear(fog[i])*deep,weight);
        look.absorption[i]=std::lerp(look.absorption[i],region_water_absorption,weight)*thicker;
    }
    // Under the water Second Life raises the density to underwater_fog_mod (none at 0), taken relative to what its default does.
    const auto below=[](float kd,float mod) {return mod>0 ? std::pow(kd,std::min(mod,10.f))/kd : 1.f;};
    look.underwater=std::clamp(std::pow(below(density,value(region.underwater_fog_mod,.25f,0,20))/below(2,.25f),share),.02f,50.f);
    look.fresnel_scale=std::lerp(standard.fresnel_scale,value(region.fresnel_scale,standard.fresnel_scale,0,1),share);
    look.fresnel_offset=std::lerp(standard.fresnel_offset,value(region.fresnel_offset,standard.fresnel_offset,0,1),share);
    // normal_scale tilts only the reflected ray in Second Life (waterF.glsl wave_ibl, its z doubled): by x/z and y/z, so a
    // uniform scale changes nothing. Second Life's y is render z.
    const float sz=std::max(value(region.normal_scale[2],2,0,10),.01f);
    look.tilt_x=std::lerp(1.f,std::min(value(region.normal_scale[0],2,0,10)/sz,4.f),share);
    look.tilt_z=std::lerp(1.f,std::min(value(region.normal_scale[1],2,0,10)/sz,4.f),share);
    // The waves: Second Life's normal maps scroll by wave1 and wave2, so the big waves travel toward -wave1, as fast as it is
    // long. Prism's waves keep their own form and turn and speed up by as much as the region's differ from the default's.
    const std::array<float,2> w1{value(region.wave1[0],standard.wave1[0],-20,20),value(region.wave1[1],standard.wave1[1],-20,20)},
        w2{value(region.wave2[0],standard.wave2[0],-20,20),value(region.wave2[1],standard.wave2[1],-20,20)};
    const auto length=[](const std::array<float,2>& v) {return std::sqrt(v[0]*v[0]+v[1]*v[1]);};
    if(length(w1)>1e-4f) {
        // Toward -wave1, in render x and z (z is Second Life's -y).
        const float turn=share*(std::atan2(w1[1],-w1[0])-std::atan2(standard.wave1[1],-standard.wave1[0]));
        look.turn_cos=std::cos(turn);look.turn_sin=std::sin(turn);
    }
    look.wave_speed=std::clamp(std::lerp(1.f,(length(w1)/length(standard.wave1)+length(w2)/length(standard.wave2))*.5f,share),0.f,3.f);
    look.refraction_above=std::lerp(1.f,std::min(value(region.scale_above,standard.scale_above,0,3)/standard.scale_above,4.f),share);
    look.refraction_below=std::lerp(1.f,std::min(value(region.scale_below,standard.scale_below,0,3)/standard.scale_below,4.f),share);
    // Second Life's reflections are as rough as twice blur_multiplier (lldrawpoolwater.cpp); its default is Prism's 0.07 or so.
    look.roughness=share*2*(value(region.blur_multiplier,standard.blur_multiplier,0,.5f)-standard.blur_multiplier);
    return look;
}
// The user's settings as a region's water moves them, with the eye on the side of the surface `underwater` says.
inline WaterSettings region_tuned(WaterSettings user,const WaterLook& look,bool underwater) {
    user=bounded_water_settings(user);
    // The caustics come from the waves: still water holds them still.
    user.wave_speed=std::clamp(user.wave_speed*look.wave_speed,0.f,3.f);user.caustic_speed=std::clamp(user.caustic_speed*look.wave_speed,0.f,3.f);
    user.refraction=std::clamp(user.refraction*(underwater ? look.refraction_below : look.refraction_above),0.f,2.f);
    // Past the slider's 0.5: a creator's matte water.
    user.roughness=std::clamp(user.roughness+look.roughness,.02f,1.f);
    return user;
}
}
