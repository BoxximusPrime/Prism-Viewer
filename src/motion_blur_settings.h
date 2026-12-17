#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// Motion blur (shaders/motion_blur.hlsl). What is still in the world is blurred by the camera's movement, and what
// moves through it by its own movement on screen; either or both, each with its own strength.
struct MotionBlurSettings {
    bool enabled=true;
    bool camera=false; // the world as the camera turns and moves past it
    bool objects=true; // avatars and objects moving through the world, by how they move on screen
    // The exposure for each part of the movement, as a share of a 60 fps frame: 1 smears over 16.7 ms of it,
    // whatever the frame rate.
    float camera_strength=.7f,object_strength=1.2f;
    bool operator==(const MotionBlurSettings&) const = default;
};
struct MotionBlurControl {
    const char* id; const char* key; float MotionBlurSettings::*member; float fallback,minimum,maximum;
};
inline constexpr MotionBlurControl motion_blur_controls[]{
    {"motion-blur-camera-strength","graphics.motion_blur.camera_strength",&MotionBlurSettings::camera_strength,.7f,.1f,2.f},
    {"motion-blur-object-strength","graphics.motion_blur.object_strength",&MotionBlurSettings::object_strength,1.2f,.1f,2.f},
};
inline MotionBlurSettings bounded_motion_blur_settings(MotionBlurSettings value) {
    for(const auto& control:motion_blur_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
}
