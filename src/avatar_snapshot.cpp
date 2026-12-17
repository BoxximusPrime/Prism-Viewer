#include "avatar_snapshot.h"
#include <algorithm>
#include <set>

namespace prism::avatar {
namespace {
std::size_t bytes(const AvatarCommand& command) {
    std::size_t result=sizeof(command);
    if(command.appearance) {
        const auto& a=*command.appearance;result+=sizeof(a)+a.parameters.size();
        if(a.textures)result+=a.textures->faces.size()*sizeof(world::TextureFace);
        if(a.attachments)result+=a.attachments->size()*sizeof(Attachment);
    }
    if(command.animations)result+=sizeof(Animations)+command.animations->playing.size()*sizeof(Animation)+command.animations->sources.size()*sizeof(session::Uuid);
    return result;
}
bool attached_to(const world::World& world,const world::Object& object,world::ObjectId root) {
    const auto* child=&object;
    for(unsigned depth=0;depth<64;++depth) {
        const auto* parent=world.described_parent(*child);
        if(!parent || !child->parent_lifetime || child->parent_lifetime!=parent->lifetime)return false;
        if(parent->description.pcode==0x2f)return parent->id==root;
        child=parent;
    }
    return false;
}
}
const AvatarInput* AvatarFrame::find(const session::Uuid& id) const {
    const auto found=std::lower_bound(avatars.begin(),avatars.end(),id,[](const auto& avatar,const auto& id){return avatar->id<id;});
    return found!=avatars.end() && (*found)->id==id ? found->get() : nullptr;
}
void AvatarExchange::invalidate(std::uint64_t epoch,std::uint64_t generation) {
    auto frame=std::make_shared<AvatarFrame>();frame->epoch=epoch;frame->generation=generation;frame->observed=std::chrono::steady_clock::now();
    std::lock_guard lock(mutex_);
    if(latest_ && latest_->epoch>=epoch)return;
    latest_=std::move(frame);commands_.clear();unpublished_.clear();command_bytes_=0;failed_=false;
}
void AvatarExchange::reset(std::uint64_t epoch,std::uint64_t generation) {
    objects_.clear();adopted_roots_.clear();loose_.clear();epoch_=epoch;generation_=generation;
    auto frame=std::make_shared<AvatarFrame>();frame->epoch=epoch;frame->generation=generation;frame->revision=++revision_;frame->observed=std::chrono::steady_clock::now();
    previous_=frame;
    std::lock_guard lock(mutex_);if(latest_ && latest_->epoch>epoch)return;
    latest_=std::move(frame);commands_.clear();unpublished_.clear();command_bytes_=0;failed_=false;
}
void AvatarExchange::append(AvatarCommand command) {
    const auto amount=bytes(command);std::lock_guard lock(mutex_);
    if(failed_ || !latest_ || latest_->epoch!=epoch_)return;
    const auto limit=test_command_budget_.value_or(command_memory_.limit());
    if(commands_.size()+unpublished_.size()>=command_limit || command_bytes_>limit || amount>limit-command_bytes_) {
        failed_=true;return;
    }
    unpublished_.push_back(std::move(command));command_bytes_+=amount;
}
void AvatarExchange::appearance(const world::World& world,const session::Uuid& id,std::uint64_t time) {
    const auto found=world.avatars().find(id);if(found==world.avatars().end() || !found->second.appearance)return;
    const auto& state=found->second;append({id,state.lifetime,state.revision,time,state.appearance,{}});
}
void AvatarExchange::animations(const world::World& world,const session::Uuid& id,std::uint64_t time) {
    const auto found=world.avatars().find(id);if(found==world.avatars().end() || !found->second.animations)return;
    const auto& state=found->second;append({id,state.lifetime,state.revision,time,{},state.animations});
}
std::shared_ptr<const world::Object> AvatarExchange::object(const world::Object& value) {
    auto& previous=objects_[value.id];
    if(!previous || previous->lifetime!=value.lifetime || previous->parent_lifetime!=value.parent_lifetime || previous->parent_pending!=value.parent_pending ||
       previous->description_sequence!=value.description_sequence || previous->motion_sequence!=value.motion_sequence ||
       previous->appearance_sequence!=value.appearance_sequence || previous->override_sequence!=value.override_sequence || previous->overrides!=value.overrides)
        previous=std::make_shared<const world::Object>(value);
    return previous;
}
std::shared_ptr<const world::Object> AvatarExchange::control_object(const world::Object& source,bool owner) {
    // Stable derived objects keep attachment revisions (and GPU content) unchanged
    // while the Animesh linkset root is unchanged.
    const auto original=object(source);
    auto& [from,derived]=(owner ? control_owners_ : control_roots_)[source.id];
    if(from==original && derived) return derived;
    auto value=std::make_shared<world::Object>(source);
    if(owner) {
        value->description.pcode=0x2f;value->description.local_id=control_owner_local;value->description.parent_id=0;
        value->parent_lifetime=0;value->description.avatar_name.reset();
    } else {
        value->description.parent_id=control_owner_local;value->parent_lifetime=source.lifetime;
        value->state=value->description.state=control_attachment_state;value->local={};
    }
    from=original;derived=std::move(value);return derived;
}
std::shared_ptr<const world::Object> AvatarExchange::adopted_object(const world::Object& source,const world::Object& wearer) {
    const auto original=object(source);
    auto& [from,derived]=adopted_roots_[source.id];
    if(from==original && derived && derived->description.parent_id==wearer.description.local_id && derived->parent_lifetime==wearer.lifetime) return derived;
    auto value=std::make_shared<world::Object>(source);
    value->description.parent_id=wearer.description.local_id;value->parent_lifetime=wearer.lifetime;value->parent_pending=false;
    from=original;derived=std::move(value);return derived;
}
void AvatarExchange::add_adopted(const world::World& world,const world::Object& wearer,AvatarInput& avatar,std::set<world::ObjectId>& retained) {
    // Attachments are found by local id (attachment_root): one the new circuit already uses is left out.
    std::set<std::uint32_t> taken{wearer.description.local_id};
    for(const auto& item:avatar.attachments)taken.insert(item->description.local_id);
    for(const auto root:world.adopted()) {
        const auto* item=world.find(root);if(!item || taken.contains(item->description.local_id))continue;
        std::vector<std::shared_ptr<const world::Object>> linkset{adopted_object(*item,wearer)};
        bool clash=false;
        for(const auto child:world.affected(root)) if(child!=root) {
            const auto* part=world.find(child);if(!part)continue;
            // Only this linkset: descendants whose parent chain reaches the root.
            const auto* walk=part;bool inside=false;
            for(unsigned depth=0;depth<64 && walk;++depth) {
                const auto* up=world.described_parent(*walk);
                if(!up || walk->parent_lifetime!=up->lifetime)break;
                if(up->id==root) {inside=true;break;}
                walk=up;
            }
            if(!inside)continue;
            if(taken.contains(part->description.local_id)) {clash=true;break;}
            linkset.push_back(object(*part));
        }
        if(clash)continue;
        for(const auto& part:linkset) {taken.insert(part->description.local_id);retained.insert(part->id);avatar.attachments.push_back(part);}
    }
    std::sort(avatar.attachments.begin(),avatar.attachments.end(),[](const auto& a,const auto& b){return a->description.local_id<b->description.local_id;});
}
std::shared_ptr<const world::Object> AvatarExchange::loose_object(const world::Object& source,const world::Object& parent) {
    const auto original=object(source);
    if(source.description.parent_id==parent.description.local_id)return original;
    auto& [from,derived]=loose_[source.id];
    if(from==original && derived && derived->description.parent_id==parent.description.local_id)return derived;
    auto value=std::make_shared<world::Object>(source);
    value->description.parent_id=parent.description.local_id;value->parent_pending=false;
    from=original;derived=std::move(value);return derived;
}
// After a teleport or a crossing the region arrived in sends a worn linkset again one prim at a time. Between its
// root and another of its prims, that prim still names the root as it was in the region left (or the carried one):
// World::described_parent gives it none and it was left out, so hair of several prims showed in part until the rest
// came, and in a busy region that is not soon (2026-12-09). The reference viewer keeps what the avatar wears until
// each piece is replaced (LLViewerObject::setRegion takes the children along). So here: a prim still linked to a
// worn parent stays worn, presented under the local id its parent has now.
void AvatarExchange::add_loose(const std::vector<const world::Object*>& loose,AvatarInput& avatar,std::set<world::ObjectId>& retained) {
    // Attachments are found by local id (attachment_root): one already in use is left out, as for adopted roots.
    std::set<std::uint32_t> taken{avatar.root->description.local_id};
    std::map<world::ObjectId,const world::Object*> shown;
    for(const auto& item:avatar.attachments) {taken.insert(item->description.local_id);shown[item->id]=item.get();}
    bool any=false;
    for(const auto* part:loose) { // parents before children (World::affected)
        if(part->description.pcode==0x2f || !part->parent_lifetime || taken.contains(part->description.local_id))continue;
        const auto parent=shown.find(part->parent);
        if(parent==shown.end() || parent->second->lifetime!=part->parent_lifetime)continue;
        auto value=loose_object(*part,*parent->second);
        taken.insert(value->description.local_id);retained.insert(part->id);shown[part->id]=value.get();
        avatar.attachments.push_back(std::move(value));any=true;
    }
    if(any)std::sort(avatar.attachments.begin(),avatar.attachments.end(),[](const auto& a,const auto& b){return a->description.local_id<b->description.local_id;});
}
void AvatarExchange::publish_controls(const world::World& world,AvatarFrame& frame,std::set<world::ObjectId>& retained) {
    std::vector<std::shared_ptr<const AvatarInput>> controls;
    std::set<world::ObjectId> roots;
    for(const auto& [id,source]:world.objects()) {
        const auto& description=source.description;
        if(!description.shape.animated || description.pcode==0x2f || controls.size()>=1024) continue;
        const world::Object* parent=description.parent_id ? world.described_parent(source) : nullptr;
        const bool attached=parent && parent->description.pcode==0x2f && source.parent_lifetime==parent->lifetime;
        // In-world linkset roots and roots attached directly to an avatar; seated Animesh is not supported.
        if(description.parent_id && !attached) continue;
        auto pose=world.pose(id);
        if(attached) pose=world.pose(parent->id);
        if(!pose) continue;
        auto input=std::make_shared<AvatarInput>();input->id=description.global_id;input->control=true;
        input->lifetime=source.lifetime;input->revision=frame.revision;
        input->root=control_object(source,true);roots.insert(id);
        input->pose=pose;input->appearance=control_appearance_;
        if(const auto found=world.object_animations().find(description.global_id);found!=world.object_animations().end()) input->animations=found->second;
        if(attached) {input->wearer=parent->description.global_id;input->wearer_attachment=description.local_id;}
        input->attachments.push_back(control_object(source,false));retained.insert(id);
        auto children=world.affected(id);
        for(const auto child:children) if(child!=id) {
            const auto* item=world.find(child);if(!item) continue;
            // Only this linkset: descendants whose parent chain reaches the root.
            const auto* walk=item;bool inside=false;
            for(unsigned depth=0;depth<64 && walk;++depth) {
                const auto* up=world.described_parent(*walk);
                if(!up || walk->parent_lifetime!=up->lifetime) break;
                if(up->id==id) {inside=true;break;}
                walk=up;
            }
            if(inside) {input->attachments.push_back(object(*item));retained.insert(child);}
        }
        std::sort(input->attachments.begin(),input->attachments.end(),[](const auto& a,const auto& b){return a->description.local_id<b->description.local_id;});
        const auto* old=previous_ ? previous_->find(input->id) : nullptr;
        input->attachments_revision=old && old->lifetime==input->lifetime && old->attachments==input->attachments ? old->attachments_revision : frame.revision;
        // The motion timeline takes a list only under a newer revision; the object's own sequence does not
        // change when only its ObjectAnimation list does.
        input->state_revision=old && old->lifetime==input->lifetime && old->animations==input->animations ? old->state_revision : frame.revision;
        if(!attached) {
            // Drawn where its root prim is drawn, as the reference (LLControlAvatar::matchVolumeTransform): the prims'
            // prediction, not an avatar's smoothing, which trailed its unrigged prims and riders by its 60 ms lag.
            auto motion=world::predicted_motion(world,source);
            const bool continuous=old && old->lifetime==input->lifetime && old->root->id==source.id;
            if(continuous && old->root==input->root && old->pose==input->pose && old->motion.seat==motion) input->motion=old->motion;
            else input->motion=seat_sample(source,*input->pose,0,std::move(motion),continuous ? &old->motion : nullptr,shown_.load(std::memory_order_relaxed));
        }
        if(old && old->root==input->root && old->pose==input->pose && old->animations==input->animations && old->attachments==input->attachments &&
           old->wearer==input->wearer && old->motion.seat==input->motion.seat) {
            const auto found=std::lower_bound(previous_->avatars.begin(),previous_->avatars.end(),input->id,[](const auto& a,const auto& id){return a->id<id;});
            controls.push_back(*found);
        } else controls.push_back(std::move(input));
    }
    std::erase_if(control_owners_,[&](const auto& item){return !roots.contains(item.first);});
    std::erase_if(control_roots_,[&](const auto& item){return !roots.contains(item.first);});
    if(controls.empty()) return;
    frame.avatars.insert(frame.avatars.end(),controls.begin(),controls.end());
    std::sort(frame.avatars.begin(),frame.avatars.end(),[](const auto& a,const auto& b){return a->id<b->id;});
}
void AvatarExchange::publish(const world::World& world,std::uint64_t time,std::chrono::steady_clock::time_point observed,
                             std::shared_ptr<const world::LinksetMotions> linksets) {
    auto frame=std::make_shared<AvatarFrame>();frame->epoch=epoch_;frame->generation=generation_;frame->revision=++revision_;
    frame->time_us=time;frame->observed=observed;frame->linksets=std::move(linksets);std::set<world::ObjectId> retained;
    for(const auto& [id,state]:world.avatars()) {
        const auto local=world.find_global(id);const auto* root=local ? world.find(*local) : nullptr;
        if(!root || !state.lifetime || state.lifetime!=root->lifetime || root->description.pcode!=0x2f)continue;
        auto avatar=std::make_shared<AvatarInput>();avatar->id=id;avatar->lifetime=root->lifetime;avatar->revision=frame->revision;avatar->state_revision=state.revision;
        avatar->root=object(*root);retained.insert(*local);avatar->pose=world.pose(*local);avatar->appearance=state.appearance;avatar->animations=state.animations;
        if(!avatar->pose)avatar->unplaced=world.unplaced(*local);
        avatar->look=state.look;avatar->look_time_us=state.look_time_us;
        if(state.look && state.look->target!=session::Uuid{}) {
            if(const auto target=world.find_global(state.look->target)) {
                avatar->look_target=world.pose(*target);const auto* object=world.find(*target);
                avatar->look_target_avatar=object->description.pcode==0x2f;avatar->target_lifetime=object->lifetime;
            }
        }
        const auto children=world.affected(*local);
        std::vector<const world::Object*> loose; // linked under the player's avatar, but not where its description says
        for(const auto child:children) if(child!=*local) {
            const auto* item=world.find(child);if(!item)continue;
            if(!attached_to(world,*item,*local)) {if(id==self_)loose.push_back(item);continue;}
            avatar->attachments.push_back(object(*item));retained.insert(child);
        }
        // Avatar evaluation finds attachments by local id: ordered by it, not by object id (a prim that crossed
        // into this region keeps the id it had before, World::full).
        std::sort(avatar->attachments.begin(),avatar->attachments.end(),[](const auto& a,const auto& b){return a->description.local_id<b->description.local_id;});
        if(id==self_ && !world.adopted().empty())add_adopted(world,*root,*avatar,retained);
        if(!loose.empty())add_loose(loose,*avatar,retained);
        const auto* old=previous_ ? previous_->find(id) : nullptr;
        avatar->attachments_revision=old && old->lifetime==avatar->lifetime && old->attachments==avatar->attachments ? old->attachments_revision : frame->revision;
        if(avatar->pose) {
            const bool continuous=old && old->lifetime==avatar->lifetime && old->root->id==root->id && old->root->description.parent_id==root->description.parent_id && old->root->parent_lifetime==root->parent_lifetime;
            std::uint8_t roles=0;const bool self=id==self_;
            if(avatar->animations)for(const auto& animation:avatar->animations->playing)roles|=animation.body|body_role(animation.id);
            std::optional<float> facing;
            if(self && !root->description.parent_id)if(const auto yaw=self_facing_.load(std::memory_order_relaxed);std::isfinite(yaw))facing=yaw;
            const auto same_facing=[&](const RootMotion& motion){return motion.facing_set==facing.has_value() && (!facing || std::abs(std::remainder(motion.facing-*facing,6.2831853f))<1e-4f);};
            // Seated: how the seat moves between updates, and when it (or what it stands on) was last moved by one.
            std::optional<world::MotionPrediction> seat;double seat_time=0;
            if(root->description.parent_id) {
                seat=world::predicted_motion(world,*root,true);
                const auto* up=root;
                for(unsigned depth=0;depth<64 && up && up->description.parent_id;++depth) {
                    up=world.find(up->parent);
                    if(up)seat_time=std::max(seat_time,double(up->motion_time_us)*1e-6);
                }
            }
            if(continuous && old->root->motion_sequence==root->motion_sequence && old->pose==avatar->pose && old->motion.seat==seat) {
                // New body inputs without a new sample take effect from now; earlier facing stays put.
                avatar->motion=old->motion.roles==roles && old->motion.self==self && same_facing(old->motion) ? old->motion : rebase_body(old->motion,roles,self,double(time)*1e-6,facing);
            } else if(root->description.parent_id) {
                avatar->motion=seat_sample(*root,*avatar->pose,seat_time,std::move(seat),continuous ? &old->motion : nullptr,shown_.load(std::memory_order_relaxed));
                avatar->motion.roles=roles;avatar->motion.self=self;
            } else {
                avatar->motion=root_sample(*root,*avatar->pose,continuous ? &old->motion : nullptr,shown_.load(std::memory_order_relaxed));
                avatar->motion.steer=true;avatar->motion.roles=roles;avatar->motion.self=self;
                avatar->motion.facing_set=facing.has_value();avatar->motion.facing=facing.value_or(0.f);
            }
        }
        if(old && old->root==avatar->root && old->pose==avatar->pose && old->unplaced==avatar->unplaced && old->appearance==avatar->appearance && old->animations==avatar->animations && old->attachments==avatar->attachments &&
           old->look==avatar->look && old->look_target==avatar->look_target && old->target_lifetime==avatar->target_lifetime && old->motion.seat==avatar->motion.seat) {
            const auto found=std::lower_bound(previous_->avatars.begin(),previous_->avatars.end(),id,[](const auto& a,const auto& id){return a->id<id;});
            frame->avatars.push_back(*found);
        } else frame->avatars.push_back(std::move(avatar));
    }
    publish_controls(world,*frame,retained);
    std::erase_if(objects_,[&](const auto& item){return !retained.contains(item.first);});
    std::erase_if(adopted_roots_,[&](const auto& item){return !world.adopted().contains(item.first);});
    std::erase_if(loose_,[&](const auto& item){return !retained.contains(item.first);});
    std::lock_guard lock(mutex_);
    if(!latest_ || latest_->epoch!=epoch_)return;
    commands_.insert(commands_.end(),std::make_move_iterator(unpublished_.begin()),std::make_move_iterator(unpublished_.end()));unpublished_.clear();
    std::erase_if(commands_,[&](auto& command) {
        const auto found=world.avatars().find(command.id);
        if(found==world.avatars().end() || (command.lifetime && command.lifetime!=found->second.lifetime)) {command_bytes_-=bytes(command);return true;}
        if(!command.lifetime)command.lifetime=found->second.lifetime;
        return false;
    });
    frame->failed=failed_ || world.generation()!=generation_;
    if(frame->failed) {frame->avatars.clear();commands_.clear();command_bytes_=0;}
    previous_=frame;latest_=std::move(frame);
}
AvatarChanges AvatarExchange::take() {
    std::lock_guard lock(mutex_);AvatarChanges result;result.frame=latest_;
    result.commands.reserve(commands_.size());std::size_t retained=0;
    for(auto& command:commands_) {
        if(command.lifetime) {command_bytes_-=bytes(command);result.commands.push_back(std::move(command));}
        else {if(&command!=&commands_[retained])commands_[retained]=std::move(command);++retained;}
    }
    commands_.resize(retained);
    return result;
}
std::shared_ptr<const AvatarFrame> AvatarExchange::latest() const {std::lock_guard lock(mutex_);return latest_;}
}
