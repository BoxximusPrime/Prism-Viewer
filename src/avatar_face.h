#pragma once
#include "avatar_animation.h"
#include "avatar_expression.h"
#include "morph_data.h"

namespace prism::avatar {
inline constexpr double expression_duration=2.8;
inline constexpr unsigned expression_first=14,blink_left=34,blink_right=35;
std::shared_ptr<const ResolvedClip> expression_clip();
struct EyePose {DirectX::XMFLOAT4 rotation{0,0,0,1};float left_blink=0,right_blink=0;};
EyePose idle_eyes(std::uint32_t seed,double target);
class FaceTimeline {
public:
    MorphWeights sample(std::span<const MotionInstance>,double target);
    void reset() {sources_.clear();windows_.clear();initialized_=false;}
private:
    struct Window {unsigned expression=0;double started=0;std::optional<double> stopped;std::uint64_t order=0;bool embedded=false;};
    std::vector<MotionInstance> sources_;
    std::vector<Window> windows_;
    bool initialized_=false;
};
}
