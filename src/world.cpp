#include "world.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace prism::world {
Rotation multiply(const Rotation& a, const Rotation& b) {
    return {a[3]*b[0] + a[0]*b[3] + a[1]*b[2] - a[2]*b[1],
            a[3]*b[1] - a[0]*b[2] + a[1]*b[3] + a[2]*b[0],
            a[3]*b[2] + a[0]*b[1] - a[1]*b[0] + a[2]*b[3],
            a[3]*b[3] - a[0]*b[0] - a[1]*b[1] - a[2]*b[2]};
}
Vec3 rotate(const Rotation& q, const Vec3& v) {
    const Rotation point{v[0],v[1],v[2],0}, inverse{-q[0],-q[1],-q[2],q[3]};
    const auto result = multiply(multiply(q,point),inverse);
    return {result[0],result[1],result[2]};
}
namespace {
// The reference viewer turns an object only above this squared angular speed.
constexpr float spin_threshold=.00001f;
// A moving root's step to a new update eases out at the previous viewer's damping rate (OBJECT_DAMPING_TIME_CONSTANT).
const double settle_rate=std::numbers::ln2/.06;
// `base` turned on by `omega` (radians per second about its axis, in the region's time) for the time since `since`.
Rotation turned(const Rotation& base,const Vec3& omega,double since,double seconds,double dilation=1) {
    const double speed2=double(omega[0])*omega[0]+double(omega[1])*omega[1]+double(omega[2])*omega[2];
    if (speed2<=spin_threshold || !(seconds>since)) return base;
    const double speed=std::sqrt(speed2);
    const double half=std::fmod(speed*(seconds-since)*dilation,2*std::numbers::pi)*.5;
    const double s=std::sin(half)/speed;
    const Rotation step{float(omega[0]*s),float(omega[1]*s),float(omega[2]*s),float(std::cos(half))};
    auto result=multiply(step,base);
    const float n=std::sqrt(result[0]*result[0]+result[1]*result[1]+result[2]*result[2]+result[3]*result[3]);
    if (n>0) for (auto& x:result) x/=n;
    return result;
}
// Before an update replaces the sent rotation and angular velocity: keep or drop the accumulated turn.
void respin(Object& object,const Rotation& rotation,const Kinematics& incoming,std::uint64_t time_us) {
    const auto before=object.kinematics.angular_velocity.value_or(Vec3{});
    const auto after=incoming.angular_velocity.value_or(before);
    const bool physical=(object.description.update_flags & object_use_physics_flag)!=0;
    if (rotation!=object.local.rotation || (physical && after!=before)) {object.spin={0,0,0,1};object.spin_time_us=time_us;}
    else if (after!=before) {object.spin=spin_at(object,double(time_us)*1e-6);object.spin_time_us=time_us;}
}
void merge(Kinematics& target, const Kinematics& source) {
    if (source.velocity) target.velocity=source.velocity;
    if (source.acceleration) target.acceleration=source.acceleration;
    if (source.angular_velocity) target.angular_velocity=source.angular_velocity;
    if (source.collision_plane) target.collision_plane=source.collision_plane;
    if (source.dilation) target.dilation=source.dilation;
}
bool has_appearance(const Motion& motion) { return motion.appearance.has_value(); }
// `turn` taken `amount` of the way from no turn.
Rotation partial(Rotation turn,double amount) {
    if (turn[3]<0) for (auto& x:turn) x=-x;
    Rotation result{float(turn[0]*amount),float(turn[1]*amount),float(turn[2]*amount),float(1+(turn[3]-1)*amount)};
    const float n=std::sqrt(result[0]*result[0]+result[1]*result[1]+result[2]*result[2]+result[3]*result[3]);
    if (n>0) for (auto& x:result) x/=n; else result={0,0,0,1};
    return result;
}
}

bool newer(std::uint32_t a, std::uint32_t b) { return std::bit_cast<std::int32_t>(a-b) > 0; }

