#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// HDR output (Renderer::set_hdr, doc/hdr.md): only where Windows has the window's display in HDR mode.
struct HdrSettings {
    bool enabled=true;
    float paper_white=200; // nits of the standard picture's white, the interface's with it
    float peak=0;          // nits the brightest light eases toward; 0 is the peak the display reports
    bool operator==(const HdrSettings&) const = default;
};
struct HdrControl {
    const char* id; const char* key; float HdrSettings::*member; float fallback,minimum,maximum; bool whole=true;
};
inline constexpr HdrControl hdr_controls[]{
    {"hdr-paper-white","graphics.hdr.paper_white",&HdrSettings::paper_white,200,80,500},
    {"hdr-peak","graphics.hdr.peak",&HdrSettings::peak,0,0,4000},
};
inline HdrSettings bounded_hdr_settings(HdrSettings value) {
    for(const auto& control:hdr_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
}
