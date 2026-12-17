#pragma once
#include "avatar_animation.h"
#include "avatar_skin.h"
#include <stop_token>

namespace prism::avatar {
// Region-space plane: dot(normal, position) + distance = 0. A missing plane
// leaves ground constraints pending; it never invents a floor under an avatar.
struct GroundPlane {DirectX::XMFLOAT3 normal{0,0,1};float distance=0;};
struct ConstraintEnvironment {
    LocalTransform root;
    std::optional<GroundPlane> ground;
};
struct ConstraintAnchor {
    std::uint64_t motion=0,cycle=0;
    unsigned constraint=0;
    DirectX::XMFLOAT3 point{},normal{};
    float weight=1; // how firmly the chain holds it: let go of while out of the chain's reach
    bool used=false;
};
struct ConstraintScratch {
    std::vector<ConstraintAnchor> anchors;
    std::vector<std::array<float,2>> claimed;
    double previous_time=-1;
};
// Independent, bounded FABRIK solve; no per-vertex work or shared mutable state.
// pose must describe locals on entry; both contain the constrained result on exit.
bool apply_constraints(const SkeletonDefinition&,std::span<const MotionInstance>,double,
    const AnimationScratch&,const ConstraintEnvironment&,ConstraintScratch&,
    std::vector<LocalTransform>&,SkeletonPose&,AnimationStats&,std::stop_token={});
}
