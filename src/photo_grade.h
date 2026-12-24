#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include "post_settings.h"

namespace prism {
// Photo mode's look (shaders/tonemap.hlsl, graded): applied to the picture as it is tone mapped. The defaults change
// nothing; outside photo mode the renderer is given the defaults with the Post processing settings (post_grade).
struct PhotoGrade {
    float brightness=0;  // stops of exposure, through the tone curve
    float contrast=1;    // about middle grey, in the picture's own (sRGB) values
    float gamma=1;       // above 1 lifts the middle tones, below 1 darkens them
    float saturation=1;  // 0 is grey
    float sepia=0;       // 0 none, 1 all sepia
    float aberration=0;  // the lens's chromatic aberration: 0 none, 1 strong
    float vignette=0;    // the corners darkened: 0 none, 1 strong
    float temperature=0,tint=0;  // white balance (white_balance), -1 to 1: bluer to warmer, greener to pinker
    float highlights=0,shadows=0; // the bright and the dark parts, -1 (darker) to 1 (brighter)
    float grain=0;       // film grain: 0 none, 1 strong
    float frame_x=1,frame_y=1; // the share of the view, about its middle, that the picture keeps: the vignette is its shape
    // Whether the look on the tone-mapped picture changes nothing; the rest are apart from it.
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
    {"photo-aberration",&PhotoGrade::aberration,0.f,0.f,1.f},
    {"photo-vignette",&PhotoGrade::vignette,0.f,0.f,1.f},
    {"photo-temperature",&PhotoGrade::temperature,0.f,-1.f,1.f},
    {"photo-tint",&PhotoGrade::tint,0.f,-1.f,1.f},
    {"photo-highlights",&PhotoGrade::highlights,0.f,-1.f,1.f},
    {"photo-shadows",&PhotoGrade::shadows,0.f,-1.f,1.f},
    {"photo-grain",&PhotoGrade::grain,0.f,0.f,1.f},
};
inline PhotoGrade bounded_photo_grade(PhotoGrade value) {
    for(const auto& control:photo_grade_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    for(float* share:{&value.frame_x,&value.frame_y})*share=std::isfinite(*share) ? std::clamp(*share,.05f,1.f) : 1.f;
    return value;
}
// The Post processing settings over a look: outside photo mode over none, and where photo mode starts from.
inline PhotoGrade post_grade(PhotoGrade look,const PostSettings& post) {
    look.aberration=post.aberration;look.vignette=post.vignette;look.grain=post.grain;
    look.temperature=post.temperature;look.tint=post.tint;look.highlights=post.highlights;look.shadows=post.shadows;
    return look;
}
// White balance as gains on the eye's three cone responses (CAT02; tonemap.hlsl, balanced): from the white the setting
// takes the light to have, moved along daylight's colours by the temperature and across them by the tint, to D65.
inline std::array<float,3> white_balance(float temperature,float tint) {
    if(temperature==0 && tint==0)return {1,1,1};
    const auto cones=[](float x,float y) {
        const float X=x/y,Z=(1-x-y)/y;
        return std::array<float,3>{.7328f*X+.4296f-.1624f*Z,-.7036f*X+1.6975f+.0061f*Z,.0030f*X+.0136f+.9834f*Z};
    };
    constexpr float white_x=.3127f;const auto daylight=[](float x) {return 2.87f*x-3*x*x-.27509507f;};
    const float x=white_x-temperature*(temperature<0 ? .06f : .05f);
    const auto from=cones(x,daylight(x)+.05f*tint),to=cones(white_x,daylight(white_x));
    return {to[0]/from[0],to[1]/from[1],to[2]/from[2]};
}
}
