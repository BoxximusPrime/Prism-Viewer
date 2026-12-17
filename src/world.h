#pragma once

#include "world_protocol.h"
#include "material.h"
#include "avatar_protocol.h"
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace prism::world {

// Sequence comparisons use serial-number arithmetic; the simulator must not
// leave more than half the sequence space outstanding at once.
bool newer(std::uint32_t candidate, std::uint32_t previous);

struct Pose { Vec3 position{}; Rotation rotation{0,0,0,1}; bool operator==(const Pose&) const = default; };
// An object keeps its id for as long as the world has it, across region crossings (World::full). A region's local id
// finds it through World::object_id; World::slot is the arithmetic name of a (region, local id) place, which pending
// updates and deletions are kept by and which is a new object's id unless an object that moved away still has it.
using ObjectId = std::uint64_t;
inline constexpr ObjectId neighboring_id = ObjectId{1} << 63;
inline constexpr ObjectId spare_ids = ObjectId{3} << 62; // ids for new objects whose slot an object that moved still has

struct Object {
    ObjectId id = 0;
    FullObject description;
    Pose local;
    std::uint32_t description_sequence = 0, motion_sequence = 0;
    std::optional<std::uint32_t> appearance_sequence;
    std::optional<std::uint32_t> override_sequence;
    std::vector<material::FaceOverride> overrides;
    std::uint64_t lifetime = 0, parent_lifetime = 0;
    // The parent this object is linked to while parent_lifetime is set, by id (LLViewerObject's parent pointer): the
    // link holds while either of them crosses into another region. While parent_pending, the slot it waits for.
    ObjectId parent = 0, awaiting = 0;
    bool parent_pending = false;
    std::uint8_t state = 0;
    Kinematics kinematics;
    std::uint64_t motion_time_us = 0;
    // llTargetOmega: the turn accumulated outside the sent rotation up to `spin_time_us` (spin_at).
    Rotation spin{0,0,0,1};
    std::uint64_t spin_time_us = 0;
    // A linkset root that moves between updates: where it was drawn when its latest update came, less where that
    // update puts it then (a world offset, and a world turn before its rotation), at `settle_time` (seconds, the
    // clock below). Its prediction eases this out (MotionPrediction::offset). Set by the world worker (World::settle).
    Vec3 settle_offset{}; Rotation settle_turn{0,0,0,1}; double settle_time = 0;
};
// Times below are the world worker's input clock (Object::motion_time_us) in seconds, the clock the
// avatar system poses against.
//
// llTargetOmega, as LLViewerObject::applyAngularVelocity: an object is drawn turned at its angular
// velocity, about axes of its parent's frame (the region's for a root), outside its sent rotation. The
// turn carries on across updates and is dropped when the sent rotation changes (or, for a physical
// object, when the angular velocity does).
Rotation spin_at(const Object&,double seconds);
// The object's local pose as drawn: its sent pose turned by spin_at.
Pose spun(const Object&,double seconds);
Rotation multiply(const Rotation& a,const Rotation& b);
Vec3 rotate(const Rotation& q,const Vec3& v);
// How a world prim moves between updates. Its linkset root dead-reckons from its last update, as
// LLViewerObject::interpolateLinearMotion: position + v*t + a*t*(t-1/45)/2, with t in the region's time (real
// time times its dilation). The root and the prim turn as spin_at. Only roots and their direct children; worn
// prims are posed by their avatar. A new update does not jump the root to its new path: the step from where it
// was drawn eases out with a 60 ms half life (`offset`, `turn`), as walking avatars' do (avatar::RootMotion).
struct MotionPrediction {
    Pose root;                       // the root's sent pose, region offset included
    Vec3 velocity{},acceleration{};
    double since=0;                  // when the root's motion was sent
    Rotation root_spin{0,0,0,1};Vec3 root_omega{};double root_spin_since=0;
    float dilation=1;                // the region's time dilation with the root's update (Kinematics::dilation)
    Vec3 offset{};Rotation turn{0,0,0,1};double settle=0; // the root's Object::settle_offset, turn and time
    bool child=false;
    Pose local;                      // a child's sent pose in its root's frame
    Rotation own_spin{0,0,0,1};Vec3 own_omega{};double own_spin_since=0;
    // SceneChange only: the root's part is left out (zero) and taken from the frame's LinksetMotions, so a
    // root's update does not change every prim it carries (linked_part, with_root).
    bool linked=false;
    bool operator==(const MotionPrediction&) const = default;
};
// None when neither the prim nor its root moves (nor its root eases toward where it stopped). `rider`: an
// avatar seated on a linkset root, carried as one of its children and never turning on its own.
std::optional<MotionPrediction> predicted_motion(const class World&,const Object&,bool rider=false);
// The prim's pose at `spin_seconds` for turning and `linear_seconds` for travel.
Pose predict(const MotionPrediction&,double spin_seconds,double linear_seconds);
// The prim's own part of its prediction, marked `linked`; and a prim's part joined to its root's (a root's own
// prediction, as LinksetMotions holds it).
MotionPrediction linked_part(const MotionPrediction&);
MotionPrediction with_root(const MotionPrediction& prim,const MotionPrediction& root);
// Every linkset root that moves between updates, by root, each with its own prediction (child false). Published
// with each avatar frame (avatar::AvatarFrame::linksets), so a root's prims and the avatars riding it are placed
// from the same updates in the same frame.
struct LinksetMotions {
    std::unordered_map<ObjectId,MotionPrediction> roots;
    const MotionPrediction* find(ObjectId id) const {const auto found=roots.find(id);return found==roots.end() ? nullptr : &found->second;}
};
struct AvatarState {
    std::uint64_t region = 0;
    std::uint64_t lifetime = 0, revision = 0;
    std::shared_ptr<const avatar::Appearance> appearance;
    std::shared_ptr<const avatar::Animations> animations;
    std::shared_ptr<const avatar::LookAt> look;
    std::uint64_t look_time_us=0;
};
enum class Apply { changed, ignored, overflow };

// CPU-only region state. Limits fail explicitly instead of losing deletions or
// allowing old work to revive an object after a local ID is reused.
class World {
public:
    // A full region with a crowd in it passes 32,768 objects (38,500 seen on 2026-11-15), and neighbouring
    // regions share this count. Reaching the limit ends the session, so it sits well above real scenes.
    static constexpr std::size_t object_limit = 131072, pending_limit = 4096, tombstone_limit = 262144;
    explicit World(std::uint64_t generation = 0) : generation_(generation) {}
    void reset(std::uint64_t generation);
    bool set_region(std::uint64_t region);
    bool add_region(std::uint64_t region);
    std::vector<ObjectId> remove_region(std::uint64_t region,const session::Uuid& retain_avatar={});
    // The object the region's local id names now, or 0 (LLViewerObjectList's local id table).
    ObjectId object_id(std::uint64_t region,std::uint32_t local) const;
    // The place's own name, whether or not an object is there: what pending updates and deletions are kept by.
    ObjectId slot(std::uint64_t region,std::uint32_t local) const;
    Vec3 region_offset(std::uint64_t region) const;
    Apply full(std::uint64_t generation, const FullObject& update, std::uint64_t time_us = 0);
    Apply motion(std::uint64_t generation, const Motion& update, std::uint64_t time_us = 0);
    Apply material_override(std::uint64_t generation, const material::OverrideUpdate& update);
    Apply avatar_appearance(std::uint64_t generation, const avatar::Appearance& update);
    // Also accepts ObjectAnimation (update.object): stored per Animesh object UUID.
    Apply avatar_animations(std::uint64_t generation, const avatar::Animations& update);
    Apply avatar_look(std::uint64_t generation,const avatar::LookAt&,std::uint64_t time_us);
    Apply remove(std::uint64_t generation, std::uint32_t sequence, std::uint64_t region, std::uint32_t local);
    // Object::settle_offset, settle_turn and settle_time; nothing for an object that is not there.
    void settle(ObjectId id,const Vec3& offset,const Rotation& turn,double time);
    const Object* find(ObjectId id) const;
    std::optional<ObjectId> find_global(const session::Uuid& id) const;
    // The linked parent where the child's description names it: in the child's region, under its parent_id. While a
    // linkset crosses into another region, a prim not sent again yet is linked to a parent that already moved.
    const Object* described_parent(const Object& child) const {
        const auto* parent=child.parent_lifetime ? find(child.parent) : nullptr;
        return parent && parent->lifetime==child.parent_lifetime && parent->description.region==child.description.region &&
               parent->description.local_id==child.description.parent_id ? parent : nullptr;
    }
    std::vector<ObjectId> affected(ObjectId id) const;
    std::optional<Pose> pose(ObjectId id) const;
    // Why pose(id) has no answer: the first broken link in the object's parent chain, or empty when it has one.
    std::string unplaced(ObjectId id) const;
    bool avatar_ancestor(ObjectId id) const;
    const std::unordered_map<ObjectId,Object>& objects() const { return objects_; }
    const std::unordered_map<ObjectId,Motion>& pending_motions() const { return pending_; }
    const std::unordered_map<ObjectId,material::OverrideUpdate>& pending_overrides() const { return pending_overrides_; }
    const std::unordered_map<ObjectId,std::uint32_t>& tombstones() const { return tombstones_; }
    const std::map<session::Uuid,AvatarState>& avatars() const { return avatars_; }
    // Latest ObjectAnimation list per Animesh object; may precede the object itself.
    const std::map<session::Uuid,std::shared_ptr<const avatar::Animations>>& object_animations() const { return object_animations_; }
    std::uint64_t generation() const { return generation_; }
    std::size_t pending() const { return pending_.size(); }
    // The player's avatar, as the reference viewer keeps gAgentAvatarp: a KillObject never removes it, and what it
    // wears stays worn when it changes circuit until the simulator sends each piece again.
    void set_self(const session::Uuid& id) { self_=id; }
    // A teleport starts the world again. The avatar and what it wears are taken out first (carry_out) and put back
    // in the new world (carry_in), standing where the agent arrived, in a region of their own (carried_region) that
    // is drawn as the primary one. The simulator's own copies replace them as they come.
    struct Carried { std::vector<Object> objects; AvatarState state; ObjectId root=0; };
    static constexpr std::uint64_t carried_region = 1; // no simulator has this handle: regions are 256 m apart
    std::optional<Carried> carry_out(const session::Uuid& self) const;
    std::vector<ObjectId> carry_in(Carried carried,const Vec3& position);
    // Worn objects kept from the circuit the avatar left, by their roots: worn by the avatar they belonged to.
    const std::unordered_set<ObjectId>& adopted() const { return adopted_; }
    bool carrying() const { return !adopted_.empty() || region_ids_.contains(carried_region); }
    // Counts each carry_in and each change of circuit that adopted something, for the caller's deadline.
    std::uint64_t carry_serial() const { return carry_serial_; }
    // What is still carried or adopted and was not sent again: let go (the ids, for the caller to redraw).
    std::vector<ObjectId> drop_carried();
private:
    session::Uuid self_{};
    std::unordered_set<ObjectId> adopted_;
    std::uint64_t carry_serial_=0;
    struct UuidHash {
        std::size_t operator()(const session::Uuid& id) const noexcept;
    };
    bool accept_region(std::uint64_t region) const;
    ObjectId slot_of(const Object& object) const {return slot(object.description.region,object.description.local_id);}
    void bind(Object& child);
    void unlink(Object& child);
    void bind_waiting(ObjectId at);
    void invalidate_children(ObjectId parent);
    void take_pending(Object& object,ObjectId at);
    void erase_object(ObjectId id, std::uint32_t sequence,bool retire_avatar=true);
    void bind_avatar(const Object& object);
    bool avatar_capacity(const session::Uuid& id) const;
    AvatarState* avatar_target(const session::Uuid& id, std::uint64_t region,std::uint32_t sequence);
    std::optional<Pose> pose(ObjectId id, unsigned depth) const;
    std::uint64_t generation_ = 0, next_lifetime_ = 1;
    std::optional<std::uint64_t> region_;
    std::map<std::uint64_t,ObjectId> region_ids_;
    ObjectId next_region_=neighboring_id;
    ObjectId next_spare_=spare_ids;
    std::unordered_map<ObjectId,Object> objects_;
    std::unordered_map<session::Uuid,ObjectId,UuidHash> globals_;
    std::unordered_map<ObjectId,ObjectId> locals_;                     // slot -> the object there
    std::unordered_map<ObjectId,std::unordered_set<ObjectId>> children_; // parent id -> children linked to it
    std::unordered_map<ObjectId,std::unordered_set<ObjectId>> waiting_;  // slot -> children waiting for a parent there
    // Kept by slot: updates for objects not here yet, and deletions.
    std::unordered_map<ObjectId,Motion> pending_;
    std::unordered_map<ObjectId,std::uint64_t> pending_times_;
    std::unordered_map<ObjectId,material::OverrideUpdate> pending_overrides_;
    std::unordered_map<ObjectId,std::uint32_t> tombstones_;
    std::map<session::Uuid,AvatarState> avatars_;
    std::map<session::Uuid,std::shared_ptr<const avatar::Animations>> object_animations_;
    std::map<std::pair<std::uint64_t,session::Uuid>,std::uint32_t> avatar_tombstones_;
    std::size_t pending_avatars_ = 0;
};

}
