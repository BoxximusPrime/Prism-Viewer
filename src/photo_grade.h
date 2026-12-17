#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// Photo mode's look (shaders/tonemap.hlsl, graded): applied to the picture as it is tone mapped. The defaults change
// nothing; outside photo mode the renderer is given the defaults.
struct PhotoGrade {
    float brightness=0;  // stops of exposure, through the tone curve
    float contrast=1;    // about middle grey, in the picture's own (sRGB) values
    float gamma=1;       // above 1 lifts the middle tones, below 1 darkens them
    float saturation=1;  // 0 is grey
    float sepia=0;       // 0 none, 1 all sepia
    bool neutral() const {return brightness==0 && contrast==1 && gamma==1 && saturation==1 && sepia==0;}
    bool operator==(const PhotoGrade&) const = default;
};
// The look panel's sliders. A logarithmic control's slider holds log2 of the value.
struct PhotoGradeControl {const char* id; float PhotoGrade::*member; float fallback,minimum,maximum; bool logarithmic=false;};
inline constexpr PhotoGradeControl photo_grade_controls[]{
    {"photo-brightness",&PhotoGrade::brightness,0.f,-2.f,2.f},
    {"photo-contrast",&PhotoGrade::contrast,1.f,0.f,2.f},
    {"photo-gamma",&PhotoGrade::gamma,1.f,.5f,2.f,true},
    {"photo-saturation",&PhotoGrade::saturation,1.f,0.f,2.f},
    {"photo-sepia",&PhotoGrade::sepia,0.f,0.f,1.f},
};
inline PhotoGrade bounded_photo_grade(PhotoGrade value) {
    for(const auto& control:photo_grade_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
}
