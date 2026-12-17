#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// A diagnostic for the main view's blended faces, never saved and with no Settings page (agent settings only): the
// classes of blended face it leaves out, to see what each costs (FaceMaterial::blend_class, and 32 for a face in none
// of them), and the objects it applies to: 0 all, above 0 those wholly past that many metres from the eye, below 0
// those that come nearer than that many.
struct TransparencySettings {
    float skip_classes=0,skip_range=0;
    bool operator==(const TransparencySettings&) const = default;
};
struct TransparencyControl {
    const char* id; const char* key; float TransparencySettings::*member; float fallback,minimum,maximum; bool whole=false;
};
inline constexpr TransparencyControl transparency_diagnostics[]{
    {"skip-classes","graphics.transparency.skip_classes",&TransparencySettings::skip_classes,0.f,0.f,63.f,true},
    {"skip-range","graphics.transparency.skip_range",&TransparencySettings::skip_range,0.f,-1024.f,1024.f,true},
};
inline TransparencySettings bounded_transparency_settings(TransparencySettings value) {
    for(const auto& control:transparency_diagnostics) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
}
