#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// What a reflection probe's faces hold, and how often a probe that holds avatars is drawn again
// (Renderer::draw, ReflectionProbes::begin). At a busy place with sixteen probes the faces were 5.5 M
// triangles a frame and 1.2 ms of a 13.7 ms frame (doc/performance/2026-11-10-rendering-review.md, 2026-12-06).
struct ProbeSettings {
    // How far from a probe its faces draw, in metres, and no farther than the draw distance. Past it a probe
    // reflects the sky. Its shadow map covers the same range.
    float distance=64;
    // An object narrower than this many texels of a face (probe_resolution across a right angle) is left out
    // of the face. 0 leaves none out.
    float small_objects=2;
    // Seconds from the start of one capture of a probe that holds avatars (the dynamic flag) to the start of the
    // next, of whichever such probe is due (ReflectionProbes::begin): half a second is two captures a second
    // among them all. A capture is twelve frames, so anything under about a sixth of a second at 70 frames a
    // second has a face drawn on every frame.
    float dynamic_interval=0.5f;
    bool operator==(const ProbeSettings&) const = default;
};
struct ProbeControl {
    const char* id; const char* key; float ProbeSettings::*member; float fallback,minimum,maximum; bool whole;
};
inline constexpr ProbeControl probe_controls[]{
    {"probe-distance","graphics.probes.distance",&ProbeSettings::distance,64,16,256,true},
    {"probe-small-objects","graphics.probes.small_objects",&ProbeSettings::small_objects,2,0,8,true},
    {"probe-dynamic-interval","graphics.probes.dynamic_interval",&ProbeSettings::dynamic_interval,0.5f,0.1f,2.0f,false},
};
inline ProbeSettings bounded_probe_settings(ProbeSettings value) {
    for(const auto& control:probe_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
        if(control.whole)v=std::round(v);
    }
    return value;
}
}
