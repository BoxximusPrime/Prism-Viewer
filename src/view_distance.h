#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
inline constexpr float default_draw_distance=192.f;
// SL's world projection leaves room for geometry whose bounds overlap the draw range.
inline constexpr float world_far_clip=1024.f;
inline float bounded_draw_distance(float value) {
    return std::isfinite(value) ? std::clamp(value,32.f,512.f) : default_draw_distance;
}
inline bool sphere_in_draw_range(float x,float y,float z,float radius,float range) {
    const float reach=range+radius;
    return x*x+y*y+z*z<=reach*reach;
}
}
