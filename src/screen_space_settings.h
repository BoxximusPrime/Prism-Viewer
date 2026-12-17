#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// Light found on screen (shaders/screen_space.hlsl), from the main view's opaque depth and colour at
// half its size. Global illumination is off by default, reflections on. Whole numbers are held as floats, as the sliders give them.

// Screen-space global illumination: light bounced between nearby surfaces, added to ambient light.
struct ScreenGISettings {
    bool enabled=false;
    float strength=1.0f;  // how much of the bounced light is added, 0 (none) to 2
    float radius=3.0f;    // metres within which surfaces light each other
    float directions=2;   // directions searched around each pixel
    float steps=4;        // samples taken each way along a direction
    float steadiness=.9f; // share of earlier frames' result kept: higher is smoother and slower to follow change
    bool operator==(const ScreenGISettings&) const = default;
};
struct ScreenGIControl {
    const char* id; const char* key; float ScreenGISettings::*member; float fallback,minimum,maximum; bool whole;
};
inline constexpr ScreenGIControl screen_gi_controls[]{
    {"ssgi-strength","graphics.ssgi.strength",&ScreenGISettings::strength,1.0f,0.0f,2.0f,false},
    {"ssgi-radius","graphics.ssgi.radius",&ScreenGISettings::radius,3.0f,0.5f,8.0f,false},
    {"ssgi-directions","graphics.ssgi.directions",&ScreenGISettings::directions,2,1,4,true},
    {"ssgi-steps","graphics.ssgi.steps",&ScreenGISettings::steps,4,2,8,true},
    {"ssgi-steadiness","graphics.ssgi.steadiness",&ScreenGISettings::steadiness,.9f,0.0f,.97f,false},
};
// Screen-space reflections: what smooth surfaces reflect of the scene on screen, in place of the
// reflection probes' picture wherever a reflected ray finds it.
struct ScreenReflectionSettings {
    bool enabled=true;
    float strength=1.0f;  // share of what was found that replaces the probes' reflection, 0 (none) to 1
    float distance=16.0f; // metres a reflected ray is followed
    float steps=24;       // depth samples along a ray
    float thickness=.35f; // metres behind a surface within which a ray counts as meeting it
    float roughness=.6f;  // surfaces rougher than this show none; it fades out approaching it
    bool operator==(const ScreenReflectionSettings&) const = default;
};
struct ScreenReflectionControl {
    const char* id; const char* key; float ScreenReflectionSettings::*member; float fallback,minimum,maximum; bool whole;
};
inline constexpr ScreenReflectionControl screen_reflection_controls[]{
    {"ssr-strength","graphics.ssr.strength",&ScreenReflectionSettings::strength,1.0f,0.0f,1.0f,false},
    {"ssr-distance","graphics.ssr.distance",&ScreenReflectionSettings::distance,16.0f,2.0f,64.0f,true},
    {"ssr-steps","graphics.ssr.steps",&ScreenReflectionSettings::steps,24,8,64,true},
    {"ssr-thickness","graphics.ssr.thickness",&ScreenReflectionSettings::thickness,.35f,.05f,2.0f,false},
    {"ssr-roughness","graphics.ssr.roughness",&ScreenReflectionSettings::roughness,.6f,.1f,1.0f,false},
};
template<class Settings,class Controls> Settings bounded_screen_settings(Settings value,const Controls& controls) {
    for(const auto& control:controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
        if(control.whole)v=std::round(v);
    }
    return value;
}
inline ScreenGISettings bounded_screen_gi_settings(ScreenGISettings value) {return bounded_screen_settings(value,screen_gi_controls);}
inline ScreenReflectionSettings bounded_screen_reflection_settings(ScreenReflectionSettings value) {return bounded_screen_settings(value,screen_reflection_controls);}
}
