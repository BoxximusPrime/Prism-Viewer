#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// Ambient occlusion darkens ambient light on opaque surfaces where nearby geometry hides the sky.
struct AmbientOcclusionSettings {
    bool enabled=true;
    float strength=0.7f;  // how much of the computed darkening is applied, 0 (none) to 1 (all); up to 2 deepens it
    float radius=1.4f;   // metres within which geometry occludes a surface
    float falloff=0.65f;   // share of the radius over which that fades out, from abrupt to gradual
    float contrast=2.6f;  // exponent on the result: higher deepens creases and leaves open areas alone
    bool operator==(const AmbientOcclusionSettings&) const = default;
};
struct AmbientOcclusionControl {
    const char* id; const char* key; float AmbientOcclusionSettings::*member; float fallback,minimum,maximum;
};
inline constexpr AmbientOcclusionControl ambient_occlusion_controls[]{
    {"ambient-occlusion-strength","graphics.ambient_occlusion.strength",&AmbientOcclusionSettings::strength,0.7f,0.0f,2.0f},
    {"ambient-occlusion-radius","graphics.ambient_occlusion.radius",&AmbientOcclusionSettings::radius,1.4f,0.1f,3.0f},
    {"ambient-occlusion-falloff","graphics.ambient_occlusion.falloff",&AmbientOcclusionSettings::falloff,0.65f,0.1f,1.0f},
    {"ambient-occlusion-contrast","graphics.ambient_occlusion.contrast",&AmbientOcclusionSettings::contrast,2.6f,0.5f,4.0f},
};
inline AmbientOcclusionSettings bounded_ambient_occlusion_settings(AmbientOcclusionSettings value) {
    for(const auto& control:ambient_occlusion_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
}
