#pragma once
#include "avatar_animation.h"
#include "avatar_skin.h"

namespace prism::avatar {
struct LookRig {
    // Neck, head, then the two ordinary and two Bento alternate eyes.
    std::array<std::uint16_t,6> joints{no_joint,no_joint,no_joint,no_joint,no_joint,no_joint};
};
LookRig prepare_look(const SkeletonDefinition&);
struct LookScratch {
    std::array<DirectX::XMFLOAT4,6> rotations{{{0,0,0,1},{0,0,0,1},{0,0,0,1},{0,0,0,1},{0,0,0,1},{0,0,0,1}}};
    double time=-1;
    bool active=false;
};
// Target is in skeleton space. Procedural motion only fills channels left by animation.
void apply_look(const SkeletonDefinition&,const LookRig&,std::span<const LocalTransform> rest,
    const AnimationScratch&,std::optional<DirectX::XMFLOAT3> target,double time,LookScratch&,
    std::vector<LocalTransform>&,SkeletonPose&);
// Photo mode's Eye contact: the eyes alone turned to the target (skeleton space), as far as eyes turn, in place of
// whatever animation or apply_look left them at.
void aim_eyes(const SkeletonDefinition&,const LookRig&,std::span<const LocalTransform> rest,DirectX::XMFLOAT3 target,
    std::vector<LocalTransform>&,SkeletonPose&);
}
