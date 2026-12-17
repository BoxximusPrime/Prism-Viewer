#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// Photo mode's depth of field (shaders/depth_of_field.hlsl). The aperture and the focus belong to the picture and
// are set in photo mode; these decide how the blur is drawn, and are kept.
struct DepthOfFieldSettings {
    float samples=64.f; // samples in a wide circle; fewer leave more grain for the antialiasing to average
    float reach=3.f;    // the radius of the widest circle drawn, as a percentage of the picture's height
    float crisp=.5f;    // how crisp a circle's edge is, 0 (soft, even) to 1.5 (crisp, more grain)
    bool operator==(const DepthOfFieldSettings&) const = default;
};
struct DepthOfFieldControl {
    const char* id; const char* key; float DepthOfFieldSettings::*member; float fallback,minimum,maximum; bool whole=false;
};
inline constexpr DepthOfFieldControl depth_of_field_controls[]{
    {"dof-samples","graphics.depth_of_field.samples",&DepthOfFieldSettings::samples,64.f,16.f,192.f,true},
    {"dof-reach","graphics.depth_of_field.reach",&DepthOfFieldSettings::reach,3.f,1.f,5.f},
    {"dof-crisp","graphics.depth_of_field.crisp",&DepthOfFieldSettings::crisp,.5f,0.f,1.5f},
};
inline DepthOfFieldSettings bounded_depth_of_field_settings(DepthOfFieldSettings value) {
    for(const auto& control:depth_of_field_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
}
