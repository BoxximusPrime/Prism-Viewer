#pragma once
#include "world.h"
#include <limits>
#include <optional>

namespace prism::avatar {
// Upright body facing carried between samples: the previous viewer's per-frame root yaw,
// its averaged ground speed, and whether the hips are in a turn.
struct BodyFacing {
    float yaw = 0, speed = 0;
    bool turning = false;
    bool operator==(const BodyFacing&) const = default;
};
// Immutable simulator sample. Evaluation depends on absolute time, never on frame rate.
struct RootMotion {
    world::Pose sample, correction;
    world::Kinematics kinematics;
    BodyFacing body; // at body_time when `anchored`; otherwise the sample's heading at its time
    double time = 0, body_time = 0;
    // The drawn position is the prediction seen through the previous viewer's 60 ms low pass. From
    // `blend_time` (the sample's time, or the later time the path before it was last drawn at) the
    // filter is solved in time: `correction.position` is its offset at `blend_time` and decays from there.
    double blend_time = 0;
    bool valid = false, predicted = false, smoothing = false;
    // Avatar bodies stay upright and turn toward their velocity like the previous viewer.
    // Animesh roots keep their received rotation.
    bool steer = false, anchored = false, in_air = false;
    // Signaled body roles (body_walk, body_fly, body_hold). The agent's own avatar turns
    // its hips for explicit facing changes even while standing, except when flying.
    std::uint8_t roles = 0;
    bool self = false;
    // The agent's own avatar: the facing this viewer sends (AgentUpdate's body rotation), which the hips turn toward in
    // place of the received heading. The simulator does not echo every small turn, so the received heading alone can
    // leave a small turn undrawn.
    bool facing_set = false;
    float facing = 0;
    // A seated avatar is drawn where its seat is drawn (seat_sample). `seat`, when the seat's linkset root
    // moves between updates: the avatar is placed as one of that root's children (world::predict), on the
    // same clocks as the prims. Otherwise `sample` is its place on the seat as last sent, and it eases there
    // from where it was drawn as a prim moved by an update does (WorldScene::damp_motion): `correction` is the
    // pose drawn at `blend_time`.
    bool seated = false;
    std::optional<world::MotionPrediction> seat;
    // The simulator's velocity does not always say how an avatar travels. Walking on a floor that moves, it has two
    // velocities on alternate simulator frames (the walk and none, or two that add up to the walk) while the
    // position advances steadily at half the walk; each update carries whichever frame it fell on. `travel` is the
    // velocity between samples, averaged over about 0.15 s. `doubt` rises by two with each sample the one before
    // failed to predict and falls by one with each it predicted. While `observed` (doubt at its limit, three
    // failures running), `travel` stands in for the received velocity and no acceleration is used, for the
    // drawn position and for the facing; `kinematics` stays as received.
    world::Vec3 travel{};
    std::uint8_t doubt = 0;
    bool observed = false;
};
// `spin_target`: the time turning prims are drawn at (WorldScene::predict_motion's spin_seconds), for an
// avatar on a turning seat; `target` when not given. `turning`, if given: whether the hips are in a turn then
// (BodyFacing::turning), the reference viewer's sign for its TURN_LEFT/RIGHT controls; never while body_hold holds them.
world::Pose evaluate_root(const RootMotion&, double target, double spin_target = std::numeric_limits<double>::quiet_NaN(), bool* turning = nullptr);
// `shown`: the time roots were last evaluated at for drawing, when later than the sample (a sample is drawn
// some time after it arrives). The new path then starts where `previous` was drawn, not where it was at the sample.
RootMotion root_sample(const world::Object&, const world::Pose&, const RootMotion* previous = nullptr, double shown = 0);
// A seated avatar's sample. `pose`: where it sits as last sent (its seat's sent pose and its place on it);
// `time`: when that last changed, the seat's updates included; `seat`: how the seat moves between updates
// (world::predicted_motion with `rider`), if it does. `previous` and `shown` as root_sample, for the same seat.
RootMotion seat_sample(const world::Object&, const world::Pose& pose, double time, std::optional<world::MotionPrediction> seat,
                       const RootMotion* previous = nullptr, double shown = 0);
// The same sample with new body inputs from `time` on; facing up to `time` is unchanged.
RootMotion rebase_body(const RootMotion&, std::uint8_t roles, bool self, double time, std::optional<float> facing = std::nullopt);
}
