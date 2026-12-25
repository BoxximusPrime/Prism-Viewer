#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// The sun's lens flare (shaders/sun_flare.hlsl): rays about the sun, and ghosts of it on the line through the middle of
// the view. Only while the sun itself is in view.
struct SunFlareSettings {
    bool enabled=true;
    float strength=1.f; // of all of it
    float rays=.45f,ghosts=1.f; // of each part
    bool operator==(const SunFlareSettings&) const = default;
};
struct SunFlareControl {
    const char* id; const char* key; float SunFlareSettings::*member; float fallback,minimum,maximum;
};
inline constexpr SunFlareControl sun_flare_controls[]{
    {"sun-flare-strength","graphics.sun_flare.strength",&SunFlareSettings::strength,1.f,.1f,3.f},
    {"sun-flare-rays","graphics.sun_flare.rays",&SunFlareSettings::rays,.45f,0.f,2.f},
    {"sun-flare-ghosts","graphics.sun_flare.ghosts",&SunFlareSettings::ghosts,1.f,0.f,2.f},
};
inline SunFlareSettings bounded_sun_flare_settings(SunFlareSettings value) {
    for(const auto& control:sun_flare_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
}