Rotation spin_at(const Object& object,double seconds) {
    return turned(object.spin,object.kinematics.angular_velocity.value_or(Vec3{}),double(object.spin_time_us)*1e-6,seconds,
                  object.kinematics.dilation.value_or(1.f));
}
Pose spun(const Object& object,double seconds) {
    return {object.local.position,multiply(spin_at(object,seconds),object.local.rotation)};
}
std::optional<MotionPrediction> predicted_motion(const World& world,const Object& object,bool rider) {
    const Object* root=&object;
    MotionPrediction result;
    if (object.description.parent_id) {
        root=world.find(object.parent);
        if (!root || root->lifetime!=object.parent_lifetime || root->description.parent_id || root->description.pcode==0x2f) return std::nullopt;
        result.child=true;result.local=object.local;
        if (!rider) {
            result.own_spin=object.spin;result.own_omega=object.kinematics.angular_velocity.value_or(Vec3{});
            result.own_spin_since=double(object.spin_time_us)*1e-6;
        }
    } else if (rider) return std::nullopt;
    const auto pose=world.pose(root->id); if (!pose) return std::nullopt;
    result.root=*pose;
    result.velocity=root->kinematics.velocity.value_or(Vec3{});result.acceleration=root->kinematics.acceleration.value_or(Vec3{});
    result.since=double(root->motion_time_us)*1e-6;
    result.root_spin=root->spin;result.root_omega=root->kinematics.angular_velocity.value_or(Vec3{});
    result.root_spin_since=double(root->spin_time_us)*1e-6;
    result.dilation=root->kinematics.dilation.value_or(1.f);
    result.offset=root->settle_offset;result.turn=root->settle_turn;result.settle=root->settle_time;
    const auto spins=[](const Rotation& spin,const Vec3& omega) {
        return spin!=Rotation{0,0,0,1} || omega[0]*omega[0]+omega[1]*omega[1]+omega[2]*omega[2]>spin_threshold;
    };
    if (result.velocity==Vec3{} && result.acceleration==Vec3{} && !spins(result.root_spin,result.root_omega) &&
        result.offset==Vec3{} && result.turn==Rotation{0,0,0,1} && !(result.child && spins(result.own_spin,result.own_omega))) return std::nullopt;
    return result;
}
Pose predict(const MotionPrediction& motion,double spin_seconds,double linear_seconds) {
    const double t=std::max(0.,linear_seconds-motion.since)*motion.dilation;
    Pose result=motion.root;
    for (int i=0;i<3;++i) result.position[i]+=float(motion.velocity[i]*t+.5*motion.acceleration[i]*t*(t-1./45.));
    result.rotation=multiply(turned(motion.root_spin,motion.root_omega,motion.root_spin_since,spin_seconds,motion.dilation),motion.root.rotation);
    if (motion.offset!=Vec3{} || motion.turn!=Rotation{0,0,0,1}) {
        const double left=std::exp(-settle_rate*std::max(0.,linear_seconds-motion.settle));
        for (int i=0;i<3;++i) result.position[i]+=float(motion.offset[i]*left);
        result.rotation=multiply(partial(motion.turn,left),result.rotation);
    }
    if (!motion.child) return result;
    const auto local=multiply(turned(motion.own_spin,motion.own_omega,motion.own_spin_since,spin_seconds,motion.dilation),motion.local.rotation);
    const auto offset=rotate(result.rotation,motion.local.position);
    for (int i=0;i<3;++i) result.position[i]+=offset[i];
    result.rotation=multiply(result.rotation,local);
    return result;
}
MotionPrediction linked_part(const MotionPrediction& motion) {
    MotionPrediction result;result.linked=true;result.child=motion.child;result.local=motion.local;
    result.own_spin=motion.own_spin;result.own_omega=motion.own_omega;result.own_spin_since=motion.own_spin_since;
    return result;
}
MotionPrediction with_root(const MotionPrediction& prim,const MotionPrediction& root) {
    auto result=root;result.linked=false;result.child=prim.child;result.local=prim.local;
    result.own_spin=prim.own_spin;result.own_omega=prim.own_omega;result.own_spin_since=prim.own_spin_since;
    return result;
}
void World::settle(ObjectId id,const Vec3& offset,const Rotation& turn,double time) {
    const auto found=objects_.find(id);if (found==objects_.end()) return;
    found->second.settle_offset=offset;found->second.settle_turn=turn;found->second.settle_time=time;
}

