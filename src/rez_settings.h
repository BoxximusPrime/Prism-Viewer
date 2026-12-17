#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string_view>

namespace prism {
// The rez effect (Settings > Graphics > Rez effect; shaders/scene.hlsl, rez_surface): how a face looks while its
// base texture loads, and how that texture arrives. Off draws the plain white of a texture not yet there.
// - prism: pearl with a thin film's colours; the texture comes in behind a band of split light.
// - crystallize: frost of facets; they turn to the texture in a wave, each with a flash.
// - refine: a quiet grey; the texture comes in from its average colour and sharpens.
// - gem: crystallize's facets, crossed by prism's band of split light, its colours turned by each facet.
// Every style but off also eases a texture's sharper image in from the smaller one it replaces.
enum class RezStyle : unsigned {off,prism,crystallize,refine,gem};
struct RezSettings {
    RezStyle style=RezStyle::gem;
    float duration=.9f; // seconds an arrival takes
    float strength=1;   // how bright the effect's own light is (prism's band, crystallize's flashes)
    bool operator==(const RezSettings&) const = default;
};
struct RezControl {
    const char* id; const char* key; float RezSettings::*member; float fallback,minimum,maximum;
};
// The sliders of the Rez effect page, in its order (ui/settings.rml).
inline constexpr RezControl rez_controls[]{
    {"rez-duration","graphics.rez.duration",&RezSettings::duration,.9f,.2f,3.f},
    {"rez-strength","graphics.rez.strength",&RezSettings::strength,1.f,0.f,2.f},
};
inline constexpr std::array<std::string_view,5> rez_style_names{"off","prism","crystallize","refine","gem"};
inline std::optional<RezStyle> rez_style(std::string_view name) {
    for(unsigned i=0;i<rez_style_names.size();++i)if(rez_style_names[i]==name)return RezStyle(i);
    return std::nullopt;
}
inline RezSettings bounded_rez_settings(RezSettings value) {
    for(const auto& control:rez_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    if(unsigned(value.style)>=rez_style_names.size())value.style=RezSettings{}.style;
    return value;
}
}
