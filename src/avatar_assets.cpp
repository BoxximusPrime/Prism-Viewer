#include "avatar_assets.h"
#include <set>

namespace prism::avatar {
namespace {
bool attached_to(const world::World& world,const world::Object& object,world::ObjectId avatar) {
    auto child=&object;
    for(unsigned depth=0;depth<64;++depth) {
        const auto* parent=world.described_parent(*child);
        if(!parent || !child->parent_lifetime || child->parent_lifetime!=parent->lifetime) return false;
        if(parent->description.pcode==0x2f) return parent->id==avatar;
        child=parent;
    }
    return false;
}
}
void AssetInterests::observe(Entry& entry) {
    if(entry.terminal) return;
    std::visit([&](const auto& handle) {
        const auto asset=handle.snapshot();entry.status=asset.status();
        entry.terminal=!entry.status.needs_poll() && entry.status.failure!=streaming::Failure::context_reset;
        if(entry.status.final()) {
            if constexpr(std::is_same_v<std::decay_t<decltype(asset)>,material::Asset>) entry.pbr=asset.value;
            if constexpr(std::is_same_v<std::decay_t<decltype(asset)>,legacy::Asset>) entry.legacy=asset.value;
            if constexpr(requires{asset.skin;}) entry.rigged=bool(asset.skin);
        }
    },entry.request);
    // This owner discovers/captures dependencies. The render consumer owns actual
    // image residency; observing completion must not repeatedly decode evicted pixels.
    if(entry.terminal) entry.request=streaming::Handle<mesh::Asset>{};
}
ContentStats AssetInterests::refresh(const world::World& world,const streaming::AssetClient& assets) {
    if(generation_!=world.generation()) {reset();generation_=world.generation();}
    for(auto& [key,entry]:entries_) observe(entry);
    ContentStats stats;std::set<Key> desired;bool discovering=false;
    // A bound on a world gone wrong, not a budget: as a share of the world RAM pool it fell with free commit, and
    // what an avatar arriving after that wears was not asked for (WorldScene::record_ceiling has the case).
    const auto limit=explicit_limit_ ? explicit_limit_ : std::size_t(1)<<19;
    const auto room=limit>entries_.size() ? limit-entries_.size() : 0;
    std::size_t added=0;
    const auto want=[&](const Key& key) {
        if(key.image==session::Uuid{}) return;
        if(desired.contains(key)) return;
        // Shrinking admission must not forget an already observed outfit.
        if(!entries_.contains(key)) {
            if(added>=room) {stats.limit=true;return;}
            ++added;
        }
        desired.insert(key);
    };
    for(const auto& [id,avatar]:world.avatars()) {
        const auto local=world.find_global(id);const auto* root=local ? world.find(*local) : nullptr;
        if(!root || !avatar.lifetime || root->lifetime!=avatar.lifetime || root->description.pcode!=0x2f) continue;
        ++stats.avatars;
        const auto* textures=avatar.appearance && avatar.appearance->textures ? &*avatar.appearance->textures : nullptr;
        const auto image=[&](const ImageSource& source) {
            if(source.kind==ImageKind::asset) want({Kind::texture,source.image});
            else if(source.kind==ImageKind::baked) want({Kind::baked,source.image,id,source.slot});
        };
        const auto texture=[&](const session::Uuid& texture){image(resolve_image(texture,textures));};
        for(unsigned slot=0;slot<baked_texture_faces.size();++slot) image(baked_image(textures,BakeSlot(slot)));
        if(avatar.animations) for(const auto& clip:avatar.animations->playing)
            if(!clip.expression && !expression_id(clip.id))want({Kind::animation,clip.id});
        for(auto child_id:world.affected(*local)) {
            const auto* child=world.find(child_id);
            if(!child || child==root || !attached_to(world,*child,*local)) continue;
            ++stats.attachments;const auto& object=child->description;
            if(object.shape.sculpt) {
                const auto type=object.shape.sculpt_type&7;
                if(type==5 || type==6) want({Kind::mesh,object.asset_id});
                else if(type>=1 && type<=4) texture(object.asset_id);
            }
            if(object.projector) texture(object.projector->texture);
            const auto legacy=[&](const world::TextureFace& face) {
                texture(face.texture);
                if(face.material==session::Uuid{}) return;
                Key key{Kind::legacy,face.material};key.region=object.region;want(key);
                if(auto it=entries_.find(key);it!=entries_.end()) {
                    const auto& value=it->second.legacy;
                    discovering|=it->second.status.needs_poll();
                    if(value) for(const auto* map:{&value->normal,&value->specular}) if(map->image) texture(*map->image);
                } else discovering=true;
            };
            if(object.appearance) {
                legacy(object.appearance->base);
                for(const auto& face:object.appearance->faces) legacy(face);
            }
            for(const auto& face:object.pbr_faces) {
                if(face.material==session::Uuid{}) continue;
                const Key key{Kind::pbr,face.material};want(key);
                if(auto it=entries_.find(key);it!=entries_.end()) {
                    const auto& value=it->second.pbr;
                    discovering|=it->second.status.needs_poll();
                    if(value) {
                        auto resolved=*value;
                        for(const auto& change:child->overrides) if(change.face==face.face) resolved=material::apply(resolved,change.value);
                        for(const auto& map:resolved.textures) if(map.image) texture(*map.image);
                    }
                } else discovering=true;
            }
        }
    }
    std::erase_if(entries_,[&](const auto& entry){return !desired.contains(entry.first);});
    for(const auto& key:desired) {
        auto it=entries_.find(key);
        if(it!=entries_.end() && !it->second.terminal) {
            const auto status=it->second.status;
            const bool reacquire=(std::visit([](const auto& handle){return !handle;},it->second.request) && status.needs_poll()) ||
                                  status.failure==streaming::Failure::context_reset;
            if(reacquire) {entries_.erase(it);it=entries_.end();}
        }
        if(it==entries_.end()) {
            // Capture/reference quality; projected-demand policy belongs to frame preparation.
            Request request;
            switch(key.kind) {
            case Kind::mesh: request=assets.request_mesh(key.image,{50,3,true});break;
            case Kind::animation: request=assets.request_animation(key.image,80);break;
            case Kind::texture: request=assets.request_texture(key.image,{40});break;
            case Kind::baked: request=assets.request_baked_texture(key.avatar,key.image,key.slot,{60});break;
            case Kind::pbr: request=assets.request_material(key.image,50);break;
            case Kind::legacy: request=assets.request_legacy(key.image,key.region);break;
            }
            it=entries_.emplace(key,Entry{std::move(request)}).first;observe(it->second);
        }
        {
            const auto status=it->second.status;
            if(status.needs_poll()) ++stats.pending;
            else if(!status.final()) ++stats.failed;
            else {
                ++stats.ready;
                switch(key.kind) {
                case Kind::mesh: ++stats.meshes;break;
                case Kind::animation: ++stats.animations;break;
                case Kind::texture: ++stats.textures;break;
                case Kind::baked: ++stats.baked;break;
                default: ++stats.materials;break;
                }
                if(it->second.rigged) ++stats.rigged;
            }
        }
    }
    memory_.usage(entries_.size()*(sizeof(Key)+sizeof(Entry)+64));
    stats.total=entries_.size();stats.needs_poll=stats.pending || discovering || stats.limit;return stats;
}
}
