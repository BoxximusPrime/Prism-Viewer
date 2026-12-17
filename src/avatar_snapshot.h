#pragma once
#include "world.h"
#include "avatar_motion.h"
#include "memory_budget.h"
#include <atomic>
#include <cmath>
#include <limits>
#include <optional>
#include <chrono>
#include <mutex>
#include <set>

namespace prism::avatar {
struct AvatarInput {
    session::Uuid id{};
    std::uint64_t revision=0,lifetime=0,state_revision=0,attachments_revision=0;
    std::shared_ptr<const world::Object> root;
    std::optional<world::Pose> pose;
    std::string unplaced; // Without a pose: where its parent chain breaks (World::unplaced).
    RootMotion motion;
    std::shared_ptr<const Appearance> appearance;
    std::shared_ptr<const Animations> animations;
    std::vector<std::shared_ptr<const world::Object>> attachments; // by local id
    std::shared_ptr<const LookAt> look;
    std::optional<world::Pose> look_target;
    std::uint64_t look_time_us=0,target_lifetime=0;
    bool look_target_avatar=false;
    // Animesh control avatar: `id` is the linkset root object. `root` is a synthetic
    // avatar-shaped owner whose single attachment is the linkset (root first, then
    // children); only rigged meshes render here. Attached Animesh follows its
    // linkset root on the wearer, whose pose comes from the wearer's actor.
    bool control=false;
    session::Uuid wearer{};
    std::uint32_t wearer_attachment=0; // local ID of the linkset root on the wearer
    // A hidden copy of the player's avatar made for a picture (avatar_previews.h): evaluated as any
    // avatar, but drawn only into its picture, with no nameplate, lights, particles or look target.
    // The frame reports where `preview_joint` stands (AvatarRenderFrame::previews) to aim the picture.
    bool preview=false;
    std::string preview_joint;
    // The avatar a preview copies: its server bakes are fetched under that avatar's ID.
    session::Uuid preview_of{};
};
// Local ID of a control avatar's synthetic owner; never a simulator local ID.
inline constexpr std::uint32_t control_owner_local=0xffffffffu;
// Attachment state of a control avatar's linkset root (selector 1, Chest); any
// non-HUD point works, rigged meshes ignore it.
inline constexpr std::uint8_t control_attachment_state=0x10;
struct AvatarFrame {
    std::uint64_t epoch=0,generation=0,revision=0,time_us=0;
    std::chrono::steady_clock::time_point observed;
    std::vector<std::shared_ptr<const AvatarInput>> avatars;
    // The moving linkset roots as the world stood when this frame was made: the scene places their prims from these
    // (WorldScene::predict_motion) as the avatars riding them are placed from RootMotion::seat. Null: none.
    std::shared_ptr<const world::LinksetMotions> linksets;
    bool failed=false;
    const AvatarInput* find(const session::Uuid&) const;
};
struct AvatarCommand {
    session::Uuid id{};
    std::uint64_t lifetime=0,revision=0,time_us=0;
    std::shared_ptr<const Appearance> appearance;
    std::shared_ptr<const Animations> animations;
};
struct AvatarChanges {
    std::shared_ptr<const AvatarFrame> frame;
    std::vector<AvatarCommand> commands;
};
// One world owner publishes; the frame coordinator consumes without walking mutable World state.
class AvatarExchange {
public:
    static constexpr std::size_t command_limit=4096;
    void set_test_command_budget(std::size_t bytes) {std::lock_guard lock(mutex_);test_command_budget_=bytes;}
    // Thread-safe invalidation is immediate, even while the world owner finishes an old batch.
    void invalidate(std::uint64_t epoch,std::uint64_t generation);
    void reset(std::uint64_t epoch,std::uint64_t generation);
    void appearance(const world::World&,const session::Uuid&,std::uint64_t time_us);
    void animations(const world::World&,const session::Uuid&,std::uint64_t time_us);
    void publish(const world::World&,std::uint64_t time_us,
                 std::chrono::steady_clock::time_point observed = std::chrono::steady_clock::now(),
                 std::shared_ptr<const world::LinksetMotions> linksets = std::make_shared<const world::LinksetMotions>());
    AvatarChanges take();
    std::shared_ptr<const AvatarFrame> latest() const;
    // The agent's own avatar; world owner thread only.
    void set_self(const session::Uuid& id) {self_=id;}
    // The time roots were last evaluated at for drawing; a new sample continues from the path drawn up to it.
    // Never set in a replay, so a replay's motion depends on its recorded times alone. Any thread.
    void set_shown(double seconds) {shown_.store(seconds,std::memory_order_relaxed);}
    double shown() const {return shown_.load(std::memory_order_relaxed);}
    // The facing this viewer sends for its own avatar (radians about Z), or none. Any thread.
    void set_self_facing(std::optional<float> yaw) {self_facing_.store(yaw ? *yaw : std::numeric_limits<float>::quiet_NaN(),std::memory_order_relaxed);}
private:
    session::Uuid self_{};
    std::atomic<double> shown_{0};
    std::atomic<float> self_facing_{std::numeric_limits<float>::quiet_NaN()};
    void append(AvatarCommand);
    std::shared_ptr<const world::Object> object(const world::Object&);
    std::map<world::ObjectId,std::shared_ptr<const world::Object>> objects_;
    std::shared_ptr<const world::Object> control_object(const world::Object& source,bool owner);
    void publish_controls(const world::World&,AvatarFrame&,std::set<world::ObjectId>& retained);
    std::map<world::ObjectId,std::pair<std::shared_ptr<const world::Object>,std::shared_ptr<const world::Object>>> control_owners_,control_roots_;
    // A worn root kept from the circuit the player's avatar left (World::adopted), as worn by the avatar now.
    std::map<world::ObjectId,std::pair<std::shared_ptr<const world::Object>,std::shared_ptr<const world::Object>>> adopted_roots_;
    std::shared_ptr<const world::Object> adopted_object(const world::Object& source,const world::Object& wearer);
    void add_adopted(const world::World&,const world::Object& wearer,AvatarInput&,std::set<world::ObjectId>& retained);
    // A worn prim whose parent the new region has sent again and which itself still waits (add_loose), as that
    // parent's child now.
    std::map<world::ObjectId,std::pair<std::shared_ptr<const world::Object>,std::shared_ptr<const world::Object>>> loose_;
    std::shared_ptr<const world::Object> loose_object(const world::Object& source,const world::Object& parent);
    void add_loose(const std::vector<const world::Object*>& loose,AvatarInput&,std::set<world::ObjectId>& retained);
    std::shared_ptr<const Appearance> control_appearance_=std::make_shared<Appearance>();
    std::shared_ptr<const AvatarFrame> previous_;
    std::uint64_t epoch_=0,generation_=0,revision_=0;
    mutable std::mutex mutex_;
    std::shared_ptr<const AvatarFrame> latest_;
    std::vector<AvatarCommand> commands_,unpublished_;
    std::size_t command_bytes_=0;
    memory::Account command_memory_{memory::Pool::world};
    std::optional<std::size_t> test_command_budget_;
    bool failed_=false;
};
}
