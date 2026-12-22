#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace prism {
// Clouds (doc/environment-settings.md, "Status of the clouds"). Only under a region's sky. Off draws
// none; flat draws Second Life's own cloud layer on the sky; volumetric ray-marches a layer of clouds
// in the world from the same values (shaders/clouds.hlsl). Either way a region's own cloud settings
// drive the look; the tuning values below multiply or offset them and are neutral at their defaults.
enum class CloudMode : unsigned {off,flat,volumetric};
enum class CloudQuality : unsigned {low,medium,high};
struct CloudSettings {
    CloudMode mode=CloudMode::volumetric;
    CloudQuality quality=CloudQuality::high;
    float altitude=4800.f;   // metres above the region's zero where the volumetric layer starts
    float thickness=1600.f;  // metres from the layer's base to its top
    float coverage=0;      // added to the sky's cloud cover (cloud_shadow); 0 keeps the region's
    float density=.35f;       // how thick the clouds are inside, times the sky's density
    float size=.6f;          // how large the cloud pattern is, times the sky's cloud scale
    float detail=3.f;        // how much the edges are worn into wisps
    float sunlight=1.1f;      // sunlight on the clouds
    float ambient=.9f;       // light from the sky around the clouds
    float silver=.6f;        // the bright rim seen looking toward the sun
    float shadow=1.5f;        // how much the clouds shade their own insides and undersides
    float billows=2.f;       // volumetric: soft edges and shading between bulges (0 is the old hard-edged look)
    float drift=.35f;         // how fast the clouds move, times the sky's scroll rate
    float haze=.5f;          // how much distant clouds fade into the sky's haze
    // Volumetric: how far below the display's white bright parts start to be compressed (0 clips them flat white).
    float highlights=1.8f;
    // Moonlight on volumetric clouds, which Second Life's clouds do not get (0 is Second Life's).
    float moonlight=3.7f;
    // The clouds in what shiny surfaces reflect; the water has its own switch (water_settings.h). 0 leaves them out.
    float reflections=1.f;
    bool operator==(const CloudSettings&) const = default;
};
struct CloudControl {
    const char* id; const char* key; float CloudSettings::*member; float fallback,minimum,maximum;
};
// The sliders of the Clouds page, in its order (ui/settings.rml).
inline constexpr CloudControl cloud_controls[]{
    {"cloud-altitude","graphics.clouds.altitude",&CloudSettings::altitude,4800.f,500.f,8000.f},
    {"cloud-thickness","graphics.clouds.thickness",&CloudSettings::thickness,1600.f,300.f,3000.f},
    {"cloud-coverage","graphics.clouds.coverage",&CloudSettings::coverage,0.f,-.5f,.5f},
    {"cloud-density","graphics.clouds.density",&CloudSettings::density,.35f,.25f,4.f},
    {"cloud-size","graphics.clouds.size",&CloudSettings::size,.6f,.25f,4.f},
    {"cloud-detail","graphics.clouds.detail",&CloudSettings::detail,3.f,0.f,3.f},
    {"cloud-sunlight","graphics.clouds.sunlight",&CloudSettings::sunlight,1.1f,0.f,3.f},
    {"cloud-ambient","graphics.clouds.ambient",&CloudSettings::ambient,.9f,0.f,3.f},
    {"cloud-silver","graphics.clouds.silver",&CloudSettings::silver,.6f,0.f,3.f},
    {"cloud-shadow","graphics.clouds.shadow",&CloudSettings::shadow,1.5f,0.f,3.f},
    {"cloud-billows","graphics.clouds.billows",&CloudSettings::billows,2.f,0.f,2.f},
    {"cloud-drift","graphics.clouds.drift",&CloudSettings::drift,.35f,0.f,5.f},
    {"cloud-haze","graphics.clouds.haze",&CloudSettings::haze,.5f,0.f,3.f},
    {"cloud-highlights","graphics.clouds.highlights",&CloudSettings::highlights,1.8f,0.f,2.f},
    {"cloud-moonlight","graphics.clouds.moonlight",&CloudSettings::moonlight,3.7f,0.f,10.f},
    {"cloud-reflections","graphics.clouds.reflections",&CloudSettings::reflections,1.f,0.f,1.f},
};
inline CloudSettings bounded_cloud_settings(CloudSettings value) {
    for(const auto& control:cloud_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    if(unsigned(value.mode)>2)value.mode=CloudMode::flat;
    if(unsigned(value.quality)>2)value.quality=CloudQuality::medium;
    return value;
}
inline constexpr std::array<std::string_view,3> cloud_mode_names{"off","flat","volumetric"};
inline constexpr std::array<std::string_view,3> cloud_quality_names{"low","medium","high"};
inline std::optional<CloudMode> cloud_mode(std::string_view name) {
    for(unsigned i=0;i<3;++i)if(cloud_mode_names[i]==name)return CloudMode(i);
    return std::nullopt;
}
inline std::optional<CloudQuality> cloud_quality(std::string_view name) {
    for(unsigned i=0;i<3;++i)if(cloud_quality_names[i]==name)return CloudQuality(i);
    return std::nullopt;
}

// What the renderer needs each frame to draw a sky's clouds (src/cloud_field.cpp, cloud_frame). Off
// (the default) draws nothing, so fixtures are unchanged.
struct CloudFrame {
    CloudMode mode=CloudMode::off;
    CloudQuality quality=CloudQuality::medium;
    CloudSettings tuning{};
    // The sky's values after tuning: cloud_color, cloud_pos_density1 with the viewer's scroll offset added
    // (x negated, as Second Life does), cloud_pos_density2, cloud_scale, cloud_shadow, cloud_variance, and
    // the fraction of the way from the cloud texture to the next one.
    std::array<float,3> color{},density1{},density2{};
    float scale=1,cover=0,variance=0,blend=0;
    // Metres of the volumetric layer per repeat of the cloud texture, and the render-space origin's place
    // on the grid (metres, x east and z south), which keeps the pattern fixed to the world across regions.
    float period=1;
    std::array<double,2> origin{};
    float base=0,top=0; // the layer, metres above the region's zero (render-space y)
    // The sky's cloud texture and the next one while blending (renderer texture handles), where they
    // have arrived; without them the renderer uses a generated stand-in.
    std::uint64_t texture=std::numeric_limits<std::uint64_t>::max(),next=std::numeric_limits<std::uint64_t>::max();
    bool operator==(const CloudFrame&) const = default;
};
// Where a point at render-space x, z falls in the volumetric layer's billows, in repeats of the cloud
// texture: Second Life's dome coordinates overhead (cloudsV.glsl, (-1/scale + 0.5, 0.5)) plus the point's
// place on the grid. The cover is laid centred on the eye instead, as Second Life's dome is (clouds.hlsl,
// cloud_cover_uv). Wrapped to 0-16, a whole period of everything that samples it, so a far-off region
// keeps its precision.
inline std::array<float,2> cloud_pattern_position(const CloudFrame& f,double x,double z) {
    const auto wrap=[](double v) {v=std::fmod(v,16.);return float(v<0 ? v+16 : v);};
    const double p=std::max<double>(f.period,1);
    return {wrap((f.origin[0]+x)/p-1./std::max(f.scale,.001f)+.5),wrap((f.origin[1]+z)/p+.5)};
}
}
