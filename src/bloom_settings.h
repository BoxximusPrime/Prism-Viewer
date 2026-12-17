#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// Bloom has two sources sharing one blur: the glow set on faces, which is always drawn, and
// anything in the scene brighter than a threshold, which can be turned off.
struct BloomSettings {
    float glow=1.0f;      // bloom per unit of face glow
    float spread=0.7f;    // how far both sources spread, 0 (tight) to 1 (wide)
    bool automatic=true;  // bright areas bloom as well
    float threshold=0.3f; // exposed brightness where that starts; 1 is about display white
    float strength=0.55f;  // how much of the light above the threshold blooms
    bool operator==(const BloomSettings&) const = default;
};
struct BloomControl {
    const char* id; const char* key; float BloomSettings::*member; float fallback,minimum,maximum;
};
inline constexpr BloomControl bloom_controls[]{
    {"bloom-glow","graphics.bloom.glow",&BloomSettings::glow,1.0f,0.25f,3.0f},
    {"bloom-spread","graphics.bloom.spread",&BloomSettings::spread,0.7f,0.0f,1.0f},
    {"bloom-threshold","graphics.bloom.threshold",&BloomSettings::threshold,0.3f,0.25f,4.0f},
    {"bloom-strength","graphics.bloom.strength",&BloomSettings::strength,0.55f,0.0f,2.0f},
};
inline BloomSettings bounded_bloom_settings(BloomSettings value) {
    for(const auto& control:bloom_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
}
