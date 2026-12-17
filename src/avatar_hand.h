#pragma once
#include "avatar_animation.h"
#include "morph_data.h"

namespace prism::avatar {
inline constexpr double hand_transition_seconds=.2;
inline constexpr std::array<std::string_view,14> hand_morph_names{
    "","Hands_Relaxed","Hands_Point","Hands_Fist","Hands_Relaxed_L","Hands_Point_L","Hands_Fist_L",
    "Hands_Relaxed_R","Hands_Point_R","Hands_Fist_R","Hands_Salute_R","Hands_Typing","Hands_Peace_R","Hands_Spread_R"};
// Cached ordered requests, sampled at absolute time. No per-frame vertex work.
class HandPoseTimeline {
public:
    MorphWeights sample(std::span<const MotionInstance>,double target);
    void reset() {sources_.clear();keys_.clear();initialized_=false;}
private:
    struct Key {double time=0;MorphWeights weights{};unsigned pose=1;};
    std::vector<MotionInstance> sources_;
    std::vector<Key> keys_;
    bool initialized_=false;
};
}
