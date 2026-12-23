#pragma once
// Pose studio (Me > Pose studio, or photo mode's pose button): the player's avatar held in a pose of the person's
// making, seen only in this viewer. Starting takes the pose the avatar has at that moment; each bone can then be
// turned and moved from the window's list or with handles in the world, and hands and feet dragged by their handles
// bend their arm or leg to follow (two-bone IK). Animations carry on underneath and show again when posing ends.
// The pose goes to the avatar thread as replacement joints (avatar::PoseHold), and comes back as the avatar's joints
// and root (avatar::SelfSkeleton). Poses save to and load from the old viewer's Pose Studio files (LLSD XML).
#include "avatar_frame.h"
#include "manipulator.h"
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace prism::pose {

using build::Vec3;
using build::Quat;
using build::Placement;

// The bone list's groups, in order, and the group and label of a joint name.
inline constexpr const char* group_names[]{"Body","Left arm","Right arm","Left leg","Right leg","Left hand","Right hand","Face and eyes","Wings","Tail","Hind legs","Other"};
inline constexpr unsigned group_count=std::size(group_names);
unsigned joint_group(std::string_view name);
std::string joint_label(std::string_view name);

// Arms and legs that IK bends: shoulder, elbow, wrist; hip, knee, ankle.
inline constexpr unsigned limb_count=4;
inline constexpr const char* limb_joints[limb_count][3]{
    {"mShoulderLeft","mElbowLeft","mWristLeft"},{"mShoulderRight","mElbowRight","mWristRight"},
    {"mHipLeft","mKneeLeft","mAnkleLeft"},{"mHipRight","mKneeRight","mAnkleRight"}};

class Studio {
public:
    enum class Ended : std::uint8_t {none,stopped,skeleton,lost};
    // Asks for the avatar's joints; the next ones published are held.
    // `linked`: for the poseBOX live link (posebox_link.h), which then sets the pose until posing ends.
    void start(bool linked=false);
    bool linked() const {return linked_;}
    // A pose from the link: joints as they stand in their parents. One without a position has the avatar's own; joints
    // not named stay as they are. No undo step.
    struct Linked {unsigned joint=avatar::no_joint;Quat rotation{0,0,0,1};std::optional<Vec3> position;};
    void apply_link(const std::vector<Linked>&);
    void stop(Ended why=Ended::stopped);
    bool active() const {return bool(definition_);}
    bool starting() const {return starting_;}
    bool wants_skeleton() const {return starting_ || active();}
    Ended ended() const {return ended_;}
    // Each frame, the player's avatar as last published while posing (none when it was not evaluated).
    void update(const std::shared_ptr<const avatar::SelfSkeleton>&);
    // What the avatar thread holds the avatar in: none while not posing.
    std::shared_ptr<const avatar::PoseHold> hold() const {return hold_;}
    // Changes whenever the pose or the selection changes (the window redraws then).
    std::uint64_t revision() const {return revision_;}
    // Bumped by start and load: a drag begun before then is dropped.
    std::uint32_t session() const {return session_;}

    const avatar::SkeletonDefinition* skeleton() const {return definition_ ? &definition_->skeleton : nullptr;}
    std::size_t joints() const {return joints_.size();}
    // Bones the list shows: not collision volumes or synthetic joints.
    bool listed(unsigned joint) const;
    unsigned find(std::string_view name) const;
    Vec3 degrees(unsigned joint) const {return joint<joints_.size() ? joints_[joint].degrees : Vec3{};}
    Vec3 offset(unsigned joint) const {return joint<joints_.size() ? joints_[joint].offset : Vec3{};}
    bool edited(unsigned joint) const;
    bool set_degrees(unsigned joint,const Vec3&);
    bool set_offset(unsigned joint,const Vec3&);
    void reset_joint(unsigned joint);
    void reset_all();
    // Every bone as it is held, and putting them back (a cancelled drag).
    std::vector<avatar::LocalTransform> snapshot() const;
    void restore(const std::vector<avatar::LocalTransform>&);
    // Undo history (Ctrl+Z, Ctrl+Y). remember(key) keeps the pose as it is before an edit; edits with the same non-zero
    // key less than a second apart are one step (a slider dragged). remember(before) keeps a finished drag's start.
    void remember(std::uint64_t key=0);
    void remember(std::vector<avatar::LocalTransform> before);
    bool undo();
    bool redo();

    // The selected bone, and the arm or leg whose hand or foot handle chose it (IK), if one did.
    unsigned selected() const {return selected_;}
    std::optional<unsigned> selected_limb() const {return limb_;}
    void select(unsigned joint,std::optional<unsigned> limb={});

    // Where a joint stands in the world (scene coordinates, as build handles use them) and how it is turned.
    Placement world(unsigned joint) const;
    bool set_world_position(unsigned joint,const Vec3&);
    bool set_world_rotation(unsigned joint,const Quat&);
    // The wrist or ankle of a limb; none when the skeleton lacks one of its joints.
    std::optional<unsigned> limb_end(unsigned limb) const;
    // Bends the limb so its hand or foot reaches `target` as near as its bones allow, the hand or foot keeping
    // `end_rotation` (world). Solved from the limb as it stands, so it is called again as a drag goes on.
    bool reach(unsigned limb,const Vec3& target,const Quat& end_rotation);
    // Nearest and farthest a limb's end can be from its shoulder or hip.
    bool reach_limits(unsigned limb,float& nearest,float& farthest) const;

    // Pose files: every bone's position and rotation in its parent. Loading keeps bones the file does not name.
    bool save(const std::filesystem::path&) const;
    bool load(const std::filesystem::path&);
private:
    struct Joint {avatar::LocalTransform captured,held;Vec3 degrees{},offset{};};
    using Locals=std::vector<avatar::LocalTransform>;
    void push_undo(Locals);
    void changed();
    void set_local(unsigned joint,const avatar::LocalTransform&);
    void solve() const;
    Quat parent_rotation(unsigned joint) const;
    std::shared_ptr<const avatar::AvatarDefinition> definition_;
    std::vector<Joint> joints_;
    Placement root_;
    std::shared_ptr<const avatar::PoseHold> hold_;
    bool starting_=false,dirty_=true,linked_=false;
    Ended ended_=Ended::none;
    unsigned missing_=0;
    std::uint64_t revision_=0;
    std::uint32_t session_=0;
    unsigned selected_=avatar::no_joint;
    std::optional<unsigned> limb_;
    mutable bool solved_=false;
    std::vector<Locals> undo_,redo_;
    std::uint64_t remembered_key_=0;
    std::chrono::steady_clock::time_point remembered_at_{};
    mutable std::vector<Placement> world_;
};

// The handles in the world: a mark on each hand and foot (IK), and rotate rings and move arrows on the selected bone.
class Gizmo {
public:
    struct Frame {build::View view;bool local=true;bool shown=true;};
    // Once per frame, after the studio has the frame's skeleton. Returns the handles to draw (Renderer::set_overlay).
    std::vector<build::OverlayVertex> update(Studio&,const Frame&);
    // Pointer input in window pixels; press is true when it took the pointer.
    bool press(float x,float y);
    void move(float x,float y);
    void release();
    // Escape: the bones go back to where the drag found them.
    void cancel();
    bool dragging() const {return manipulator_.dragging() || free_;}
    bool hovering() const {return bool(hover_) || hover_limb_.has_value();}
private:
    Studio* studio_=nullptr;
    Frame frame_;
    build::Manipulator manipulator_;
    build::Settings settings(build::Tool) const;
    build::Settings settings(build::Handle) const;
    build::Handle hit(float x,float y) const;
    std::optional<build::Target> target_;
    build::Handle hover_;
    std::optional<unsigned> hover_limb_;
    // A drag: the bone, the limb (IK), the hand or foot's turn as it began, the bones as they were, the session it
    // began in; and a hand or foot mark dragged across the view's plane (free_).
    unsigned joint_=avatar::no_joint;
    std::optional<unsigned> limb_;
    Quat end_rotation_{0,0,0,1};
    std::vector<avatar::LocalTransform> before_;
    std::uint32_t session_=0;
    bool free_=false;
    Vec3 plane_point_{},plane_normal_{},grab_{};
};

}
