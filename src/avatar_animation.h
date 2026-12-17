#pragma once
#include "animation_decode.h"
#include "avatar_definition.h"
#include "avatar_protocol.h"
#include <memory>

namespace prism::avatar {
inline constexpr unsigned motion_instance_limit=1024;
inline constexpr unsigned builtin_motion_limit=1;
struct ClipTrack {
    unsigned track=0;
    std::uint16_t joint=no_joint;
    int priority=0;
};
struct ClipConstraint {
    unsigned index=0;
    std::uint16_t source=no_joint,target=no_joint;
    // End bone first, fixed root last; at most four links.
    std::array<std::uint16_t,5> joints{};
    std::array<int,5> priorities{};
};
struct ResolvedClip {
    std::shared_ptr<const animation::Clip> clip;
    std::vector<ClipTrack> tracks;
    std::vector<ClipConstraint> constraints;
    std::array<unsigned,8> priority_offsets{};
    unsigned unknown_joints=0;
    unsigned unknown_constraints=0;
    int priority=0;
};
ResolvedClip resolve_clip(const SkeletonDefinition&,std::shared_ptr<const animation::Clip>);
// Built-in low-priority channel beneath authored pelvis animation.
ResolvedClip pelvis_fix_clip(const SkeletonDefinition&);
struct MotionInstance {
    session::Uuid id{};
    std::uint32_t sequence=0;
    std::uint64_t order=0;
    double started=0;
    std::optional<double> stopped;
    std::shared_ptr<const ResolvedClip> content;
    bool ground_sit=false;
    std::uint8_t expression=0;
    bool completion_reported=false;
    // A phase held still (the animation viewer's scrub): full weight, off the clock. Set on a frame's copy only.
    std::optional<float> held;
};
struct MotionTime {float phase=0,weight=0;bool finished=false;};
MotionTime motion_time(const animation::Clip&,double started,std::optional<double> stopped,double target);
double motion_end_time(const animation::Clip&,double started,std::optional<double> stopped);

// Owned by one evaluator. Commands are applied in order, including commands between rendered frames.
class MotionTimeline {
public:
    void reset();
    bool apply(const Animations&,std::uint64_t revision,double time);
    void install(const session::Uuid&,std::shared_ptr<const ResolvedClip>);
    void prune(double time);
    // Moves the start of every unstopped instance of `id`, so it plays on from another place.
    void retime(const session::Uuid& id,double started);
    std::vector<Animation> take_finished(double time);
    const std::vector<MotionInstance>& instances() const {return instances_;}
    std::uint64_t revision() const {return revision_;}
private:
    std::vector<Animation> signaled_;
    std::vector<MotionInstance> instances_;
    std::uint64_t revision_=0,order_=0;
    double command_time_=0;
};
struct AnimationStats {
    unsigned active=0,pending=0,tracks_sampled=0,channels_masked=0,unknown_joints=0,constraints_pending=0;
    unsigned hand_pose=1; // No authored request defaults to relaxed; authored zero means spread.
    unsigned constraints_applied=0,constraints_masked=0;
    bool sitting_ground=false;
};
struct AnimationScratch {
    std::vector<unsigned> order;
    std::vector<MotionTime> times;
    std::vector<std::array<float,2>> channel_weights;
    std::vector<std::array<std::array<float,2>,7>> priority_weights;
    // Per joint, the last position (bit 0) and rotation (bit 1) any motion gave it, and the shape value it
    // replaced. Carried from one evaluation of an avatar to the next with its PoseScratch.
    std::vector<LocalTransform> held,held_shape;
    std::vector<std::uint8_t> held_channels;
};
// Reuses scratch/output storage; absolute local channels preserve SL's per-joint priorities.
// A channel no active layer animates keeps the value the last layer gave it, as the reference viewer's
// LLJointStateBlender leaves a joint "unchanged from last frame" (Bento face bones, and every bone of an
// Animesh, which has no default motions). Shape provides channels never animated, and replaces a held
// value when the shape itself changes there. Constraints/procedural motion follow this stage.
AnimationStats blend_animations(std::span<const LocalTransform> shape,std::span<const MotionInstance>,double target,
                               AnimationScratch&,std::vector<LocalTransform>& output);
}