std::size_t World::UuidHash::operator()(const session::Uuid& id) const noexcept {
    std::size_t value = 14695981039346656037ull;
    for (auto byte : id) { value ^= byte; value *= 1099511628211ull; }
    return value;
}
bool World::set_region(std::uint64_t region) {
    if (region_ && *region_ != region) return false;
    region_ = region;
    region_ids_.try_emplace(region,0);
    return true;
}
bool World::add_region(std::uint64_t region) {
    if (!region_) return false;
    if (region_ids_.contains(region)) return true;
    if (region_ids_.size()>=32) return false;
    region_ids_.emplace(region,next_region_);
    next_region_+=ObjectId{1} << 32;
    return true;
}
bool World::accept_region(std::uint64_t region) const { return region_ids_.contains(region); }
ObjectId World::slot(std::uint64_t region,std::uint32_t local) const {
    const auto found=region_ids_.find(region);
    return local && found!=region_ids_.end() ? found->second|local : 0;
}
ObjectId World::object_id(std::uint64_t region,std::uint32_t local) const {
    const auto found=locals_.find(slot(region,local));
    return found==locals_.end() ? 0 : found->second;
}
Vec3 World::region_offset(std::uint64_t region) const {
    if (region==carried_region) return {};
    return region_ ? session::region_offset(region,*region_) : Vec3{};
}
std::optional<World::Carried> World::carry_out(const session::Uuid& self) const {
    const auto root=find_global(self);
    if (!root || objects_.at(*root).description.pcode!=0x2f) return std::nullopt;
    const auto state=avatars_.find(self);
    if (state==avatars_.end() || state->second.lifetime!=objects_.at(*root).lifetime) return std::nullopt;
    Carried carried; carried.root=*root; carried.state=state->second;
    for (const auto id:affected(*root)) {
        const auto& object=objects_.at(id);
        // What it wears, not an avatar sitting on it.
        if (id==*root || (object.description.pcode!=0x2f && avatar_ancestor(id))) carried.objects.push_back(object);
    }
    return carried;
}
std::vector<ObjectId> World::carry_in(Carried carried,const Vec3& position) {
    std::vector<ObjectId> placed;
    if (!region_ || carried.objects.empty() || !add_region(carried_region)) return placed;
    // Fresh lifetimes and ids, the links between them kept.
    std::unordered_map<std::uint64_t,std::uint64_t> lifetimes;
    std::unordered_map<ObjectId,ObjectId> ids;
    for (const auto& object:carried.objects) {
        lifetimes[object.lifetime]=next_lifetime_++;
        if (globals_.contains(object.description.global_id)) continue;
        const auto at=slot(carried_region,object.description.local_id);
        ids[object.id]=objects_.contains(at) ? next_spare_++ : at;
    }
    for (auto object:carried.objects) {
        const auto id=ids.find(object.id);if (id==ids.end()) continue;
        const bool root=object.id==carried.root;
        const auto parent=ids.find(object.parent);const auto parent_lifetime=lifetimes.find(object.parent_lifetime);
        object.description.region=carried_region;
        object.id=id->second;
        object.lifetime=lifetimes.at(object.lifetime);
        object.parent=0;object.awaiting=0;object.parent_lifetime=0;object.parent_pending=false;
        if (root) {
            // Standing where the agent arrived; a seat stays behind.
            object.description.parent_id=0;object.local.position=position;
            object.kinematics={};object.description.kinematics={};
        } else if (parent!=ids.end() && parent_lifetime!=lifetimes.end()) {
            object.parent=parent->second;object.parent_lifetime=parent_lifetime->second;
            children_[object.parent].insert(object.id);
        }
        globals_[object.description.global_id]=object.id;
        locals_[slot(carried_region,object.description.local_id)]=object.id;
        placed.push_back(object.id);
        const auto key=object.id;objects_.insert_or_assign(key,std::move(object));
    }
    if (const auto root=find_global(self_);root && objects_.at(*root).description.region==carried_region) {
        auto& state=avatars_[self_];
        state=std::move(carried.state);state.region=carried_region;state.lifetime=objects_.at(*root).lifetime;++state.revision;
    }
    ++carry_serial_;
    return placed;
}
std::vector<ObjectId> World::drop_carried() {
    std::vector<ObjectId> dropped;
    for (const auto root:std::vector<ObjectId>(adopted_.begin(),adopted_.end()))
        for (const auto id:affected(root)) if (objects_.contains(id)) {dropped.push_back(id);erase_object(id,0,false);}
    adopted_.clear();
    for (const auto id:remove_region(carried_region)) dropped.push_back(id);
    return dropped;
}
std::vector<ObjectId> World::remove_region(std::uint64_t region,const session::Uuid& retain_avatar) {
    const auto found=region_ids_.find(region);
    if (found==region_ids_.end()) return {};
    const auto belongs=[base=found->second](ObjectId at) {return (at&~ObjectId{UINT32_MAX})==base;};
    std::vector<ObjectId> removed;
    // By the region each object is in now: one that crossed in keeps the id it had where it came from.
    for (const auto& [id,value]:objects_) if (value.description.region==region && value.description.global_id!=retain_avatar) removed.push_back(id);
    for (const auto id:removed) {
        avatars_.erase(objects_.at(id).description.global_id);
        object_animations_.erase(objects_.at(id).description.global_id);
        erase_object(id,0,false);
    }
    std::erase_if(object_animations_,[&](const auto& item){return item.second->region==region;});
    std::erase_if(pending_,[&](const auto& item){return belongs(item.first);});
    std::erase_if(pending_times_,[&](const auto& item){return belongs(item.first);});
    std::erase_if(pending_overrides_,[&](const auto& item){return belongs(item.first);});
    std::erase_if(tombstones_,[&](const auto& item){return belongs(item.first);});
    for (auto it=waiting_.begin();it!=waiting_.end();) {
        if (!belongs(it->first)) {++it;continue;}
        for (const auto child:it->second) if (const auto c=objects_.find(child);c!=objects_.end()) {c->second.parent_pending=false;c->second.awaiting=0;}
        it=waiting_.erase(it);
    }
    std::erase_if(avatar_tombstones_,[&](const auto& item){return item.first.first==region;});
    std::erase_if(avatars_,[&](const auto& item) {
        if (item.second.lifetime || item.second.region!=region) return false;
        --pending_avatars_; return true;
    });
    region_ids_.erase(found);
    return removed;
}
void World::reset(std::uint64_t generation) {
    self_={}; adopted_.clear();
    generation_ = generation; next_lifetime_ = 1; region_.reset(); region_ids_.clear(); next_region_=neighboring_id; objects_.clear(); globals_.clear();
    next_spare_=spare_ids; locals_.clear(); waiting_.clear();
    children_.clear(); pending_.clear(); pending_times_.clear(); pending_overrides_.clear(); tombstones_.clear();
    avatars_.clear(); avatar_tombstones_.clear(); pending_avatars_=0; object_animations_.clear();
}
const Object* World::find(ObjectId id) const {
    const auto found = objects_.find(id); return found == objects_.end() ? nullptr : &found->second;
}
std::optional<ObjectId> World::find_global(const session::Uuid& id) const {
    const auto found = globals_.find(id);
    return found == globals_.end() ? std::nullopt : std::optional(found->second);
}
std::vector<ObjectId> World::affected(ObjectId id) const {
    std::vector<ObjectId> result{id}; std::unordered_set<ObjectId> visited{id};
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto found = children_.find(result[i]); if (found == children_.end()) continue;
        for (const auto child : found->second) if (visited.insert(child).second) result.push_back(child);
    }
    return result;
}
// The parent's links end with it: its children stay where they are, unposed until described again.
void World::invalidate_children(ObjectId parent) {
    const auto children = children_.find(parent); if (children == children_.end()) return;
    for (const auto id : children->second) {
        auto& child = objects_.at(id);
        child.parent = 0; child.parent_lifetime = 0; child.parent_pending = false;
    }
    children_.erase(children);
}
void World::unlink(Object& child) {
    const auto drop=[&](auto& index,ObjectId key) {
        const auto found=index.find(key); if (found==index.end()) return;
        found->second.erase(child.id); if (found->second.empty()) index.erase(found);
    };
    if (child.parent) drop(children_,child.parent);
    if (child.awaiting) drop(waiting_,child.awaiting);
    child.parent = 0; child.awaiting = 0; child.parent_lifetime = 0; child.parent_pending = false;
}
void World::erase_object(ObjectId id, std::uint32_t sequence,bool retire_avatar) {
    const auto it = objects_.find(id); if (it == objects_.end()) return;
    if (retire_avatar && it->second.description.pcode==0x2f) {
        avatar_tombstones_[{it->second.description.region,it->second.description.global_id}]=sequence;
        avatars_.erase(it->second.description.global_id);
    }
    invalidate_children(id);
    unlink(it->second);
    if (const auto here=locals_.find(slot_of(it->second));here!=locals_.end() && here->second==id) locals_.erase(here);
    // A deleted Animesh object stops animating; an object handed to another circuit keeps its list.
    if (retire_avatar) object_animations_.erase(it->second.description.global_id);
    adopted_.erase(id);
    globals_.erase(it->second.description.global_id); objects_.erase(it);
}
// Links the object to the parent its description names, or has it wait for that parent's slot.
void World::bind(Object& child) {
    unlink(child);
    if (!child.description.parent_id) return;
    const auto at = slot(child.description.region,child.description.parent_id);
    if (!at) return;
    // A description from before a parent deletion cannot bind to its replacement.
    const auto tombstone = tombstones_.find(at);
    if (tombstone != tombstones_.end() && !newer(child.description_sequence,tombstone->second)) return;
    const auto parent = locals_.find(at);
    if (parent == locals_.end()) { child.parent_pending = true; child.awaiting = at; waiting_[at].insert(child.id); return; }
    child.parent = parent->second; child.parent_lifetime = objects_.at(parent->second).lifetime;
    children_[child.parent].insert(child.id);
}
void World::bind_waiting(ObjectId at) {
    const auto waiting = waiting_.find(at); if (waiting == waiting_.end()) return;
    const std::vector<ObjectId> children(waiting->second.begin(),waiting->second.end());
    for (const auto id : children) bind(objects_.at(id));
}
// Updates that came for the slot before the object did.
void World::take_pending(Object& object,ObjectId at) {
    if (const auto motion = pending_.find(at); motion != pending_.end()) {
        if (newer(motion->second.sequence,object.motion_sequence)) {
            object.local = {motion->second.position,motion->second.rotation}; object.motion_sequence = motion->second.sequence; object.motion_time_us=object.spin_time_us=pending_times_.at(at);
            object.state=motion->second.state; merge(object.kinematics,motion->second.kinematics);
        }
        const auto appearance_sequence=motion->second.appearance_sequence.value_or(motion->second.sequence);
        if (has_appearance(motion->second) && (!object.appearance_sequence || newer(appearance_sequence,*object.appearance_sequence))) {
            object.description.appearance=motion->second.appearance;
            object.description.appearance_invalid=motion->second.appearance_invalid;
            object.appearance_sequence=appearance_sequence;
        }
        pending_.erase(motion); pending_times_.erase(at);
    }
    if (const auto pending=pending_overrides_.find(at);pending!=pending_overrides_.end()) {
        object.overrides=pending->second.faces; object.override_sequence=pending->second.sequence;
        pending_overrides_.erase(pending);
    }
}
Apply World::full(std::uint64_t generation, const FullObject& update, std::uint64_t time_us) {
    if (generation != generation_ || !valid_full(update) || !accept_region(update.region)) return Apply::ignored;
    const auto at=slot(update.region,update.local_id);
    const auto dead = tombstones_.find(at);
    if (dead != tombstones_.end() && !newer(update.sequence,dead->second)) return Apply::ignored;
    if (update.pcode==0x2f) {
        const auto retired=avatar_tombstones_.find({update.region,update.global_id});
        if (retired!=avatar_tombstones_.end() && !newer(update.sequence,retired->second)) return Apply::ignored;
    }
    const auto here=object_id(update.region,update.local_id);
    auto existing = here ? objects_.find(here) : objects_.end();
    if (existing!=objects_.end() && existing->second.description.global_id==update.global_id &&
        existing->second.description.pcode!=update.pcode) return Apply::ignored;
    const auto same_circuit=[&](ObjectId other) {return objects_.at(other).description.region==update.region;};
    // An object the world has in another region crossed into this one: it moves here, keeping its id, lifetime, links
    // and motion, as LLViewerObjectList::processObjectUpdate points a known UUID at its new region and local id. The
    // old region's later updates and deletion for its old local id then find nothing. Avatars are still made again
    // with their lifetime (and the player's keeps what it wore, adopted): avatar evaluation finds attachments by local id.
    ObjectId arriving=0;
    std::uint64_t transferred_avatar=0;
    std::array<ObjectId,2> retire{}; std::size_t retire_count = 0, new_tombstones = 0;
    if (existing != objects_.end() && existing->second.description.global_id != update.global_id)
        retire[retire_count++] = here;
    const auto global = globals_.find(update.global_id);
    if (global != globals_.end() && global->second != here) {
        if (!same_circuit(global->second) && update.pcode!=0x2f && objects_.at(global->second).description.pcode==update.pcode) arriving=global->second;
        else retire[retire_count++] = global->second;
    }
    for (std::size_t i = 0; i < retire_count; ++i) {
        const auto& old = objects_.at(retire[i]);
        if (!tombstones_.contains(slot_of(old))) ++new_tombstones;
        if (!same_circuit(retire[i])) continue;
        if (!newer(update.sequence,old.description_sequence) || !newer(update.sequence,old.motion_sequence) ||
            (old.appearance_sequence && !newer(update.sequence,*old.appearance_sequence)) ||
            (old.override_sequence && !newer(update.sequence,*old.override_sequence))) return Apply::ignored;
        if (const auto avatar=avatars_.find(old.description.global_id); avatar!=avatars_.end()) {
            if ((avatar->second.appearance && !newer(update.sequence,avatar->second.appearance->sequence)) ||
                (avatar->second.animations && !newer(update.sequence,avatar->second.animations->sequence))) return Apply::ignored;
        }
    }
    if (new_tombstones > tombstone_limit-tombstones_.size()) return Apply::overflow;
    for (std::size_t i=0;i<retire_count;++i) {
        const auto& old=objects_.at(retire[i]).description;
        if (old.pcode==0x2f && same_circuit(retire[i]) && !avatar_tombstones_.contains({old.region,old.global_id}) && avatar_tombstones_.size()>=tombstone_limit-retire_count)
            return Apply::overflow;
    }
    if (existing == objects_.end() && retire_count == 0 && !arriving && objects_.size() == object_limit) return Apply::overflow;
    for (std::size_t i = 0; i < retire_count; ++i) {
        const auto old_at=slot_of(objects_.at(retire[i]));
        if (same_circuit(retire[i])) {
            erase_object(retire[i],update.sequence-1);
            tombstones_[old_at]=update.sequence-1;
        } else {
            const auto& old=objects_.at(retire[i]);
            if (old.description.pcode==0x2f && update.pcode==0x2f) {
                transferred_avatar=old.lifetime;
                // The player's avatar from the circuit it left: what it wore there stays worn (adopted) until sent again.
                if (self_!=session::Uuid{} && old.description.global_id==self_)
                    if (const auto worn=children_.find(retire[i]);worn!=children_.end()) {
                        bool any=false;
                        for (const auto child:worn->second) {
                            const auto& item=objects_.at(child);
                            if (item.description.pcode!=0x2f && item.parent_lifetime==old.lifetime) {adopted_.insert(child);any=true;}
                        }
                        if (any) ++carry_serial_;
                    }
            }
            const auto sequence=old.motion_sequence;
            erase_object(retire[i],0,false);
            tombstones_[old_at]=sequence;
        }
    }
    existing = here ? objects_.find(here) : objects_.end();
    if (arriving) {
        auto& object=objects_.at(arriving);
        if (const auto left=locals_.find(slot_of(object));left!=locals_.end() && left->second==arriving) locals_.erase(left);
        locals_[at]=arriving; adopted_.erase(arriving);
        // The new region's sequences are its own: what the old one sent is not compared with them, so the update below
        // replaces the description, appearance and motion.
        object.description_sequence=object.motion_sequence=update.sequence-1;
        object.appearance_sequence.reset(); object.override_sequence.reset();
        existing=objects_.find(arriving);
    } else if (existing == objects_.end()) {
        Object object; object.id=objects_.contains(at) ? next_spare_++ : at; object.description = update; object.local = {update.position,update.rotation};
        object.state=update.state; object.kinematics=update.kinematics;
        object.description_sequence = object.motion_sequence = update.sequence; object.motion_time_us=object.spin_time_us=time_us;
        if (update.appearance) object.appearance_sequence=update.sequence;
        object.lifetime = transferred_avatar ? transferred_avatar : next_lifetime_++;
        take_pending(object,at);
        const auto id=object.id;
        auto inserted = objects_.emplace(id,std::move(object)).first;
        globals_[update.global_id] = id; locals_[at] = id;
        bind(inserted->second); bind_waiting(at); bind_avatar(inserted->second); return Apply::changed;
    }
    auto& object = existing->second;
    const bool description_new=newer(update.sequence,object.description_sequence);
    const bool appearance_new=update.appearance && (!object.appearance_sequence || newer(update.sequence,*object.appearance_sequence));
    const bool appearance_rejected=update.appearance_invalid && (!object.appearance_sequence || newer(update.sequence,*object.appearance_sequence));
    const bool motion_new=newer(update.sequence,object.motion_sequence);
    if (!description_new && !appearance_new && !appearance_rejected && !motion_new) return Apply::ignored;
    if (description_new) {
        auto appearance=std::move(object.description.appearance);
        auto avatar_name=std::move(object.description.avatar_name);
        auto attachment_item=object.description.attachment_item;
        const bool invalid=object.description.appearance_invalid;
        object.description = update; object.description_sequence = update.sequence;
        if (!update.avatar_name) object.description.avatar_name=std::move(avatar_name);
        if (!update.attachment_item) object.description.attachment_item=attachment_item;
        if (!appearance_new) { object.description.appearance=std::move(appearance); object.description.appearance_invalid=invalid || appearance_rejected; }
        bind(object);
    } else if (appearance_new) {
        object.description.appearance=update.appearance; object.description.appearance_invalid=update.appearance_invalid;
    } else if (appearance_rejected) object.description.appearance_invalid=true;
    if (appearance_new) object.appearance_sequence=update.sequence;
    if (motion_new) {
        respin(object,update.rotation,update.kinematics,time_us);
        object.local = {update.position,update.rotation}; object.motion_sequence = update.sequence; object.motion_time_us=time_us;
        object.state=update.state; merge(object.kinematics,update.kinematics);
    }
    if (arriving) {take_pending(object,at); bind_waiting(at); bind_avatar(object);}
    return Apply::changed;
}
Apply World::motion(std::uint64_t generation, const Motion& update, std::uint64_t time_us) {
    if (generation != generation_ || !valid_motion(update) || !accept_region(update.region)) return Apply::ignored;
    const auto at=slot(update.region,update.local_id);
    const auto dead = tombstones_.find(at);
    if (dead != tombstones_.end() && !newer(update.sequence,dead->second)) return Apply::ignored;
    const auto id=object_id(update.region,update.local_id);
    const auto found = id ? objects_.find(id) : objects_.end();
    const auto appearance_sequence=update.appearance_sequence.value_or(update.sequence);
    if (found == objects_.end()) {
        auto previous = pending_.find(at);
        if (previous == pending_.end() && pending_.size() == pending_limit) return Apply::overflow;
        if (previous == pending_.end()) {
            auto saved=update; if (has_appearance(saved)) saved.appearance_sequence=appearance_sequence;
            pending_[at]=std::move(saved); pending_times_[at]=time_us; return Apply::changed;
        }
        auto& saved=previous->second; bool changed=false;
        if (newer(update.sequence,saved.sequence)) {
            pending_times_[at]=time_us; saved.sequence=update.sequence; saved.position=update.position; saved.rotation=update.rotation; saved.avatar=update.avatar;
            saved.state=update.state; merge(saved.kinematics,update.kinematics);
            changed=true;
        }
        if (has_appearance(update) && (!has_appearance(saved) || newer(appearance_sequence,saved.appearance_sequence.value_or(saved.sequence)))) {
            saved.appearance=update.appearance; saved.appearance_invalid=update.appearance_invalid;
            saved.appearance_sequence=appearance_sequence; changed=true;
        }
        return changed ? Apply::changed : Apply::ignored;
    }
    auto& object = found->second;
    const bool motion_new=newer(update.sequence,object.motion_sequence);
    const bool appearance_new=has_appearance(update) && (!object.appearance_sequence || newer(appearance_sequence,*object.appearance_sequence));
    const bool appearance_rejected=update.appearance_invalid && (!object.appearance_sequence || newer(appearance_sequence,*object.appearance_sequence));
    if (!motion_new && !appearance_new && !appearance_rejected) return Apply::ignored;
    if (motion_new) { respin(object,update.rotation,update.kinematics,time_us); object.motion_sequence=update.sequence; object.motion_time_us=time_us; object.local={update.position,update.rotation};
        object.state=update.state; merge(object.kinematics,update.kinematics); }
    if (appearance_new) {
        object.description.appearance=update.appearance; object.description.appearance_invalid=update.appearance_invalid;
        object.appearance_sequence=appearance_sequence;
    } else if (appearance_rejected) object.description.appearance_invalid=true;
    return Apply::changed;
}
Apply World::material_override(std::uint64_t generation,const material::OverrideUpdate& update) {
    if (generation!=generation_ || !material::valid_override(update) || !accept_region(update.region)) return Apply::ignored;
    const auto at=slot(update.region,update.local_id);
    const auto dead=tombstones_.find(at);
    const auto id=object_id(update.region,update.local_id);
    const auto object=id ? objects_.find(id) : objects_.end();
    if (dead!=tombstones_.end() && (update.sequence ? !newer(*update.sequence,dead->second) : object==objects_.end())) return Apply::ignored;
    if (object==objects_.end()) {
        auto previous=pending_overrides_.find(at);
        if (previous==pending_overrides_.end() && pending_overrides_.size()>=pending_limit) return Apply::overflow;
        if (previous!=pending_overrides_.end() && update.sequence && previous->second.sequence &&
            !newer(*update.sequence,*previous->second.sequence)) return Apply::ignored;
        auto saved=update;
        if (!saved.sequence && previous!=pending_overrides_.end()) saved.sequence=previous->second.sequence;
        pending_overrides_[at]=std::move(saved); return Apply::changed;
    }
    if (update.sequence && object->second.override_sequence && !newer(*update.sequence,*object->second.override_sequence)) return Apply::ignored;
    object->second.overrides=update.faces;
    if (update.sequence) object->second.override_sequence=update.sequence;
    return Apply::changed;
}
Apply World::remove(std::uint64_t generation, std::uint32_t sequence, std::uint64_t region, std::uint32_t local) {
    const auto at=slot(region,local);
    if (generation != generation_ || !at) return Apply::ignored;
    const auto dead = tombstones_.find(at);
    if (dead != tombstones_.end() && !newer(sequence,dead->second)) return Apply::ignored;
    const auto id=object_id(region,local);
    const auto object = id ? objects_.find(id) : objects_.end();
    // The player's avatar is never killed (LLViewerObjectList::killObject): a circuit it leaves may kill it before
    // the next one sends it, and its appearance and what it wears went with it. Nor is what it wore on that circuit.
    if (object!=objects_.end() && ((self_!=session::Uuid{} && object->second.description.global_id==self_ &&
        object->second.description.pcode==0x2f) || adopted_.contains(id))) return Apply::ignored;
    if (object != objects_.end() && (!newer(sequence,object->second.description_sequence) ||
                                    !newer(sequence,object->second.motion_sequence) ||
                                    (object->second.appearance_sequence && !newer(sequence,*object->second.appearance_sequence)) ||
                                    (object->second.override_sequence && !newer(sequence,*object->second.override_sequence)))) return Apply::ignored;
    if (object!=objects_.end()) if (const auto avatar=avatars_.find(object->second.description.global_id); avatar!=avatars_.end()) {
        if ((avatar->second.appearance && avatar->second.appearance->region==object->second.description.region && !newer(sequence,avatar->second.appearance->sequence)) ||
            (avatar->second.animations && avatar->second.animations->region==object->second.description.region && !newer(sequence,avatar->second.animations->sequence))) return Apply::ignored;
    }
    const auto pending = pending_.find(at);
    if (pending != pending_.end() && !newer(sequence,pending->second.sequence)) return Apply::ignored;
    const auto pending_override=pending_overrides_.find(at);
    if (pending_override!=pending_overrides_.end() && pending_override->second.sequence && !newer(sequence,*pending_override->second.sequence)) return Apply::ignored;
    if (dead == tombstones_.end() && tombstones_.size() == tombstone_limit) return Apply::overflow;
    if (object!=objects_.end() && object->second.description.pcode==0x2f &&
        !avatar_tombstones_.contains({object->second.description.region,object->second.description.global_id}) && avatar_tombstones_.size()>=tombstone_limit) return Apply::overflow;
    tombstones_[at] = sequence;
    if (object != objects_.end()) {
        // The simulator names the object alone: what is linked to it goes with it, as in the reference viewer
        // (LLViewerObject::markDead). Left in place, an avatar's attachments outlived it with no parent and so
        // no pose: hundreds to thousands of mesh objects counted as pending for the rest of a session at a
        // crowded venue (2026-11-23). An avatar seated on the object stays, with what it wears, and so does a
        // child described since: its parent's local id may by then be another object's.
        std::vector<ObjectId> gone{id}; std::unordered_set<ObjectId> visited{id};
        for (std::size_t i = 0; i < gone.size(); ++i) {
            const auto found = children_.find(gone[i]); if (found == children_.end()) continue;
            for (const auto child : found->second) {
                const auto linked = objects_.find(child);
                if (linked != objects_.end() && linked->second.description.pcode != 0x2f &&
                    !newer(linked->second.description_sequence,sequence) && visited.insert(child).second) gone.push_back(child);
            }
        }
        for (const auto each : gone) erase_object(each,sequence);
    }
    pending_.erase(at); pending_times_.erase(at); pending_overrides_.erase(at); return Apply::changed;
}
void World::bind_avatar(const Object& object) {
    if (object.description.pcode!=0x2f) {
        const auto found=avatars_.find(object.description.global_id);
        if (found!=avatars_.end()) { if (!found->second.lifetime) --pending_avatars_; avatars_.erase(found); }
        return;
    }
    const auto [it,inserted]=avatars_.try_emplace(object.description.global_id);
    if (!inserted && !it->second.lifetime) --pending_avatars_;
    it->second.lifetime=object.lifetime;
    it->second.region=object.description.region;
}
bool World::avatar_capacity(const session::Uuid& id) const {
    return avatars_.contains(id) || globals_.contains(id) || pending_avatars_<pending_limit;
}
AvatarState* World::avatar_target(const session::Uuid& id,std::uint64_t region,std::uint32_t sequence) {
    const auto dead=avatar_tombstones_.find({region,id});
    if (dead!=avatar_tombstones_.end() && !newer(sequence,dead->second)) return nullptr;
    const auto local=find_global(id);
    // A carried avatar takes its appearance and animations from the region it arrived in before that region sends it.
    const bool carried=local && objects_.at(*local).description.region==carried_region;
    if (local && (objects_.at(*local).description.pcode!=0x2f || (objects_.at(*local).description.region!=region && !carried))) return nullptr;
    const auto [it,inserted]=avatars_.try_emplace(id);
    if (inserted) {
        it->second.region=region;
        if (local) it->second.lifetime=objects_.at(*local).lifetime;
        else ++pending_avatars_;
    }
    return &it->second;
}
Apply World::avatar_appearance(std::uint64_t generation, const avatar::Appearance& update) {
    if (generation!=generation_ || !accept_region(update.region) || !avatar::valid(update)) return Apply::ignored;
    const auto dead=avatar_tombstones_.find({update.region,update.id});
    if (dead!=avatar_tombstones_.end() && !newer(update.sequence,dead->second)) return Apply::ignored;
    if (!avatar_capacity(update.id)) return Apply::overflow;
    auto* state=avatar_target(update.id,update.region,update.sequence); if (!state) return Apply::ignored;
    if (state->appearance && state->appearance->region==update.region && !newer(update.sequence,state->appearance->sequence)) return Apply::ignored;
    if (state->appearance && state->appearance->version && update.version && state->appearance->version->cof>=0 &&
        update.version->cof>=0 && update.version->cof<state->appearance->version->cof) return Apply::ignored;
    state->appearance=std::make_shared<avatar::Appearance>(update); ++state->revision; return Apply::changed;
}
Apply World::avatar_animations(std::uint64_t generation, const avatar::Animations& update) {
    if (generation!=generation_ || !accept_region(update.region) || !avatar::valid(update)) return Apply::ignored;
    if (update.object) {
        auto found=object_animations_.find(update.id);
        if (found!=object_animations_.end() && found->second->region==update.region && !newer(update.sequence,found->second->sequence)) return Apply::ignored;
        if (found==object_animations_.end() && object_animations_.size()>=pending_limit) return Apply::overflow;
        object_animations_[update.id]=std::make_shared<avatar::Animations>(update); return Apply::changed;
    }
    const auto dead=avatar_tombstones_.find({update.region,update.id});
    if (dead!=avatar_tombstones_.end() && !newer(update.sequence,dead->second)) return Apply::ignored;
    if (!avatar_capacity(update.id)) return Apply::overflow;
    auto* state=avatar_target(update.id,update.region,update.sequence); if (!state) return Apply::ignored;
    if (state->animations && state->animations->region==update.region && !newer(update.sequence,state->animations->sequence)) return Apply::ignored;
    state->animations=std::make_shared<avatar::Animations>(update); ++state->revision; return Apply::changed;
}
Apply World::avatar_look(std::uint64_t generation,const avatar::LookAt& update,std::uint64_t time_us) {
    if(generation!=generation_ || !accept_region(update.region) || !avatar::valid(update))return Apply::ignored;
    const auto dead=avatar_tombstones_.find({update.region,update.id});
    if(dead!=avatar_tombstones_.end() && !newer(update.sequence,dead->second))return Apply::ignored;
    if(!avatar_capacity(update.id))return Apply::overflow;
    auto* state=avatar_target(update.id,update.region,update.sequence);if(!state)return Apply::ignored;
    if(state->look && state->look->region==update.region && !newer(update.sequence,state->look->sequence))return Apply::ignored;
    auto look=std::make_shared<avatar::LookAt>(update);
    if (look->target==session::Uuid{}) {
        const auto offset=region_offset(look->region);
        look->position[0]+=offset[0];look->position[1]+=offset[1];
    }
    state->look=std::move(look);state->look_time_us=time_us;++state->revision;return Apply::changed;
}
std::optional<Pose> World::pose(ObjectId id) const { return pose(id,0); }
std::string World::unplaced(ObjectId id) const {
    const auto kind=[](const Object& o){return o.description.pcode==0x2f ? std::string("avatar") : "object "+std::to_string(o.description.local_id);};
    std::string chain;
    for (unsigned depth = 0; depth < 64; ++depth) {
        const auto object = objects_.find(id); if (object == objects_.end()) return chain.empty() ? "not in the world" : chain+" missing";
        const auto& child = object->second;
        if (!child.description.parent_id) return {};
        const auto name=(chain.empty() ? std::string("sitting on ") : chain+", on ");
        const auto parent = child.parent_lifetime ? objects_.find(child.parent) : objects_.end();
        if (parent == objects_.end() || parent->second.lifetime != child.parent_lifetime) {
            if (child.parent_pending) return name+"object "+std::to_string(child.description.parent_id)+" not received";
            const auto there=objects_.find(object_id(child.description.region,child.description.parent_id));
            if (there==objects_.end()) return name+"object "+std::to_string(child.description.parent_id)+" not linked (deleted before this update)";
            return name+kind(there->second)+" replaced since the link";
        }
        chain=name+kind(parent->second); id = child.parent;
    }
    return chain+": parent chain too deep";
}
bool World::avatar_ancestor(ObjectId id) const {
    for (unsigned depth = 0; depth < 64; ++depth) {
        const auto child = objects_.find(id);
        if (child == objects_.end() || !child->second.description.parent_id || !child->second.parent_lifetime) return false;
        const auto parent = objects_.find(child->second.parent);
        if (parent == objects_.end() || parent->second.lifetime != child->second.parent_lifetime) return false;
        if (parent->second.description.pcode == 0x2f) return true;
        id = parent->first;
    }
    return false;
}
std::optional<Pose> World::pose(ObjectId id, unsigned depth) const {
    if (depth == 64) return std::nullopt;
    const auto object = objects_.find(id); if (object == objects_.end()) return std::nullopt;
    const auto& child = object->second; const auto parent_id = child.parent;
    if (!child.description.parent_id) {
        auto pose=child.local;
        const auto offset=region_offset(child.description.region);
        pose.position[0]+=offset[0]; pose.position[1]+=offset[1];
        return pose;
    }
    const auto parent = objects_.find(parent_id);
    if (!child.parent_lifetime || parent == objects_.end() || parent->second.lifetime != child.parent_lifetime) return std::nullopt;
    const auto parent_pose = pose(parent_id,depth+1); if (!parent_pose) return std::nullopt;
    const auto offset = rotate(parent_pose->rotation,child.local.position);
    return Pose{{parent_pose->position[0]+offset[0],parent_pose->position[1]+offset[1],parent_pose->position[2]+offset[2]},
                multiply(parent_pose->rotation,child.local.rotation)};
}
}
