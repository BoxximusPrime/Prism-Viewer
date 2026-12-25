#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// Settings > Graphics > Post processing: the simple effects on the finished picture (shaders/tonemap.hlsl), always on at
// these amounts. Photo mode starts from them and changes only its own copy (photo_grade.h). 0 is off, in all of them.
struct PostSettings {
    float temperature=0,tint=0;  // white balance, -1 to 1: bluer to warmer, greener to pinker
    float highlights=0,shadows=0; // the bright and the dark parts of the picture, -1 (darker) to 1 (brighter)
    float vignette=.6f; // the corners darkened
    float aberration=0; // chromatic aberration
    float grain=.25f;   // film grain
    bool operator==(const PostSettings&) const = default;
};
struct PostControl {
    const char* id; const char* key; float PostSettings::*member; float fallback,minimum,maximum;
};
inline constexpr PostControl post_controls[]{
    {"post-temperature","graphics.post.temperature",&PostSettings::temperature,0.f,-1.f,1.f},
    {"post-tint","graphics.post.tint",&PostSettings::tint,0.f,-1.f,1.f},
    {"post-highlights","graphics.post.highlights",&PostSettings::highlights,0.f,-1.f,1.f},
    {"post-shadows","graphics.post.shadows",&PostSettings::shadows,0.f,-1.f,1.f},
    {"post-vignette","graphics.post.vignette",&PostSettings::vignette,.6f,0.f,1.f},
    {"post-aberration","graphics.post.aberration",&PostSettings::aberration,0.f,0.f,1.f},
    {"post-grain","graphics.post.grain",&PostSettings::grain,.25f,0.f,1.f},
};
inline PostSettings bounded_post_settings(PostSettings value) {
    for(const auto& control:post_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
}
