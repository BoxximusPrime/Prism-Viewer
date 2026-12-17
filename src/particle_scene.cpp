#include "world_scene.h"
#include "avatar_frame.h"
#include <unordered_map>

namespace prism::world {

// Particle sources stand where their prims are drawn this frame: world prims by their own entry, worn prims by
// the attachment drawing them (a rigged one by its avatar), as floating text does (place_hover_texts). A prim
// with nothing drawn (its mesh or sculpt not loaded, or failed) still emits, as in the reference viewer: a
// world prim from where the worker last saw it, a worn one from where its avatar puts it.
void WorldScene::place_particle_sources(const ParticleSources& sources,const avatar::AvatarRenderFrame* avatars,
                                        std::vector<ParticleSourcePlacement>& out,ParticlePlacementCounts* counts) const {
    using namespace DirectX;
    out.clear();
    if(counts)*counts={};
    if(!active_ || sources.epoch!=epoch_ || sources.items.empty())return;
    struct Place {XMFLOAT3 position;XMFLOAT4 rotation;};
    // Why the last look found no place, or how it found one.
    bool hud=false,undrawn=false;
    const auto drawn=[&](const Instance& instance)->std::optional<Place> {
        if(instance.hud) {hud=true;return std::nullopt;}
        // A rigged prim is posed by its skeleton; its avatar's root stands in for it. A flexible prim's skin is
        // its own and it stands where it is.
        if(instance.skin && !instance.flexible)return Place{instance.avatar_root,instance.avatar_rotation};
        if(instance.use_rotation)return Place{instance.position,instance.rotation};
        XMFLOAT4 q;XMStoreFloat4(&q,XMQuaternionRotationRollPitchYaw(0,instance.yaw,0));return Place{instance.position,q};
    };
    const auto turned=[&](const Pose& pose) {
        const auto& p=pose.position;const auto& q=pose.rotation;undrawn=true;
        return Place{{p[0],p[2],-p[1]},{q[0],q[2],-q[1],q[3]}};
    };
    const auto find=[&](ObjectId object,std::uint64_t lifetime,bool attached,const std::optional<Pose>& seen)->std::optional<Place> {
        hud=undrawn=false;
        if(attached) {
            if(const auto* instance=worn_instance(object))return drawn(*instance);
            if(avatars)for(const auto& emitter:avatars->emitters)if(emitter.object==object && emitter.lifetime==lifetime)return turned(emitter.pose);
            return std::nullopt;
        }
        const auto found=objects_.find(object);
        if(found!=objects_.end() && found->second.lifetime==lifetime)return drawn(found->second.instance);
        return seen ? std::optional{turned(*seen)} : std::nullopt;
    };
    for(const auto& item:sources.items) {
        const auto place=find(item.object,item.lifetime,item.attached,item.pose);
        if(counts) {
            counts->worn+=item.attached;counts->ribbons+=(item.system.part_flags & ParticleSystem::ribbon)!=0;
            if(place) {++counts->placed;counts->undrawn+=undrawn;}
            else ++(hud ? counts->hud : item.attached ? counts->lost_worn : counts->lost_world);
        }
        if(!place)continue;
        ParticleSourcePlacement placement{&item,place->position,place->rotation};
        if(item.target) {
            // A target is aimed at only where it is drawn.
            if(const auto target=find(item.target,item.target_lifetime,item.target_attached,std::nullopt))placement.target=target->position;
        } else if(item.system.target!=session::Uuid{} && avatars) {
            // The reference viewer aims at the avatar's root; the nameplate stands about a metre above it.
            for(const auto& anchor:avatars->nameplates) if(anchor.id==item.system.target) {
                placement.target=XMFLOAT3{anchor.position.x,anchor.position.z-1.f,-anchor.position.y};break;
            }
        }
        out.push_back(placement);
    }
}

}
