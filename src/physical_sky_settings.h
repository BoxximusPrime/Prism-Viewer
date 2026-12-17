#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// How the experimental physical sky looks (shaders/physical_sky.hlsl and physical_sky.hlsli;
// doc/environment-settings.md, "Status of the physical sky"). Only under a region's sky with the physical sky
// on. Every value is live; the defaults are the tuned look, which Reset restores.
struct PhysicalSkySettings {
    bool matched=true;            // brightness matched to Second Life's sky; off, a fixed gain (the physical fall in brightness shows)
    float colour_match=1;         // 0 the physical colour of the sky away from the sun, 1 the region's average colour
    float highlight_start=.35f;   // share of white at which the sky near the sun starts to be compressed
    float highlight_strength=.4f; // how quickly it brightens past that: lower keeps the bright area smaller
    float highlight_whitening=.95f; // how far compressed light goes toward white, as an overexposed source does
    float sun_core=.5f;           // share of the sun's glow in its small bright core
    float sun_core_width=.25f;       // the core's width; 1 is the tuned look (Henyey-Greenstein g of 0.98)
    float glow_strength=.15f;        // the glow around the sun, times its fitted brightness
    float haze_amount=.7f;          // the haze (aerosol) in the air, times what the region's sky gives
    float air_amount=1.25f;           // the air's own blue scattering (Rayleigh), times what the region's sky gives
    float altitude_effect=0.f;      // 0 the sky always as seen from sea level, 1 from the camera's real height
    float fog_match=.2f;            // 0 the physical haze toward surfaces, 1 as thick at the ground as the region's own fog
    float ozone_amount=1;         // ozone's lavender, times what the sky's blueness gives (none for a grey sky)
    bool operator==(const PhysicalSkySettings&) const = default;
};
// The sun core's Henyey-Greenstein g for a width: 0.98 at 1, narrower below and wider above.
inline float physical_sun_core_g(float width) {return std::clamp(1-.02f*width,.8f,.999f);}
struct PhysicalSkyControl {
    const char* id; const char* key; float PhysicalSkySettings::*member; float fallback,minimum,maximum;
};
inline constexpr PhysicalSkyControl physical_sky_controls[]{
    {"physical-sky-colour","graphics.physical_sky.colour_match",&PhysicalSkySettings::colour_match,1.0f,0.0f,1.0f},
    {"physical-sky-highlight-start","graphics.physical_sky.highlight_start",&PhysicalSkySettings::highlight_start,.35f,0.2f,1.0f},
    {"physical-sky-highlight-strength","graphics.physical_sky.highlight_strength",&PhysicalSkySettings::highlight_strength,.4f,0.05f,1.0f},
    {"physical-sky-highlight-whitening","graphics.physical_sky.highlight_whitening",&PhysicalSkySettings::highlight_whitening,.95f,0.0f,2.0f},
    {"physical-sky-sun-core","graphics.physical_sky.sun_core",&PhysicalSkySettings::sun_core,.5f,0.0f,0.5f},
    {"physical-sky-sun-core-width","graphics.physical_sky.sun_core_width",&PhysicalSkySettings::sun_core_width,.25f,0.25f,4.0f},
    {"physical-sky-glow","graphics.physical_sky.glow_strength",&PhysicalSkySettings::glow_strength,.15f,0.0f,4.0f},
    {"physical-sky-haze","graphics.physical_sky.haze_amount",&PhysicalSkySettings::haze_amount,.7f,0.0f,4.0f},
    {"physical-sky-air","graphics.physical_sky.air_amount",&PhysicalSkySettings::air_amount,1.25f,0.0f,4.0f},
    {"physical-sky-altitude","graphics.physical_sky.altitude_effect",&PhysicalSkySettings::altitude_effect,0.f,0.0f,1.0f},
    {"physical-sky-fog","graphics.physical_sky.fog_match",&PhysicalSkySettings::fog_match,.2f,0.0f,1.0f},
    {"physical-sky-ozone","graphics.physical_sky.ozone_amount",&PhysicalSkySettings::ozone_amount,1.0f,0.0f,2.0f},
};
inline PhysicalSkySettings bounded_physical_sky_settings(PhysicalSkySettings value) {
    for(const auto& control:physical_sky_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
}
