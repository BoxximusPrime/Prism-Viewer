#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// How avatar skin is shaded (shaders/scene.hlsl, SkinSurface; shaders/skin_diffusion.hlsl). Light
// that enters skin travels a little way inside it: it spreads under the surface around where it
// landed, and comes out of the far side of thin parts. Faces are skin when their colour is one of
// the bakes painted on the body (avatar::skin_bake). `samples` is a whole number held as a float,
// as the slider gives it.
struct SkinSettings {
    bool enabled=true;
    float strength=1.0f;     // how much of the spread of light under the surface is applied, 0 (none) to 1 (all)
    float transmission=1.0f; // how much of the light through thin parts is applied, 0 (none) to 2
    float distance=1.9f;     // millimetres red light travels inside skin; green and blue travel less far
    float range=24.0f;       // metres from the camera at which both have faded out
    float samples=3;         // samples each side of a pixel in each of the two spreading passes
    // Other worn meshes, such as hair, block light through thin parts: openness is measured against
    // the whole outfit (avatar_frame.cpp, outfit_depth) instead of each mesh alone.
    bool outfit=true;
    // Blended faces on avatars, such as hair, cast sun shadows where at least half opaque. Independent
    // of `enabled`: it changes what casts, so hair shades the head and ears under it.
    bool hair_shadows=true;
    // Tints every face shaded as skin, whether or not skin shading is on: green where it shows a bake,
    // magenta where it is a layer found over the head's skin (avatar::OutfitDepth::layers), orange
    // where it is only skin because another face of its mesh shows a bake. Not saved.
    bool show=false;
    bool operator==(const SkinSettings&) const = default;
};
// How far green and blue light travel inside skin, as shares of the distance red does.
inline constexpr float skin_scatter_green=.4f,skin_scatter_blue=.24f;
struct SkinControl {
    const char* id; const char* key; float SkinSettings::*member; float fallback,minimum,maximum; bool whole;
};
inline constexpr SkinControl skin_controls[]{
    {"skin-strength","graphics.skin.strength",&SkinSettings::strength,1.0f,0.0f,1.0f,false},
    {"skin-transmission","graphics.skin.transmission",&SkinSettings::transmission,1.0f,0.0f,2.0f,false},
    {"skin-distance","graphics.skin.distance",&SkinSettings::distance,1.9f,0.5f,6.0f,false},
    {"skin-range","graphics.skin.range",&SkinSettings::range,24.0f,4.0f,64.0f,true},
    {"skin-samples","graphics.skin.samples",&SkinSettings::samples,3,3,12,true},
};
inline SkinSettings bounded_skin_settings(SkinSettings value) {
    for(const auto& control:skin_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
        if(control.whole)v=std::round(v);
    }
    return value;
}
}
