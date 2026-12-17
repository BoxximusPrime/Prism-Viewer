#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// Volumetric fog (shaders/fog_volume.hlsl; doc/environment-settings.md, phase 6b). Only under a region's
// sky. Off, its haze is Second Life's, worked out per pixel. On, the same haze is built through a volume
// in front of the camera, so the part of it the sun lights goes missing where the sun's shadow falls,
// and an optional extra mist in the sky's own colours, thickest near the camera, makes that show.
struct VolumetricFogSettings {
    bool enabled=true;
    float shadowing=0.5f; // how much of the haze's sunlight shadows take away, 0 (none) to 1 (all)
    float density=0.15f;   // the extra mist near the camera, 0 (Second Life's haze alone) to 1 (thick)
    // Metres from the camera with no mist; it thickens to full density by twice this, so it has no edge.
    // Shafts are long columns of lit air, so most of each stays in view.
    float start=16.0f;
    // How much of the sky's ambient light the mist scatters, 0 to 1. Only the sunlit part makes
    // shafts; the ambient part adds the same veil in every direction.
    float ambient=0.4f;
    bool operator==(const VolumetricFogSettings&) const = default;
};
// The extra mist's extinction per metre at density 1: at that density a quarter of what lies 64 m
// away shows through it.
inline constexpr float volumetric_fog_mist=.02f;
struct VolumetricFogControl {
    const char* id; const char* key; float VolumetricFogSettings::*member; float fallback,minimum,maximum;
};
inline constexpr VolumetricFogControl volumetric_fog_controls[]{
    {"volumetric-fog-shadowing","graphics.volumetric_fog.shadowing",&VolumetricFogSettings::shadowing,0.5f,0.0f,1.0f},
    {"volumetric-fog-density","graphics.volumetric_fog.density",&VolumetricFogSettings::density,0.15f,0.0f,1.0f},
    {"volumetric-fog-start","graphics.volumetric_fog.start",&VolumetricFogSettings::start,16.0f,0.0f,16.0f},
    {"volumetric-fog-ambient","graphics.volumetric_fog.ambient",&VolumetricFogSettings::ambient,0.4f,0.0f,1.0f},
};
inline VolumetricFogSettings bounded_volumetric_fog_settings(VolumetricFogSettings value) {
    for(const auto& control:volumetric_fog_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
}
