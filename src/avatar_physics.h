#pragma once
#include "avatar_skin.h"
#include <span>

namespace prism::avatar {
// Body physics: the breast, belly and butt movement set by an avatar's Physics wearable. Each of the
// six motions (breast up/down, in/out and left/right, belly up/down, butt up/down and left/right) is a
// mass on a spring, hung from the collision volumes it moves and pulled along as the body moves. The
// mass's lag along the motion's axis, in the axis joint's frame, sets the motion's driven parameters,
// whose volume morphs offset those collision volumes; rigged mesh bodies follow them.
//
// It differs from the reference viewer's simulation (doc/avatar-physics.md) in three ways:
// - It steps at a fixed rate whatever the frame rate, and is driven by the volumes' positions, not by
//   accelerations differenced from frame to frame, so a movement looks the same at 20 or 200 fps.
// - There is no drag that grows with the square of speed, and no hard wall: Max Effect is a cushion
//   that pushes back harder the nearer a part gets to it, so a part slows and turns before its limit.
//   Max Effect no longer also scales every movement.
// - Gain alone sets how far a part moves for a given body movement; Spring sets how fast and how long
//   it jiggles, not how far.
struct PhysicsTarget {
    unsigned parameter=0;
    float rest=0,minimum=0,maximum=0;
    std::vector<JointDelta> deltas;
};
struct PhysicsMotion {
    std::uint16_t joint=no_joint;          // its rotation turns `axis`
    DirectX::XMFLOAT3 axis{};             // in that joint's frame
    std::vector<std::uint16_t> anchors;   // collision volumes the mass hangs from (their mean, before physics)
    std::vector<PhysicsTarget> targets;
    float stiffness=0;                    // spring / mass, per second squared
    float damping=0;                      // (damping + drag share) / mass, per second
    float gravity=0;                      // downward pull on the mass, metres per second squared
    float gain=0;                         // parameter shares per metre of lag (Gain, and stiffness against the default's)
    float limit=0;                        // Max Effect as the most a part moves, in shares of its parameter's range
};
struct PhysicsRig {
    std::vector<PhysicsMotion> motions;
    std::vector<std::uint16_t> volumes;   // every collision volume any motion moves, once
};
// From the avatar's shape (its transmitted Physics wearable values). Motions whose Max Effect is zero,
// or whose parameters don't apply to this shape's sex, are left out; an avatar without a Physics
// wearable has none and costs nothing.
PhysicsRig prepare_physics(const AvatarDefinition&,const AvatarShape&);
// Per-frame controls (AvatarPhysicsSettings, after the player/others choice).
struct PhysicsControl {
    bool enabled=false;
    float strength=1,reach=1;
};
inline constexpr double physics_step=1.0/240;
struct PhysicsMotionState {
    DirectX::XMFLOAT3 lag{},velocity{};   // the mass, relative to its anchor, in region axes
    DirectX::XMFLOAT3 anchor{},anchor_velocity{};
};
struct PhysicsState {
    std::vector<PhysicsMotionState> motions;
    // The state stands at base + steps x physics_step, counted whole so the step clock never drifts;
    // `frame` is the last frame's time.
    double base=0,frame=0;
    std::int64_t steps=0;
    double time() const {return base+double(steps)*physics_step;}
    bool ready=false,moving=false;        // `moving`: anchor_velocity holds the last frame's
    void reset() {ready=false;moving=false;motions.clear();}
};
// Steps `state` to `target` seconds and offsets the rig's collision volumes in `pose` (an evaluated
// skeleton in the avatar's frame; `root` places it in the region). `locals` are the pose's local
// transforms, for the volumes' parents' scale. A gap longer than a quarter second, time running
// backwards, or a changed rig starts the masses at rest.
void apply_physics(const SkeletonDefinition&,const PhysicsRig&,const PhysicsControl&,const LocalTransform& root,double target,
                   std::span<const LocalTransform> locals,SkeletonPose& pose,PhysicsState& state);
}
