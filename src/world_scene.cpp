#include "world_scene.h"
#include "asset_priority.h"
#include <atomic>
#include "avatar_frame.h"
#include "skin_thickness.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <ostream>
#include "inventory.h"
#include "texture_bc7.h"
#include <stdexcept>

namespace prism::world {
namespace {
// A texture's floor: what it shows with no room for more (reduced_image), and what trim_textures neither
// steps below nor gives up in view. Renderer::can_admit_texture admits one this small over a full budget.
constexpr unsigned floor_side=64;
// The largest of an image's own levels no larger than `side`, as an image of its own: nothing is fetched or
// decoded again. BC7 levels stay whole blocks. None for an image already that small, or one with a morph mask
// (a bake's, which is read whole).
std::shared_ptr<const texture::Image> reduced_image(const texture::Image& image,unsigned side) {
    if(!image.morph_mask.empty())return nullptr;
    const bool compressed=!image.bc7.empty();
    unsigned level=0,width=image.width,height=image.height;std::size_t offset=0;
    while(std::max(width,height)>side && level<image.mips.size()) {
        const auto w=std::max(1u,width/2),h=std::max(1u,height/2);
        if(compressed && (w%4 || h%4))break;
        offset+=texture::bc7_level_bytes(width,height);width=w;height=h;++level;
    }
    if(!level)return nullptr;
    auto out=std::make_shared<texture::Image>();
    out->width=width;out->height=height;out->opaque=image.opaque;out->alpha_mask=image.alpha_mask;
    out->source_width=image.source_width;out->source_height=image.source_height;
    out->mips.assign(image.mips.begin()+level,image.mips.end());
    if(compressed) {
        out->bc7.assign(image.bc7.begin()+std::ptrdiff_t(offset),image.bc7.end());
        // Compressed mips keep no RGBA: the base's is averaged down for the CPU's readers (opacity, captures).
        const auto fx=image.width/width,fy=image.height/height;out->rgba.resize(std::size_t(width)*height*4);
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)for(unsigned c=0;c<4;++c) {
            unsigned sum=0;
            for(unsigned j=0;j<fy;++j)for(unsigned i=0;i<fx;++i)sum+=image.rgba[(std::size_t(y*fy+j)*image.width+x*fx+i)*4+c];
            out->rgba[(std::size_t(y)*width+x)*4+c]=std::uint8_t(sum/(fx*fy));
        }
    } else out->rgba=image.mips[level-1].rgba;
    return out;
}
}
WorldScene::TextureRole WorldScene::texture_role(std::size_t slot) {
    return slot==unsigned(material::SurfaceSlot::base_color) || slot==unsigned(material::SurfaceSlot::emissive) ||
           slot==unsigned(material::SurfaceSlot::legacy_specular) ? TextureRole::color : TextureRole::data;
}
std::optional<WorldScene::TextureKey> WorldScene::texture_key(const Entry& entry,const session::Uuid& image,TextureRole role) const {
    if(entry.avatar_id==session::Uuid{}) return TextureKey{image,role};
    // An unbaked preview stands in for that slot's bake.
    if(entry.avatar_id==bake_preview_avatar_ && role==TextureRole::color)
        if(const auto slot=avatar::bake_slot(image);slot && bake_previews_[unsigned(*slot)]!=session::Uuid{}) return TextureKey{bake_previews_[unsigned(*slot)],role};
    const auto* textures=entry.avatar_appearance && entry.avatar_appearance->textures ? &*entry.avatar_appearance->textures : nullptr;
    const auto source=avatar::resolve_image(image,textures);
    if(source.kind==avatar::ImageKind::baked) return TextureKey{source.image,role,entry.avatar_id,source.slot};
    if(source.kind==avatar::ImageKind::asset) return TextureKey{source.image,role};
    return {};
}
void WorldScene::uncache(Resource& resource) {
    if(!resource.cached)return;
    mesh_cache_.erase(*resource.cached);resource.cached.reset();mesh_cache_bytes_-=resource.bytes;
}
void WorldScene::release(const std::string& key,bool retain_lod) {
    const auto found = resources_.find(key); if (found == resources_.end()) return;
    if (!found->second.references || --found->second.references == 0) {
        auto& resource=found->second;uncache(resource);
        // A staged replacement may share this upload with an object that was
        // just removed. Its pending owner keeps the copy alive until publication.
        if(const auto pending=pending_keys_.find(key);pending!=pending_keys_.end() && pending->second)return;
        if(retain_lod) {
            mesh_cache_.push_back(key);resource.cached=std::prev(mesh_cache_.end());mesh_cache_bytes_+=resource.bytes;
            return;
        }
        resource_bytes_ -= found->second.bytes; retiring_.push_back(found->second.handle); resources_.erase(found);
    }
}
void WorldScene::trim_mesh_cache(Renderer& renderer,bool all) {
    // Spare LODs yield to OS pressure; active geometry is never a cache victim.
    const auto budget=renderer.texture_budget_reported(),usage=renderer.texture_budget_usage();
    const auto reserve=budget/5;
    const auto other=usage>mesh_cache_bytes_ ? usage-mesh_cache_bytes_ : 0;
    const auto available=budget>reserve && budget-reserve>other ? budget-reserve-other : 0;
    const auto limit=all ? 0 : std::min(budget/16,available);
    while(!mesh_cache_.empty() && mesh_cache_bytes_>limit)release(mesh_cache_.front());
}
void WorldScene::release_textures(const Entry& entry, std::span<const TextureKey> keep) {
    for (const auto& key:entry.textures) {
        if (std::binary_search(keep.begin(),keep.end(),key)) continue;
        auto found=textures_.find(key); if (found==textures_.end()) continue;
        found->second.dependents.erase(entry.instance.id);
        discard_texture_if_unused(key);
    }
}
void WorldScene::linger_texture(const TextureKey& key,TextureResource& resource,std::chrono::steady_clock::time_point until) {
    // Out of the self tier, so that room pressure may still take it like any texture out of view.
    resource.lingering=true;resource.linger_until=until;resource.self=false;resource.visible=false;
    lingering_textures_.insert(key);
}
void WorldScene::sweep_lingering(std::chrono::steady_clock::time_point now) {
    if(lingering_textures_.empty() || now<linger_sweep_)return;
    linger_sweep_=now+std::chrono::seconds(1);
    for(auto it=lingering_textures_.begin();it!=lingering_textures_.end();) {
        const auto key=*it++;const auto found=textures_.find(key);
        if(found==textures_.end() || !found->second.lingering) {lingering_textures_.erase(key);continue;}
        auto& resource=found->second;
        if(!resource.dependents.empty() || !resource.sculpt_dependents.empty() || !resource.projector_dependents.empty()) {
            resource.lingering=false;lingering_textures_.erase(key);continue;
        }
        // Given up to room pressure, or its minute is over.
        if(resource.handle==no_texture || now>=resource.linger_until) discard_texture_if_unused(key,false);
    }
}
void WorldScene::discard_texture_if_unused(const TextureKey& key,bool linger) {
    const auto found=textures_.find(key); if (found==textures_.end() || !found->second.dependents.empty() ||
        !found->second.sculpt_dependents.empty() || !found->second.projector_dependents.empty()) return;
    if (linger && (found->second.self || found->second.lingering) && found->second.handle!=no_texture) {
        if (!found->second.lingering) linger_texture(key,found->second,std::chrono::steady_clock::now()+self_linger);
        return;
    }
    lingering_textures_.erase(key);
    if (found->second.queued) texture_work_.erase(found->second.work);
    if (found->second.downloading) texture_downloads_.erase(key);
    if (found->second.uploading) texture_uploads_.erase(key);
    if (found->second.handle!=no_texture) retiring_textures_.push_back(found->second.handle);
    if (found->second.pending_handle!=no_texture) retiring_textures_.push_back(found->second.pending_handle);
    textures_.erase(found);
}
bool WorldScene::sculpt_work(const TextureResource& resource) const {
    for (const auto id:resource.sculpt_dependents) {
        const auto found=sculpt_waits_.find(id);
        if (found!=sculpt_waits_.end() && !found->second.submitted && !found->second.failed) return true;
    }
    return false;
}
bool WorldScene::attach_sculpt(SceneId id) {
    const auto wait=sculpt_waits_.find(id); if (wait==sculpt_waits_.end() || wait->second.failed) return true;
    const TextureKey key{wait->second.asset,TextureRole::sculpt};
    auto resource=textures_.find(key);
    if (resource==textures_.end()) {
        if (textures_.size()>=texture_limit_) return false;
        resource=textures_.emplace(key,TextureResource{}).first;
    }
    resource->second.sculpt_dependents.insert(id); wait->second.attached=true;
    schedule_texture(key); return true;
}
void WorldScene::drop_sculpt(SceneId id,bool erase) {
    const auto found=sculpt_waits_.find(id); if (found==sculpt_waits_.end()) return;
    const TextureKey key{found->second.asset,TextureRole::sculpt};
    if (found->second.attached) {
        const auto resource=textures_.find(key);
        if (resource!=textures_.end()) resource->second.sculpt_dependents.erase(id);
    }
    sculpt_waiting_objects_.erase(id);
    if (erase) sculpt_waits_.erase(found); else { found->second.attached=false; found->second.failed=true; }
    discard_texture_if_unused(key);
}
bool WorldScene::attach_projector(SceneId id) {
    const auto light=lights_.find(id);
    if (light==lights_.end() || !light->second.projector ||
        std::none_of(light->second.projector->texture.begin(),light->second.projector->texture.end(),[](auto byte){return byte!=0;})) return true;
    const TextureKey key{light->second.projector->texture,TextureRole::color};
    auto resource=textures_.find(key);
    if (resource==textures_.end()) {
        if (textures_.size()>=texture_limit_) return false;
        resource=textures_.emplace(key,TextureResource{}).first;
        resource->second.variant=unsigned(texture::Sampling::srgb_mips);
    }
    resource->second.projector_dependents.insert(id); light->second.projector_attached=true;
    schedule_texture(key); return true;
}
void WorldScene::drop_projector(SceneId id) {
    const auto light=lights_.find(id); if (light==lights_.end()) return;
    projector_waiting_.erase(id);
    if (!light->second.projector_attached || !light->second.projector) return;
    const TextureKey key{light->second.projector->texture,TextureRole::color};
    const auto texture=textures_.find(key);
    if (texture!=textures_.end()) texture->second.projector_dependents.erase(id);
    light->second.projector_attached=false; discard_texture_if_unused(key);
}
void WorldScene::release_materials(const Entry& entry,std::span<const session::Uuid> keep) {
    for (const auto& id:entry.materials) {
        if (std::binary_search(keep.begin(),keep.end(),id)) continue;
        const auto found=materials_.find(id); if (found==materials_.end()) continue;
        found->second.dependents.erase(entry.instance.id);
        if (found->second.dependents.empty()) {
            if (found->second.queued) material_work_.erase(found->second.work);
            materials_.erase(found);
        }
    }
}
void WorldScene::release_legacy(const Entry& entry,std::span<const session::Uuid> keep) {
    for (const auto& id:entry.legacy_materials) {
        if (std::binary_search(keep.begin(),keep.end(),id)) continue;
        const auto found=legacy_materials_.find(id); if (found==legacy_materials_.end()) continue;
        found->second.dependents.erase(entry.instance.id);
        if (found->second.dependents.empty()) {
            if (found->second.queued) legacy_work_.erase(found->second.work);
            legacy_materials_.erase(found);
        }
    }
}
void WorldScene::worn_note(SceneId component,SceneId object) {
    if(object)worn_components_[object].push_back(component);
}
void WorldScene::worn_forget(SceneId component,SceneId object) {
    if(!object)return;
    const auto found=worn_components_.find(object);if(found==worn_components_.end())return;
    std::erase(found->second,component);
    if(found->second.empty())worn_components_.erase(found);
}
const Instance* WorldScene::worn_instance(SceneId object) const {
    const auto found=worn_components_.find(object);if(found==worn_components_.end())return nullptr;
    const Instance* best=nullptr;
    for(const auto component:found->second)if(const auto item=objects_.find(component);item!=objects_.end()) {
        const auto* instance=&item->second.instance;
        const auto rigged=[](const Instance& i){return i.skin && !i.flexible;};
        if(!best || (rigged(*best) && !rigged(*instance)))best=instance;
    }
    return best;
}
void WorldScene::clear(Camera& camera) {
    worn_components_.clear();flexing_.clear();damping_.clear();linkset_members_.clear();linksets_.reset();
    edit_.reset();created_.clear();
    streaming_.clear();
    pending_.clear();pending_keys_.clear();pending_cursor_={};
    avatar_content_.clear();avatar_groups_.clear();avatar_pending_resources_.clear();avatar_publication_=0;
    for (const auto& [region,land]:land_) for (const auto& [id,texture]:land.textures)
        if (texture.handle!=no_texture) retiring_textures_.push_back(texture.handle);
    land_.clear(); terrain_regions_.clear(); primary_region_=0;
    if (active_) {const auto range=camera.draw_distance;camera=offline_camera_;camera.draw_distance=range;}
    // A teleport or a new login: what the player's avatar showed is kept (see self_linger), the rest let go.
    for (const auto& [id,entry] : objects_) release(entry.key,lingering_mesh(entry));
    for (const auto& [id,entry] : terrain_) release(entry.key);
    for (auto it=resources_.begin();it!=resources_.end();) {
        if (it->second.cached) {++it;continue;}
        resource_bytes_-=it->second.bytes;retiring_.push_back(it->second.handle);it=resources_.erase(it);
    }
    const auto linger_until=std::chrono::steady_clock::now()+self_linger;
    for (auto it=textures_.begin();it!=textures_.end();) {
        auto& item=it->second;
        if(item.pending_handle!=no_texture) retiring_textures_.push_back(item.pending_handle);
        if((item.self || item.lingering) && item.handle!=no_texture) {
            // The request was the asset service's before the teleport; one is made again when it is used.
            item.dependents.clear();item.sculpt_dependents.clear();item.projector_dependents.clear();
            item.pending_handle=no_texture;item.request={};item.first_paint={};item.image.reset();item.retry={};
            item.queued=item.downloading=item.uploading=false;item.required_bytes=0;
            if(!item.lingering)linger_texture(it->first,item,linger_until);
            ++it;continue;
        }
        if (item.handle!=no_texture) retiring_textures_.push_back(item.handle);
        lingering_textures_.erase(it->first);it=textures_.erase(it);
    }
    bake_preview_held_={};bake_preview_since_={};
    texture_work_.clear(); texture_downloads_.clear(); texture_uploads_.clear(); texture_download_cursor_.reset(); texture_watch_.reset();
    texture_waiting_objects_.clear(); sculpt_waits_.clear(); sculpt_waiting_objects_.clear();
    lights_.clear(); projector_waiting_.clear(); projector_retry_cursor_=0; light_overflow_=0;
    materials_.clear(); material_work_.clear(); material_waiting_objects_.clear(); material_retry_cursor_=0;
    legacy_materials_.clear(); legacy_work_.clear(); legacy_waiting_objects_.clear(); legacy_retry_cursor_=0;
    objects_.clear();++object_topology_; terrain_.clear(); probes_.clear(); active_ = false; failed_ = false; texture_retry_cursor_=0; sculpt_retry_cursor_=0;
    next_visibility_={}; visibility_clock_=0; texture_evictions_=0; texture_step_downs_=0; visibility_scanning_=false;visibility_building_=visibility_listing_=false;visibility_input_={};visibility_result_.reset();visibility_demands_.clear();
    texture_detail_cap_=2048;texture_cap_changed_={};texture_cap_hold_=std::chrono::seconds(30);next_texture_trim_={};texture_pressed_=false;
}
void WorldScene::schedule_material(const session::Uuid& id) {
    const auto found=materials_.find(id);
    if (found==materials_.end() || found->second.queued || found->second.asset.state==material::State::ready) return;
    found->second.work=material_work_.insert(material_work_.end(),id); found->second.queued=true;
}
bool WorldScene::attach_material(const session::Uuid& id,SceneId object_id) {
    auto found=materials_.find(id);
    if (found==materials_.end()) {
        if (materials_.size()>=record_ceiling) return false;
        found=materials_.emplace(id,MaterialResource{}).first;
    }
    if(streaming_assets_ && !found->second.request) {
        found->second.request=streaming_assets_.request_material(id);
        found->second.dependencies=streaming_.watch(streaming_assets_,found->second.request,adaptive_ ? 128 : 2048);
    }
    if (found->second.dependents.insert(object_id).second) schedule_material(id);
    return true;
}
void WorldScene::schedule_legacy(const session::Uuid& id) {
    const auto found=legacy_materials_.find(id);
    if (found==legacy_materials_.end() || found->second.queued || found->second.asset.state==legacy::State::ready) return;
    found->second.work=legacy_work_.insert(legacy_work_.end(),id); found->second.queued=true;
}
bool WorldScene::attach_legacy(const session::Uuid& id,SceneId object_id) {
    auto found=legacy_materials_.find(id);
    if (found==legacy_materials_.end()) {
        if (legacy_materials_.size()>=record_ceiling) return false;
        found=legacy_materials_.emplace(id,LegacyResource{}).first;
    }
    const auto object=objects_.find(object_id);
    auto region=object==objects_.end() ? 0 : object->second.region;
    // What the player's avatar wears across a teleport stands in a region of the world's own until the region arrived
    // in sends it (World::carry_in). No simulator answers for that one: asked there, the material never came, and
    // the request stayed with it after the attachment was sent again (2026-12-09). Ask the agent's region.
    if(region==world::World::carried_region) region=0;
    // The same material on an object in another region, when the request made for the first got nothing: that
    // region did not have it, had no capability to ask, or the request was the asset service's before a reset.
    const auto status=found->second.asset.status();
    const bool elsewhere=found->second.request && region!=found->second.region &&
        (status.failure==streaming::Failure::not_found || status.failure==streaming::Failure::unavailable || status.phase==streaming::Phase::cancelled);
    if(streaming_assets_ && (!found->second.request || elsewhere)) {
        found->second.request=streaming_assets_.request_legacy(id,region);found->second.region=region;
        found->second.dependencies=streaming_.watch(streaming_assets_,found->second.request,adaptive_ ? 128 : 2048);
        if(elsewhere) {found->second.asset={};found->second.retry={};schedule_legacy(id);}
    }
    if (found->second.dependents.insert(object_id).second) schedule_legacy(id);
    return true;
}
void WorldScene::refresh_textures(SceneId object_id,const streaming::AssetClient& assets) {
    const auto object=objects_.find(object_id); if (object==objects_.end()) return;
    auto& entry=object->second; std::vector<TextureKey> next;
    const auto append=[&](const session::Uuid& id,TextureRole role) {if(auto key=texture_key(entry,id,role)) next.push_back(*key);};
    for (const auto& id:entry.surface_textures) append(id,TextureRole::color);
    if (assets && entry.projector && std::any_of(entry.projector->texture.begin(),entry.projector->texture.end(),[](auto b){return b!=0;}))
        next.push_back({entry.projector->texture,TextureRole::color});
    if (assets) for (const auto& face:entry.overrides) for (std::size_t slot=0;slot<face.value.textures.size();++slot) {
        const auto& texture=face.value.textures[slot];
        if (texture && *texture) append(**texture,texture_role(slot));
    }
    if (assets) for (const auto& id:entry.materials) {
        const auto found=materials_.find(id);
        if (found==materials_.end() || found->second.asset.state!=material::State::ready || !found->second.asset.value) continue;
        const auto& textures=found->second.asset.value->textures;
        for (std::size_t slot=0;slot<textures.size();++slot)
            if (textures[slot].image) append(*textures[slot].image,texture_role(slot));
    }
    if (assets) for (const auto& id:entry.legacy_materials) {
        const auto found=legacy_materials_.find(id);
        if (found==legacy_materials_.end() || found->second.asset.state!=legacy::State::ready || !found->second.asset.value) continue;
        const auto& material=*found->second.asset.value;
        if (material.normal.image) append(*material.normal.image,TextureRole::data);
        if (material.specular.image) append(*material.specular.image,TextureRole::color);
    }
    std::sort(next.begin(),next.end()); next.erase(std::unique(next.begin(),next.end()),next.end());
    release_textures(entry,next); texture_waiting_objects_.erase(object_id);
    entry.textures=std::move(next);
    for (const auto& key:entry.textures) if (!attach_texture(key,object_id)) texture_waiting_objects_.insert(object_id);
    refresh_surfaces(object_id);
}
void WorldScene::refresh_surfaces(SceneId object_id) {
    const auto object=objects_.find(object_id); if (object==objects_.end()) return;
    auto& entry=object->second; const auto resource=resources_.find(entry.key); if (resource==resources_.end()) return;
    entry.surfaces.clear(); entry.surfaces.reserve(resource->second.sections);
    const world::TextureFace default_face;
    for (std::size_t index=0;index<resource->second.sections;++index) {
        const auto& face=entry.appearance ? entry.appearance->face(index) : default_face;
        const auto pbr_face=std::find_if(entry.pbr_faces.begin(),entry.pbr_faces.end(),[&](const auto& item){return item.face==index;});
        const bool requested=pbr_face!=entry.pbr_faces.end() &&
            std::any_of(pbr_face->material.begin(),pbr_face->material.end(),[](auto b){return b!=0;});
        const material::Pbr* pbr=nullptr;
        if (requested) {
            const auto value=materials_.find(pbr_face->material);
            if (value!=materials_.end() && value->second.asset.state==material::State::ready) pbr=value->second.asset.value.get();
        }
        const auto override=std::find_if(entry.overrides.begin(),entry.overrides.end(),[&](const auto& item){return item.face==index;});
        const legacy::Material* legacy_value=nullptr;
        const auto legacy_item=legacy_materials_.find(face.material);
        if (legacy_item!=legacy_materials_.end() && legacy_item->second.asset.state==legacy::State::ready)
            legacy_value=legacy_item->second.asset.value.get();
        entry.surfaces.push_back(material::resolve_surface(face,requested,pbr,
            override==entry.overrides.end() ? nullptr : &override->value,legacy_value));
    }
    // Resolve once per appearance change, not once per face during every visibility scan.
    entry.texture_uses.clear(); entry.texture_uses.reserve(entry.textures.size());
    entry.streaming_uses.reset();
    for (const auto& key:entry.textures) {
        const bool projector=entry.projector && key.role==TextureRole::color && key.id==entry.projector->texture;
        entry.texture_uses.push_back({key,0,!projector || std::binary_search(entry.surface_textures.begin(),entry.surface_textures.end(),key.id)});
    }
    for (const auto& surface:entry.surfaces) for (std::size_t slot=0;slot<surface.textures.size();++slot) {
        const auto& source=surface.textures[slot]; if (!source.image) continue;
        const auto key=texture_key(entry,*source.image,texture_role(slot)); if (!key) continue;
        auto use=std::lower_bound(entry.texture_uses.begin(),entry.texture_uses.end(),*key,[](const auto& a,const auto& b){return a.key<b;});
        if (use==entry.texture_uses.end() || use->key!=*key) continue;
        use->surface=true;
        // The least-repeated axis of the least-repeated face needs the most resolution.
        const auto repeat=std::max(1/16.f,std::min(std::abs(source.transform.scale[0]),std::abs(source.transform.scale[1])));
        use->repeat=use->repeat>0 ? std::min(use->repeat,repeat) : repeat;
    }
    bind_surfaces(object_id);
}
void WorldScene::bind_surfaces(SceneId object_id) {
    const auto object=objects_.find(object_id); if (object==objects_.end()) return;
    auto& entry=object->second;
    bool changed=entry.instance.faces.size()<entry.surfaces.size();
    if (entry.instance.faces.size()<entry.surfaces.size()) {entry.instance.faces.resize(entry.surfaces.size());animate_faces(entry);}
    // Skin: a face showing a bake painted on the body; every other face of a mesh that shows one,
    // such as a mesh head's lip, eyeshadow or brow layer, except one showing another bake (eyes,
    // hair, skirt); and a layer found lying over the head's skin on a mesh of its own.
    const bool worn=entry.avatar_id!=session::Uuid{} && !entry.instance.hud;
    const auto bake=[&](const material::Surface& surface)->std::optional<avatar::BakeSlot> {
        const auto& image=surface.textures[unsigned(material::SurfaceSlot::base_color)].image;
        return image ? avatar::bake_slot(*image) : std::nullopt;
    };
    const bool skin_mesh=worn && std::any_of(entry.surfaces.begin(),entry.surfaces.end(),[&](const auto& surface) {
        const auto slot=bake(surface);return slot && avatar::skin_bake(*slot);
    });
    bool hair=false;
    for (std::size_t face=0;face<entry.surfaces.size();++face) {
        const auto& source=entry.surfaces[face];
        std::array<std::uint64_t,unsigned(material::SurfaceSlot::count)> handles;
        handles.fill(material::unbound_texture);
        const TextureResource* base_texture=nullptr;
        for (std::size_t slot=0;slot<handles.size();++slot) {
            if (!source.textures[slot].image) continue;
            const auto key=texture_key(entry,*source.textures[slot].image,texture_role(slot)); if(!key) continue;
            const auto texture=textures_.find(*key);
            if (texture!=textures_.end()) {
                handles[slot]=texture->second.handle;
                if (slot==std::size_t(material::SurfaceSlot::base_color)) base_texture=&texture->second;
            }
        }
        auto bound=material::bind_surface(source,handles);
        if(worn) {
            if(const auto slot=bake(source))bound.skin=avatar::skin_bake(*slot);
            else if(skin_mesh)bound.skin=bound.skin_mesh=true;
            if(face<32 && (entry.skin_layers>>face&1))bound.skin=bound.skin_layer=true;
        }
        // A resource reports opaque until its image arrives, as the automatic mode always has.
        material::apply_texture_alpha(bound,base_texture && !base_texture->opaque,base_texture && base_texture->mask);
        // Hair: a face showing the hair bake, or one with an alpha textured base map, blended or cut out, on something worn
        // on the head (SceneChange::hair_part) that is not skin: hair cards, lashes, brows, fur. Its strands run down its
        // base map unless the map varies less across than down (texture::strands_across).
        if(worn && !bound.skin) {
            const auto slot=bake(source);
            const bool cards=base_texture && !base_texture->opaque && bound.alpha!=material::SurfaceAlpha::opaque && bound.alpha!=material::SurfaceAlpha::emissive;
            bound.hair=slot ? *slot==avatar::BakeSlot::hair : entry.hair_part && cards;
            bound.hair_across=bound.hair && base_texture && base_texture->strands_across;
            hair|=bound.hair;
        }
        auto& destination=entry.instance.faces[face].surface;
        if (!destination || *destination!=bound) {
            changed=true;
            destination=std::make_shared<const material::BoundSurface>(std::move(bound));
            if (!avatar_scene_id(object_id)) ++static_scene_revision_;
        }
        const auto& base=source.textures[unsigned(material::SurfaceSlot::base_color)].image;
        auto& face_material=entry.instance.faces[face];
        const auto old_hidden=face_material.hidden,old_blend=face_material.alpha_blend,old_invisible=face_material.invisible;
        const auto old_class=face_material.blend_class;
        face_material.blend_class=std::uint8_t(unsigned(source.base_color[3]<.999f)|unsigned(source.glow>0)<<1|
            unsigned(worn || entry.avatar_id!=session::Uuid{})<<2|unsigned(!base_texture || base_texture->opaque || base_texture->mask)<<3|
            unsigned(source.model==material::SurfaceModel::pbr)<<4);
        changed|=old_class!=face_material.blend_class;
        face_material.hidden=false;
        // Alpha-cut body sections and unused layers: nothing to draw, sort or shade. So is a face too faint to show
        // (material::clear_alpha), glowing or not: a blended face's glow goes only where its fragments are kept.
        face_material.invisible=source.base_color[3]<material::clear_alpha &&
            (source.model==material::SurfaceModel::legacy || (source.model==material::SurfaceModel::pbr && source.alpha==material::SurfaceAlpha::blend));
        if(entry.avatar_id!=session::Uuid{} && base) {
            const auto* textures=entry.avatar_appearance && entry.avatar_appearance->textures ? &*entry.avatar_appearance->textures : nullptr;
            const auto image=avatar::resolve_image(*base,textures);
            face_material.hidden=image.kind==avatar::ImageKind::invisible || (avatar::bake_slot(*base) && image.kind==avatar::ImageKind::absent);
            if(auto key=texture_key(entry,*base,TextureRole::color)) {
                const auto texture=textures_.find(*key);
                if(texture!=textures_.end()) face_material.alpha_blend=face_material.color.w<.999f || !texture->second.opaque;
            }
        }
        changed|=old_hidden!=face_material.hidden || old_blend!=face_material.alpha_blend || old_invisible!=face_material.invisible;
    }
    entry.instance.hair=hair;
    if(changed)++entry.instance.content_revision;
}
void WorldScene::schedule_texture(const TextureKey& key) {
    const auto found=textures_.find(key);
    if (found==textures_.end() || found->second.queued) return;
    if (found->second.downloading) {texture_downloads_.erase(key);found->second.downloading=false;}
    if (found->second.uploading) {texture_uploads_.erase(key);found->second.uploading=false;}
    const bool sculpt=sculpt_work(found->second);
    const bool upgrade=found->second.handle!=no_texture && found->second.requested_variant==found->second.variant &&
        found->second.detail>found->second.requested_detail;
    if (!sculpt && ((found->second.handle!=no_texture && !found->second.refining && found->second.pending_handle==no_texture && !upgrade) ||
        (found->second.dependents.empty() && found->second.projector_dependents.empty()) ||
        (found->second.evicted && !found->second.visible))) return;
    // The player's avatar/HUD go ahead of scene work in the per-frame budget.
    found->second.work=texture_work_.insert(found->second.self ? texture_work_.begin() : texture_work_.end(),key); found->second.queued=true;
}
void WorldScene::park_texture(const TextureKey& key,bool upload) {
    const auto found=textures_.find(key);
    if (found==textures_.end() || found->second.queued) return;
    auto& resource=found->second;
    if (upload) {resource.uploading=true;texture_uploads_.insert(key);}
    else {resource.downloading=true;texture_downloads_.insert(key);}
}
void WorldScene::poll_texture_completions(const streaming::AssetClient& assets,Renderer& renderer) {
    const auto recheck_all=[&] {
        const auto keys=std::move(texture_downloads_);texture_downloads_.clear();
        for (const auto& key:keys) if (const auto found=textures_.find(key);found!=textures_.end()) {found->second.downloading=false;schedule_texture(key);}
    };
    if (assets && (!texture_watch_ || !texture_watch_client_.same_runtime(assets))) {
        texture_watch_=assets.watch_textures({});texture_watch_client_=assets;
        // Hints published before this watch existed are lost; recheck everything once.
        if (texture_watch_) recheck_all();
    }
    if (texture_watch_) {
        auto changes=texture_watch_->poll();
        if (changes.overflow) recheck_all();
        else for (const auto& id:changes.ids) {
            TextureKey first; first.id=id;
            for (auto it=texture_downloads_.lower_bound(first);it!=texture_downloads_.end() && it->id==id;) {
                const auto key=*it++;schedule_texture(key);
            }
        }
    }
    // Safety net for a missing watch or a lost hint: a slow round-robin recheck.
    const auto sweep=std::min<std::size_t>(texture_watch_ ? 4 : 64,texture_downloads_.size());
    for (std::size_t i=0;i<sweep && !texture_downloads_.empty();++i) {
        auto next=texture_download_cursor_ ? texture_downloads_.upper_bound(*texture_download_cursor_) : texture_downloads_.begin();
        if (next==texture_downloads_.end()) next=texture_downloads_.begin();
        const auto key=*next;texture_download_cursor_=key;schedule_texture(key);
    }
    // Copy fences are cheap atomics; check every pending upload each frame.
    for (auto it=texture_uploads_.begin();it!=texture_uploads_.end();) {
        const auto key=*it++;const auto found=textures_.find(key);
        if (found==textures_.end() || found->second.pending_handle==no_texture || renderer.texture_ready(found->second.pending_handle)) schedule_texture(key);
    }
}
bool WorldScene::attach_texture(const TextureKey& key,SceneId object_id) {
    auto found=textures_.find(key);
    if (found==textures_.end()) {
        if (textures_.size()>=texture_limit_) return false;
        found=textures_.emplace(key,TextureResource{}).first;
        found->second.variant=unsigned(key.role==TextureRole::color ? texture::Sampling::srgb_mips : texture::Sampling::linear_mips);
        // New textures start with a preview and join the next scheduled scan.
        // Resetting the deadline here made continuous arrivals rescan every frame.
        if(adaptive_)found->second.detail=128;
    }
    const bool inserted=found->second.dependents.insert(object_id).second;
    if(found->second.lingering) {found->second.lingering=false;lingering_textures_.erase(key);}
    const auto entry=objects_.find(object_id);
    if(inserted && entry!=objects_.end())entry->second.streaming_uses.reset();
    // The player's avatar/HUD skip the 128-pixel start and the first visibility
    // scan: request full resolution in the self tier right away.
    bool promoted=false;
    if(entry!=objects_.end() && entry->second.instance.avatar_self) {
        auto& resource=found->second;
        promoted=!resource.self || resource.detail<2048;
        resource.self=true;resource.visible=true;resource.evicted=false;
        resource.priority=streaming::self_priority;resource.detail=2048;
        if(resource.request)resource.request.set_priority(streaming::self_priority);
    }
    if (found->second.handle!=no_texture) bind_texture_to(object_id,key,found->second);
    if ((found->second.handle==no_texture && inserted) || promoted) schedule_texture(key);
    return true;
}
void WorldScene::bind_texture_to(SceneId object_id,const TextureKey& key,const TextureResource& texture) {
    const auto object=objects_.find(object_id); if (object==objects_.end()) return;
    auto& entry=object->second;
    for (std::size_t face=0;key.role==TextureRole::color && face<entry.face_textures.size();++face)
        if (texture_key(entry,entry.face_textures[face],TextureRole::color)==key) {
        auto& material=entry.instance.faces[face];
        const bool blend=material.color.w<.999f || !texture.opaque;
        if(material.texture!=texture.handle || material.alpha_blend!=blend)++entry.instance.content_revision;
        material.texture=texture.handle;material.alpha_blend=blend;
    }
    bind_surfaces(object_id);
}
void WorldScene::bind_texture(const TextureKey& key, const TextureResource& texture) {
    for (const auto object_id:texture.dependents) bind_texture_to(object_id,key,texture);
}
void WorldScene::update_texture_visibility(Renderer& renderer,const Camera& camera,std::chrono::steady_clock::time_point now) {
    // A millisecond of this a frame: taking a result in (9,000 textures, 2 to 5 ms at once), listing the
    // textures for the next scan (4 ms) and then its objects (below), each from where the frame before stopped.
    const auto slice_started=std::chrono::steady_clock::now();unsigned taken=0;
    const auto spent=[&] {return (++taken&127)==0 && std::chrono::steady_clock::now()-slice_started>=std::chrono::microseconds(1000);};
    if(!visibility_result_)if(auto completed=streaming_.poll();completed && completed->epoch==epoch_) {
        visibility_result_=std::move(completed);visibility_adopt_cursor_.reset();
        visibility_demands_.clear();visibility_demands_.reserve(visibility_result_->textures.size());
        for(auto& demand:visibility_result_->textures)visibility_demands_.emplace(demand.serial,&demand);
        ++visibility_clock_;
    }
    if(visibility_result_) {
        // What trim_textures calls room. A texture given up out of view came back as soon as it fit in whatever
        // was free, so a full budget stayed full to the last 64 KiB and the next texture in view to want room
        // had the one just decoded and uploaded again given up for it (2026-12-06). It comes back to room, or to view.
        const auto spare=std::max<std::uint64_t>(renderer.texture_budget()/16,256ull<<20);
        for(auto it=visibility_adopt_cursor_ ? textures_.upper_bound(*visibility_adopt_cursor_) : textures_.begin();it!=textures_.end();++it) {
            if(spent())return;
            auto& [key,resource]=*it;visibility_adopt_cursor_=key;
            const auto found=visibility_demands_.find(resource.serial);if(found==visibility_demands_.end())continue;
            const auto& demand=*found->second;
            // A newer main-thread request makes this result stale, except that a
            // higher resolution is never stale: adopt it instead of waiting a scan.
            const bool current=demand.revision==resource.request_revision;
            const bool upgrade=demand.request && demand.requested>resource.requested_detail;
            if(!current && !upgrade)continue;
            // A scan built before a self attachment must not demote it; clearing is
            // rare, so confirm it against the current dependents.
            if(current && resource.self!=demand.self)
                resource.self=demand.self || std::any_of(resource.dependents.begin(),resource.dependents.end(),[&](SceneId id) {
                    const auto object=objects_.find(id);return object!=objects_.end() && object->second.instance.avatar_self;
                });
            resource.visible=demand.visible || resource.self;
            resource.priority=resource.self ? streaming::self_priority : demand.priority;
            if(resource.visible)resource.last_visible=visibility_clock_;
            resource.detail=resource.self ? std::max(demand.dimension,2048u) : demand.dimension;
            // Never adopt a scan request below a self texture's resolution: the two
            // requests would replace each other on the GPU every scan.
            if(resource.pending_handle==no_texture && demand.request && unsigned(demand.sampling)==resource.variant &&
               (!resource.self || demand.requested>=resource.detail) &&
               (demand.requested!=resource.requested_detail || !resource.request) &&
               (!resource.stepped || (resource.visible && renderer.can_admit_texture(spare)))) {
                resource.stepped=false;
                // First paint. Nothing of this texture is shown and a large image is now asked for in place of
                // the 128-pixel one asked for when the texture arrived. That one was cancelled, or its image
                // never looked at, and the texture stayed blank until the large one was fetched, decoded and
                // compressed. It is kept on its way (or asked for) beside the large one and shown first, as a
                // download's preview is (update). It goes a step ahead of the large images, as a world mesh
                // does: it is 32 KiB, and where the fetch workers are what limits loading (a crowded venue:
                // thousands queued for minutes, 2026-11-23) a large image of the same standing was fetched
                // right behind it, and the small one showed little sooner.
                const auto first_priority=std::min(streaming::max_scene_priority,demand.priority+10);
                if(adaptive_ && !resource.self && !resource.first_paint && resource.handle==no_texture && demand.requested>=512) {
                    if(resource.request && resource.requested_variant==resource.variant && resource.requested_detail<=128)
                        resource.first_paint=std::move(resource.request);
                    else if(streaming_assets_) {
                        const streaming::TextureDemand first{first_priority,128,texture::Sampling(resource.variant)};
                        resource.first_paint=key.bake ? streaming_assets_.request_baked_texture(key.avatar,key.id,*key.bake,first) : streaming_assets_.request_texture(key.id,first);
                    }
                }
                if(resource.first_paint)resource.first_paint.set_priority(first_priority);
                ++resource.request_revision;
                resource.request=demand.request;resource.requested_detail=demand.requested;
                resource.requested_variant=resource.variant;resource.requested_at=now;
                resource.image.reset();resource.required_bytes=0;resource.refining=true;
                schedule_texture(key);
            }
            if(resource.evicted && (resource.visible || (resource.required_bytes && now>=resource.retry && renderer.can_admit_texture(resource.required_bytes+spare)))) {
                resource.evicted=false;schedule_texture(key);
            }
            ++texture_visibility_textures_;
        }
        // The requests in it that were not adopted are let go on the scan's thread, not in this frame (retire).
        streaming_.retire(std::move(*visibility_result_));
        visibility_result_.reset();visibility_demands_.clear();visibility_scanning_=false;
    }
    // The scan's input is every texture and every object that uses one: 23,000 objects in a crowd, and built in
    // one frame it was 6 to 13 ms of the application thread four times a second (2026-11-23). The objects are
    // taken a millisecond at a time, in the order of their ids, and the scan starts when the last is in.
    if(!visibility_building_) {
        if(!visibility_listing_) {
            if(now<next_visibility_)return;
            next_visibility_=now+std::chrono::milliseconds(250);
            if(textures_.empty()) {visibility_scanning_=false;return;}
            visibility_input_={};visibility_listing_=true;visibility_list_cursor_.reset();
            auto& input=visibility_input_;
            input.client=streaming_assets_;input.epoch=epoch_;input.adaptive=adaptive_;input.detail_cap=texture_detail_cap_;
            input.camera={camera.position.x,camera.position.y,camera.position.z};input.yaw=camera.yaw;input.pitch=camera.pitch;
            input.draw_distance=camera.draw_distance;
            input.width=renderer.width();input.height=renderer.height();input.textures.reserve(textures_.size());input.objects.reserve(objects_.size()+lights_.size());
            visibility_occluded_=renderer.occluded_objects();
        }
        auto& input=visibility_input_;
        // Room to grow into, as the adoption above has it.
        const bool spare_room=renderer.can_admit_texture(std::max<std::uint64_t>(renderer.texture_budget()/16,256ull<<20));
        for(auto it=visibility_list_cursor_ ? textures_.upper_bound(*visibility_list_cursor_) : textures_.begin();it!=textures_.end();++it) {
            if(spent())return;
            auto& [key,resource]=*it;visibility_list_cursor_=key;
            if(!resource.serial)resource.serial=++texture_serial_;
            // A local file is never fetched: streaming would ask the asset service for an id only this viewer knows.
            if(!key.bake && local_images_.contains(key.id))continue;
            const bool sculpt=sculpt_work(resource);
            // Stepped down for room, or shown at its floor: it grows in view and into room to spare, and the adoption
            // above takes nothing larger for it until then. Left enabled, the scan asked for its larger image on every
            // pass all the same, and the request was let go unadopted with the result: at a full budget 1,200 textures
            // in view were read from the disk cache again and again, 950 a second, the decoders busy without end and
            // what had really to load waiting behind them (2026-12-13).
            const bool blocked=!sculpt && !resource.self && ((resource.residency_full && resource.required_bytes && !renderer.can_admit_texture(resource.required_bytes)) ||
                (resource.stepped && !(resource.visible && spare_room)));
            const bool retain=resource.handle!=no_texture || resource.pending_handle!=no_texture ||
                (resource.request && resource.status.phase==streaming::Phase::pending && !resource.evicted);
            // What is asked for is not asked for again smaller, or every zoom out and in would decode twice.
            // But a larger image that waits for room it is not given kept its request and the texture its
            // small image for as long as the budget stayed full, whatever the cap came down to: there the
            // floor is what is resident, and the scan may ask for less than was asked (it does so even
            // while blocked, see SceneStreaming::evaluate).
            const auto floor=blocked ? resource.resident_dimension : resource.requested_detail;
            input.textures.push_back({resource.serial,key.id,key.avatar,key.bake,texture::Sampling(sculpt ? 0 : resource.variant),
                resource.requested_variant==resource.variant ? resource.requested_detail : 0,sculpt,!blocked,
                resource.requested_variant==resource.variant ? resource.request : texture::Assets::Handle{},
                retain && resource.requested_variant==resource.variant ? floor : 0,resource.request_revision});
        }
        visibility_listing_=false;visibility_building_=true;visibility_cursor_.reset();
    }
    auto& input=visibility_input_;
    for(auto it=visibility_cursor_ ? objects_.upper_bound(*visibility_cursor_) : objects_.begin();it!=objects_.end();++it) {
        if(spent())return;
        auto& entry=it->second;visibility_cursor_=it->first;
        if(entry.texture_uses.empty())continue;
        const auto bounds=renderer.streaming_bounds(entry.instance);
        streaming::SceneStreaming::Object object;
        object.center={bounds.center.x,bounds.center.y,bounds.center.z};object.radius=bounds.radius;object.texture_span=bounds.texture_span;
        object.force_visible=entry.instance.hud || entry.instance.animated || !bounds.known;
        object.full_detail=entry.instance.hud || !bounds.known;object.avatar=entry.avatar_id!=session::Uuid{};
        object.self=entry.instance.avatar_self;if(object.self)object.force_visible=true;
        // Avatars are left in view: their textures are few and large, and one stepping out of a doorway
        // should not have to grow them back.
        object.occluded=!object.avatar && std::binary_search(visibility_occluded_.begin(),visibility_occluded_.end(),it->first);
        if(!entry.streaming_uses) {
            auto uses=std::make_shared<std::vector<streaming::SceneStreaming::Use>>();uses->reserve(entry.texture_uses.size());
            // A texture that arrived after this input's textures were listed has no serial yet.
            for(const auto& use:entry.texture_uses)if(const auto found=textures_.find(use.key);found!=textures_.end()) {
                if(!found->second.serial)found->second.serial=++texture_serial_;
                uses->push_back({found->second.serial,use.repeat,use.surface});
            }
            entry.streaming_uses=std::move(uses);
        }
        object.uses=entry.streaming_uses;
        input.objects.push_back(std::move(object));++texture_visibility_objects_;
    }
    for(const auto& [id,light]:lights_) {
        if(!light.projector || !light.projector_attached || light.light.radius<=0 || light.light.color[3]==0 ||
           !(light.light.color[0] || light.light.color[1] || light.light.color[2]))continue;
        const auto found=textures_.find({light.projector->texture,TextureRole::color});if(found==textures_.end())continue;
        const auto& p=light.pose.position;streaming::SceneStreaming::Object object;
        object.center={p[0],p[2],-p[1]};object.radius=std::clamp(light.light.radius,0.f,20.f);object.projector=true;
        object.uses=std::make_shared<const std::vector<streaming::SceneStreaming::Use>>(std::initializer_list<streaming::SceneStreaming::Use>{{found->second.serial}});
        input.objects.push_back(std::move(object));++texture_visibility_lights_;
    }
    streaming_.submit(std::move(input));visibility_input_={};visibility_building_=false;visibility_scanning_=true;
}
void WorldScene::set_local_textures(std::span<const LocalImage> images) {
    for(const auto& image:images) {
        auto& held=local_images_[image.id];
        if(held.image && held.revision==image.revision)continue;
        held=image;
        // Faces already showing it take the new picture: each texture made from it uploads again.
        for(auto& [key,resource]:textures_)if(!key.bake && key.id==image.id) {
            ++resource.request_revision;resource.image.reset();resource.required_bytes=0;resource.refining=true;resource.retry={};
            schedule_texture(key);
        }
    }
}
void WorldScene::set_bake_previews(const session::Uuid& avatar,const std::array<session::Uuid,11>& images) {
    if(avatar!=bake_preview_avatar_) {
        // Another avatar (a new login): nothing of the old one's is shown any more.
        bake_preview_avatar_=avatar;bake_previews_={};
    }
    bake_previews_wanted_=images;
}
void WorldScene::advance_bake_previews(const streaming::AssetClient& assets) {
    if(bake_previews_wanted_==bake_previews_)return;
    constexpr SceneId holder=UINT64_MAX; // depends on a texture without being an object
    const auto now=std::chrono::steady_clock::now();
    const auto drop=[&](std::optional<TextureKey>& held) {
        if(!held)return;
        if(const auto found=textures_.find(*held);found!=textures_.end()){found->second.dependents.erase(holder);discard_texture_if_unused(*held);}
        held.reset();
    };
    // The avatar's server bakes, for a slot going back to its bake.
    const world::TextureEntry* bakes=nullptr;
    for(unsigned slot=0;slot<11 && !bakes;++slot)if(bake_previews_wanted_[slot]!=bake_previews_[slot] && bake_previews_wanted_[slot]==session::Uuid{}) {
        for(const auto& [id,entry]:objects_)if(entry.avatar_id==bake_preview_avatar_ && entry.avatar_appearance && entry.avatar_appearance->textures) {bakes=&*entry.avatar_appearance->textures;break;}
        break;
    }
    bool switched=false;
    for(unsigned slot=0;slot<11;++slot) {
        if(bake_previews_wanted_[slot]==bake_previews_[slot])continue;
        std::optional<TextureKey> target;
        if(bake_previews_wanted_[slot]!=session::Uuid{})target=TextureKey{bake_previews_wanted_[slot],TextureRole::color};
        else if(const auto source=avatar::baked_image(bakes,avatar::BakeSlot(slot));source.kind==avatar::ImageKind::baked)
            target=TextureKey{source.image,TextureRole::color,bake_preview_avatar_,source.slot};
        auto& held=bake_preview_held_[slot];auto& since=bake_preview_since_[slot];
        if(since==std::chrono::steady_clock::time_point{})since=now;
        bool ready=!target || now-since>std::chrono::seconds(10);
        if(!ready) {
            if(!held || *held!=*target) {
                drop(held);
                if(attach_texture(*target,holder)) {
                    held=target;auto& resource=textures_.find(*target)->second;
                    resource.self=true;resource.visible=true;resource.evicted=false;resource.priority=streaming::self_priority;resource.detail=2048;
                    schedule_texture(*target);
                } else ready=true;
            }
            if(held){const auto found=textures_.find(*held);ready=found==textures_.end() || found->second.handle!=no_texture;}
        }
        if(!ready)continue;
        bake_previews_[slot]=bake_previews_wanted_[slot];since={};switched=true;
    }
    if(!switched)return;
    std::vector<SceneId> own;
    for(const auto& [id,entry]:objects_)if(entry.avatar_id==bake_preview_avatar_)own.push_back(id);
    for(const auto id:own)refresh_textures(id,assets);
    // The avatar's own parts hold the textures now.
    for(unsigned slot=0;slot<11;++slot)if(bake_previews_wanted_[slot]==bake_previews_[slot])drop(bake_preview_held_[slot]);
}
void WorldScene::trim_textures(Renderer& renderer,std::chrono::steady_clock::time_point now) {
    bool pressed=texture_pressed_; // a texture in view was given up, or could not be given room (as the last pass found)
    // With room for any one texture and a slot free, nothing is given up: the walks below find what waits for room and
    // what to give up, every texture each, and ran on every frame (7.6% of the application thread at a furniture store,
    // 2026-11-28). What follows them, the cap coming back up, still runs.
    const auto live_bytes=renderer.live_texture_allocation_bytes(),budget_bytes=renderer.texture_budget();
    const bool room=live_bytes<=budget_bytes && budget_bytes-live_bytes>=std::max<std::uint64_t>(budget_bytes/16,256ull<<20) &&
        renderer.live_texture_count()+1<renderer.texture_capacity();
    // At a full budget the walks still ran on every frame, and the second of them once for each texture given
    // up, sixteen a frame (11% of the application thread in a crowd, 2026-12-06). A pass that gives nothing up
    // is not made again for a tenth of a second, and what may be given up is listed once a pass.
    if (room) pressed=texture_pressed_=false;
    else if (now>=next_texture_trim_) {
    pressed=false;unsigned given=0;
    std::uint64_t needed=0,self_needed=0,stepping=0;bool waiting=false;
    for (const auto& [id,resource]:textures_) {
        if (resource.pending_handle!=no_texture) stepping+=resource.stepping_bytes;
        // In view below what is wanted of it, stepped there for room or shown at its floor. It asks for nothing
        // until there is room to spare, so it counted for nothing here: nothing out of view was given up for it
        // and it pressed nothing. With a scene's worth in view over the budget, what came last stayed at 64
        // pixels beside textures holding 2048 (1,187 of 17,600 in view, avatars among them, 2026-12-13).
        waiting|=resource.visible && resource.stepped && !resource.self && resource.handle!=no_texture && resource.pending_handle==no_texture &&
            resource.resident_dimension<std::min(resource.detail,texture_detail_cap_);
        // A texture in view that holds a small image and waits for room for a larger one needs room as
        // much as one that holds none. Left out, it gave up nothing out of view and pressed nothing, so
        // the cap stayed up and it stayed small until the budget happened to empty (2026-11-15).
        if (!resource.visible || !resource.residency_full || !resource.required_bytes ||
            resource.required_bytes>renderer.texture_budget()) continue;
        auto& target=resource.self ? self_needed : needed;
        if (!target || resource.required_bytes<target) target=resource.required_bytes;
    }
    // The player's avatar/HUD may displace visible scene textures; others only invisible ones.
    if (self_needed) needed=self_needed;
    // What waits in view wants the room it may grow into (update_texture_visibility).
    else if (waiting) needed=std::max(needed,std::max<std::uint64_t>(budget_bytes/16,256ull<<20));
    // The cap holds for what is resident in view as well as for what is asked for: once it has come down, an image
    // above it is stepped to it, the least important first and only while room is needed. The old viewer's bias
    // takes a level off everything in view alike; here the cap fell and the images that had filled the budget
    // kept their size, so it made room for nothing.
    const auto above_cap=[cap=texture_detail_cap_](const TextureResource& resource) {
        return resource.visible && resource.resident_dimension>cap && resource.pending_handle==no_texture && !resource.refining;
    };
    // Out of view first, then in view above the cap, then the least important in view, then the longest out of
    // view, then the map's order.
    std::vector<std::map<TextureKey,TextureResource>::iterator> candidates;bool listed=false;std::size_t next=0;
    for (unsigned count=0;count<16;++count) {
        // Steps not yet swapped in count as freed, or every pass until they were stepped another sixteen down.
        const auto held=renderer.live_texture_allocation_bytes(), budget=renderer.texture_budget();
        const auto live=held>stepping ? held-stepping : 0;
        const bool over_budget=live>budget;
        const bool need_room=needed && live>budget-needed;
        const bool need_slot=needed && renderer.live_texture_count()>=renderer.texture_capacity();
        if (!over_budget && !need_room && !need_slot) break;
        if (!std::exchange(listed,true)) {
            for (auto it=textures_.begin();it!=textures_.end();++it)
                if (it->second.handle!=no_texture && !it->second.self && !(it->second.pending_handle!=no_texture && it->second.stepping_bytes) &&
                    !(it->second.visible && it->second.resident_dimension && it->second.resident_dimension<=floor_side)) candidates.push_back(it);
            std::partial_sort(candidates.begin(),candidates.begin()+std::min<std::size_t>(16,candidates.size()),candidates.end(),[&](const auto& a,const auto& b) {
                const auto& left=a->second;const auto& right=b->second;
                if (left.visible!=right.visible) return right.visible;
                if (left.visible) {
                    if (const bool first=above_cap(left);first!=above_cap(right)) return first;
                    if (left.priority!=right.priority) return left.priority<right.priority;
                }
                if (left.last_visible!=right.last_visible) return left.last_visible<right.last_visible;
                return a->first<b->first;
            });
        }
        // One in view is given up only over budget or for the player's own, or stepped down to the cap, and those
        // out of view are all ahead of it.
        const bool displace=over_budget || self_needed;
        if (next==candidates.size() || (candidates[next]->second.visible && !displace && !above_cap(candidates[next]->second))) {pressed=true;break;}
        const auto victim=candidates[next++];
        // Taken only for being above the cap: stepped to it, never given up, and it presses nothing.
        const bool capped=victim->second.visible && !displace;
        // As the old viewer does under pressure: a level down in place, the image shown until its half is copied.
        // At the floor, or with an image of its own on the way, it is given up as before; in view, the floor is kept.
        if (auto& resource=victim->second;resource.resident_dimension>floor_side && resource.pending_handle==no_texture && !resource.refining) {
            if (const auto step=renderer.step_down_texture(resource.handle)) {
                ++given;pressed|=resource.visible && !capped;stepping+=step->freed;
                resource.pending_handle=step->handle;resource.stepping_bytes=std::max<std::uint64_t>(1,step->freed);resource.stepped=true;
                resource.pending_dimension=resource.resident_dimension/2;resource.pending_source=resource.resident_source;
                resource.pending_variant=resource.resident_variant;resource.pending_preview=false;resource.pending_revision=resource.request_revision;
                resource.requested_detail=resource.pending_dimension;
                ++texture_step_downs_;park_texture(victim->first,true);
                continue;
            }
        }
        if (capped) continue;
        if (!renderer.try_remove_texture(victim->second.handle)) {eviction_refused_=true;break;}
        ++given;
        auto& resource=victim->second; resource.handle=no_texture; resource.image.reset();
        resource.resident_dimension=0;resource.resident_source=0;
        pressed|=resource.visible;
        ++resource.request_revision;
        resource.evicted=true; resource.residency_full=true; resource.retry=now+std::chrono::seconds(1); resource.stepped=false;
        ++texture_evictions_; bind_texture(victim->first,resource);
        if (resource.visible) schedule_texture(victim->first);
    }
    texture_pressed_=pressed;
    next_texture_trim_=given || eviction_refused_ ? now : now+std::chrono::milliseconds(100);
    }
    // What is in view does not fit. A texture given up while in view was asked for again at once and at
    // the same size, decoded, uploaded and given up again: eight decoders busy without end, a fifth of
    // the textures in view replaced every twelve seconds (2026-11-14). So what is asked for from here on
    // is smaller: the textures given up, the least important first, come back at the cap and fit.
    if(!adaptive_)return;
    if(pressed) {
        if(texture_detail_cap_>256 && now-texture_cap_changed_>=std::chrono::seconds(3)) {
            texture_detail_cap_/=2;texture_cap_changed_=now;texture_cap_hold_=std::min(texture_cap_hold_*2,std::chrono::seconds(600));
        }
    } else if(now-texture_cap_changed_>=texture_cap_hold_) {
        // The cap went back up only with the budget half empty. A budget held just above what is
        // resident (free commit near its reserve) is never half empty, nor is a healthy one in a busy
        // scene: once down, the cap stayed down until the scene was cleared, and everything newly asked
        // for near the camera stayed small (2026-11-15). A quarter free is room to try; if it does not
        // fit the cap comes down again and waits twice as long.
        const auto live=renderer.live_texture_allocation_bytes(),budget=renderer.texture_budget();
        if(texture_detail_cap_==2048)texture_cap_hold_=std::chrono::seconds(30);
        else if(budget>live && budget-live>=budget/4) {texture_detail_cap_*=2;texture_cap_changed_=now;}
    }
}
bool WorldScene::install_avatar(const SceneChange& change,Renderer& renderer,const streaming::AssetClient& assets) {
    streaming_assets_=assets;
    if(!avatar_scene_id(change.id) || (change.type!=SceneChange::Type::object && change.type!=SceneChange::Type::remove && change.type!=SceneChange::Type::light))
        throw std::runtime_error("Invalid avatar scene component");
    if(change.epoch<epoch_) return true;
    if(change.epoch!=epoch_ || !active_) return false;
    if(change.type==SceneChange::Type::object && bool(change.skin)!=bool(change.influences))
        throw std::runtime_error("Avatar geometry and pose binding disagree");
    Camera unused; return apply(change,renderer,unused,assets);
}
void WorldScene::publish_avatars(const avatar::AvatarRenderFrame& frame,Renderer& renderer,const streaming::AssetClient& assets) {
    publish_avatar_frame(frame,&renderer,&assets);
}
bool WorldScene::publish_avatar_poses(const avatar::AvatarRenderFrame& frame) {
    return publish_avatar_frame(frame,nullptr,nullptr);
}
// With no renderer, every step that would install, replace or release a component is skipped
// and reported; the component's group is marked changed so the full publication redoes it.
bool WorldScene::publish_avatar_frame(const avatar::AvatarRenderFrame& frame,Renderer* renderer,const streaming::AssetClient* assets) {
    if(frame.epoch!=epoch_ || !active_) return true;
    bool complete=true;
    const auto publication=++avatar_publication_;
    const auto retain_group=[&](SceneId id,std::uint64_t revision) {
        auto& group=avatar_groups_[id];
        group.retained=revision && group.revision==revision && group.topology==group.changes;
        group.revision=revision;group.seen=publication;
    };
    if(frame.groups.empty())for(const auto& [id,revision]:frame.revisions)retain_group(id,revision);
    else for(const auto& group:frame.groups)retain_group(group.id,group.revision);
    for(const auto& draw:frame.draws) {
        const auto id=draw.content->id&0xffffffff00000000ull;
        if(avatar_groups_[id].seen!=publication)retain_group(id,0);
    }
    // Usually empty after loading. Do not rebuild a set of every geometry key
    // just to discover that there are no abandoned uploads to release.
    const auto retain_pending=[&](const avatar::AvatarDraw& draw) {
        if(avatar_pending_resources_.contains(draw.content->key))
            if(auto resource=resources_.find(draw.content->key);resource!=resources_.end())resource->second.avatar_seen=publication;
    };
    if(!renderer && !avatar_pending_resources_.empty())complete=false;
    if(renderer && !avatar_pending_resources_.empty()) {
        for(const auto& draw:frame.draws)retain_pending(draw);
        for(const auto& group:frame.groups)for(const auto& draw:group.draws)retain_pending(draw);
    }
    if(renderer)for(auto it=avatar_pending_resources_.begin();it!=avatar_pending_resources_.end();) {
        const auto resource=resources_.find(*it);
        if(resource==resources_.end() || resource->second.references || resource->second.avatar_seen!=publication) {
            if(resource!=resources_.end() && !resource->second.references)release(*it);
            it=avatar_pending_resources_.erase(it);
        } else ++it;
    }
    SceneId previous_group=0;AvatarPublication* group=nullptr;
    const auto publish_draw=[&](const avatar::AvatarDraw& draw) {
        const auto& content=*draw.content;
        const auto id=content.id&0xffffffff00000000ull;
        if(id!=previous_group) {
            previous_group=id;const auto found=avatar_groups_.find(id);
            group=found==avatar_groups_.end() ? nullptr : &found->second;
        }
        if(group && group->retained)return;
        const auto found=avatar_content_.find(content.id);
        // Retain the old component while its replacement is waiting for admission.
        if(found!=avatar_content_.end())found->second.seen=publication;
        if(found==avatar_content_.end() || found->second.content!=draw.content) {
            if(!renderer) {if(group)group->revision=0;complete=false;return;}
            const bool had_light=found!=avatar_content_.end() && bool(found->second.content->light);
            auto change=content;change.pose=draw.pose;change.skin=draw.skin;
            if(!install_avatar(change,*renderer,*assets)) {
                if(group)group->revision=0;
                if(const auto resource=resources_.find(change.key);resource!=resources_.end() && !resource->second.references)avatar_pending_resources_.insert(change.key);
                return;
            }
            avatar_pending_resources_.erase(change.key);
            if(found==avatar_content_.end() && group)group->members.push_back(content.id);
            avatar_content_[content.id]={draw.content,publication};
            if(content.light || had_light) {
                change.type=SceneChange::Type::light;install_avatar(change,*renderer,*assets);
            }
        } else {
            auto& cached=found->second;
            if(const auto changes=group ? group->changes : 0;cached.topology!=changes) {
                cached.instance=nullptr;cached.topology=changes;
                const auto item=objects_.find(content.id);
                if(item!=objects_.end() && item->second.lifetime==content.lifetime && item->second.key==content.key) {
                    cached.instance=&item->second.instance;cached.identity=cached.instance->render_identity;
                }
            }
            if(cached.instance && cached.instance->render_identity==cached.identity && bool(cached.instance->skin)==bool(draw.skin)) {
                auto& instance=*cached.instance;
                instance.position={draw.pose.position[0],draw.pose.position[2],-draw.pose.position[1]};
                instance.rotation={draw.pose.rotation[0],draw.pose.rotation[2],-draw.pose.rotation[1],draw.pose.rotation[3]};
                instance.use_rotation=true;instance.skin=draw.skin;
            } else {cached.topology=0;pose_avatar(frame.epoch,content.id,content.lifetime,content.key,draw.pose,draw.skin);}
        }
        if(content.light)if(auto light=lights_.find(content.id);light!=lights_.end()) light->second.pose=draw.pose;
        if(edit_)follow_edit(content.id,content.lifetime,draw.pose);
        if(auto item=objects_.find(content.id);item!=objects_.end()) {
            auto& instance=item->second.instance;
            instance.avatar=content.id&0xffffffff00000000ull;instance.avatar_self=draw.self;instance.avatar_preview=draw.preview;
            instance.avatar_root={draw.root.position[0],draw.root.position[2],-draw.root.position[1]};
            instance.avatar_rotation={draw.root.rotation[0],draw.root.rotation[2],-draw.root.rotation[1],draw.root.rotation[3]};
            instance.skull_middle={draw.head.x,draw.head.z,-draw.head.y};instance.skull_down={draw.head_down.x,draw.head_down.z,-draw.head_down.y};
        }
    };
    for(const auto& draw:frame.draws)publish_draw(draw);
    for(const auto& published:frame.groups) {
        const auto found=avatar_groups_.find(published.id);
        if(found!=avatar_groups_.end() && found->second.retained)continue;
        for(const auto& draw:published.draws)publish_draw(draw);
    }
    for(auto& [id,group]:avatar_groups_) {
        if(group.seen==publication && group.retained)continue;
        std::erase_if(group.members,[&](SceneId id) {
            const auto found=avatar_content_.find(id);
            if(found==avatar_content_.end())return true;
            if(group.seen==publication && found->second.seen==publication)return false;
            // A departure: the full publication removes it and, if the whole group left, the group.
            if(!renderer) {group.revision=0;complete=false;return false;}
            SceneChange remove;remove.type=SceneChange::Type::remove;remove.epoch=frame.epoch;remove.id=id;remove.lifetime=found->second.content->lifetime;
            install_avatar(remove,*renderer,*assets);remove.type=SceneChange::Type::light;install_avatar(remove,*renderer,*assets);
            avatar_content_.erase(found);return true;
        });
    }
    if(renderer)std::erase_if(avatar_groups_,[&](const auto& group){return group.second.seen!=publication;});
    else for(const auto& [id,group]:avatar_groups_)if(group.seen!=publication)complete=false;
    for(auto& [id,group]:avatar_groups_)group.topology=group.changes;
    return complete;
}
std::optional<DirectX::XMFLOAT3> WorldScene::camera_anchor(CameraAnchor anchor) const {
    if(!active_ || !anchor.id)return {};
    if(anchor.lifetime) {
        const auto object=objects_.find(anchor.id);
        if(object!=objects_.end() && object->second.lifetime==anchor.lifetime)return object->second.instance.position;
    } else if(const auto avatar=avatar_groups_.find(anchor.id);avatar!=avatar_groups_.end()) {
        for(const auto id:avatar->second.members)
            if(const auto object=objects_.find(id);object!=objects_.end() && object->second.instance.avatar==anchor.id)
                return object->second.instance.avatar_root;
    }
    return {};
}
void WorldScene::place_hover_texts(const HoverTexts& texts,std::vector<HoverTextPlacement>& out) const {
    out.clear();
    if(!active_ || texts.epoch!=epoch_ || texts.items.empty())return;
    for(const auto& item:texts.items) {
        const Instance* instance=nullptr;
        // Worn prims are drawn as avatar components that name the object they show.
        if(item.attached)instance=worn_instance(item.object);
        else if(const auto found=objects_.find(item.object);found!=objects_.end() && found->second.lifetime==item.lifetime && !found->second.instance.hud)
            instance=&found->second.instance;
        if(!instance)continue;
        // A rigged prim is posed by its skeleton; its avatar's root stands in for it.
        const auto& p=instance->skin && !instance->flexible && !instance->hud ? instance->avatar_root : instance->position;
        const auto& s=item.scale;
        // As the reference viewer: 0.6 of the prim's height above its centre, along world (or HUD) up.
        out.push_back({&item,{p.x,p.y+.6f*s[2],p.z},.5f*std::sqrt(s[0]*s[0]+s[1]*s[1]+s[2]*s[2]),instance->hud});
    }
}
bool WorldScene::animate_faces(Entry& entry) {
    bool changed=false;const auto& animation=entry.texture_animation;auto& faces=entry.instance.faces;
    for (std::size_t i=0;i<faces.size();++i) {
        FaceAnimation value;
        // A face number past the prim's faces animates them all, as in the reference viewer.
        if (animation && (animation->face<0 || std::size_t(animation->face)>=faces.size() || std::size_t(animation->face)==i))
            value={animation->mode,animation->size_x,animation->size_y,animation->start,animation->length,animation->rate,entry.animation_began};
        if (faces[i].animation!=value) {faces[i].animation=value;changed=true;}
    }
    return changed;
}
void WorldScene::forget_member(SceneId id,SceneId parent) {
    const auto members=linkset_members_.find(parent);if (!parent || members==linkset_members_.end()) return;
    std::erase(members->second,id);if (members->second.empty()) linkset_members_.erase(members);
}
void WorldScene::show_pose(SceneId id,Entry& entry,const Pose& pose) {
    const auto& p=pose.position;const auto& q=pose.rotation;auto& instance=entry.instance;
    instance.position={p[0],p[2],-p[1]};instance.rotation={q[0],q[2],-q[1],q[3]};instance.use_rotation=true;
    if (auto light=lights_.find(id);light!=lights_.end() && light->second.lifetime==entry.lifetime) light->second.pose=pose;
}
void WorldScene::damp_motion() {
    // LLDrawable::updateXform: each frame the drawn pose moves 1-2^(-dt/0.06) of the way to the sent one
    // (OBJECT_DAMPING_TIME_CONSTANT), and snaps when what is left is under a millimetre per metre from the
    // camera (squared, rotation counted as 10*(1-dot)) or over 10 m. Children ease relative to their root,
    // so a linkset turns as one.
    const auto now=std::chrono::steady_clock::now();
    const float dt=damping_clock_==std::chrono::steady_clock::time_point{} ? 0.f : std::min(1.f,std::chrono::duration<float>(now-damping_clock_).count());
    damping_clock_=now;
    if (damping_.empty()) return;
    const float amount=std::clamp(1.f-std::pow(2.f,-dt/.06f),0.f,1.f);
    const auto compose=[](const Pose& parent,const Pose& local) {
        const auto offset=world::rotate(parent.rotation,local.position);
        return Pose{{parent.position[0]+offset[0],parent.position[1]+offset[1],parent.position[2]+offset[2]},world::multiply(parent.rotation,local.rotation)};
    };
    for (int pass=0;pass<2;++pass) for (auto it=damping_.begin();it!=damping_.end();) {
        const auto found=objects_.find(it->first);
        if (found==objects_.end() || found->second.lifetime!=it->second.lifetime || found->second.motion || !found->second.placed ||
            (edit_ && edit_->parts.contains(it->first))) {it=damping_.erase(it);continue;}
        auto& entry=found->second;
        if ((entry.parent!=0)!=(pass==1)) {++it;continue;}
        auto& d=it->second;
        Pose parent{};bool parent_easing=false;
        if (entry.parent) {
            const auto up=objects_.find(entry.parent);
            if (up==objects_.end()) {show_pose(it->first,entry,entry.world_target);it=damping_.erase(it);continue;}
            const auto easing=damping_.find(entry.parent);parent_easing=easing!=damping_.end();
            parent=parent_easing ? easing->second.world : up->second.world_target;
        }
        const auto& target=entry.local_target;
        auto to=target.rotation;
        float dot=0;for (int i=0;i<4;++i) dot+=d.shown.rotation[i]*to[i];
        if (dot<0) {for (auto& x:to) x=-x;dot=-dot;}
        Pose next;float left=0;
        for (int i=0;i<3;++i) {next.position[i]=d.shown.position[i]+(target.position[i]-d.shown.position[i])*amount;const float e=target.position[i]-next.position[i];left+=e*e;}
        float length=0;
        for (int i=0;i<4;++i) {next.rotation[i]=d.shown.rotation[i]+(to[i]-d.shown.rotation[i])*amount;length+=next.rotation[i]*next.rotation[i];}
        length=std::sqrt(length);
        if (length>1e-6f) for (auto& x:next.rotation) x/=length; else next.rotation=target.rotation;
        float turned=0;for (int i=0;i<4;++i) turned+=next.rotation[i]*to[i];
        left+=(1.f-std::min(1.f,std::abs(turned)))*10.f;
        const auto& at=entry.instance.position;
        const float ex=at.x-damping_eye_.x,ey=at.y-damping_eye_.y,ez=at.z-damping_eye_.z;
        if (left<1e-6f*(ex*ex+ey*ey+ez*ez) || left>100.f) next=target;
        d.shown=next;d.world=entry.parent ? compose(parent,next) : next;
        show_pose(it->first,entry,d.world);
        if (next==target && !parent_easing) it=damping_.erase(it); else ++it;
    }
}
void WorldScene::predict_motion(double spin_seconds,double linear_seconds,std::shared_ptr<const LinksetMotions> linksets) {
    damp_motion();
    linksets_=std::move(linksets);
    if (!active_) return;
    for (auto it=moving_.begin();it!=moving_.end();) {
        const auto found=objects_.find(*it);
        if (found==objects_.end() || !found->second.motion) {it=moving_.erase(it);continue;}
        const auto id=*it;++it;
        if (edit_ && edit_->parts.contains(id)) continue;
        // A moving linkset is placed below. A prim sent as part of one whose root has stopped since stays where it was
        // drawn until it is sent where it stands.
        if (found->second.motion->linked || linkset_moving(id,found->second.parent)) continue;
        const auto pose=predict(*found->second.motion,spin_seconds,linear_seconds);
        const auto& p=pose.position;const auto& q=pose.rotation;
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) continue;
        auto& instance=found->second.instance;
        instance.position={p[0],p[2],-p[1]};instance.rotation={q[0],q[2],-q[1],q[3]};instance.use_rotation=true;
        if (auto light=lights_.find(id);light!=lights_.end() && light->second.lifetime==found->second.lifetime) light->second.pose=pose;
    }
    if (!linksets_) return;
    // Each prim of a moving linkset from its root's entry: its place on the root and its own turn (llTargetOmega).
    // What it is drawn at is its world target from now on, so whatever eases it later starts there.
    const auto place=[&](SceneId id,const MotionPrediction& root) {
        const auto found=objects_.find(id);if (found==objects_.end()) return;
        auto& entry=found->second;
        if (!entry.placed || avatar_scene_id(id) || (edit_ && edit_->parts.contains(id))) return;
        auto motion=root;
        if (entry.parent) {
            MotionPrediction own;
            if (entry.motion && entry.motion->child) own=*entry.motion;
            own.child=true;own.local=entry.local_target;motion=with_root(own,root);
        }
        const auto pose=predict(motion,spin_seconds,linear_seconds);
        const auto& p=pose.position;
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return;
        damping_.erase(id);show_pose(id,entry,pose);entry.world_target=pose;
    };
    for (const auto& [root,motion]:linksets_->roots) {
        place(root,motion);
        if (const auto members=linkset_members_.find(root);members!=linkset_members_.end())
            for (const auto id:members->second) place(id,motion);
    }
}
void WorldScene::step_flexible(std::span<const SceneId> impostors,bool paused) {
    const auto now=std::chrono::steady_clock::now();
    const float seconds=paused || flexible_clock_==std::chrono::steady_clock::time_point{} ? 0.f : std::chrono::duration<float>(now-flexible_clock_).count();
    flexible_clock_=now;
    if (!active_) return;
    flexible_impostors_.assign(impostors.begin(),impostors.end());std::sort(flexible_impostors_.begin(),flexible_impostors_.end());
    for (auto it=flexing_.begin();it!=flexing_.end();) {
        const auto found=objects_.find(it->first);
        if (found==objects_.end() || found->second.lifetime!=it->second.lifetime || !found->second.instance.flexible) {it=flexing_.erase(it);continue;}
        auto& instance=found->second.instance;
        // An avatar publication puts the straight pose back each time; the simulation's skin replaces it.
        // An impostor's prim is left alone while it still has the bend it was last given.
        if (!instance.hud && instance.skin && !(instance.avatar && instance.skin==it->second.bent &&
                std::binary_search(flexible_impostors_.begin(),flexible_impostors_.end(),instance.avatar)))
            instance.skin=it->second.bent=it->second.body.step(seconds,instance.position,instance.rotation,it->second.prim,it->second.faces);
        ++it;
    }
}
void WorldScene::water_wakes(const DirectX::XMFLOAT3& eye,std::vector<WaterWake>& out) {
    out.clear();wake_found_.clear();
    // A frame that looks at nothing still counts: what it left unseen starts over when it is seen again.
    const auto frame=++wake_frame_;
    if(!active_ || !water_height_ || std::abs(eye.y-*water_height_)>2*water_wake_reach) return;
    const float water=*water_height_;
    // `now`: where it stands in the surface (no length: it does not); `depth`: how far below the surface it reaches.
    const auto note=[&](WaterOutline& kept,std::uint64_t& seen,const WaterOutline& now,float depth) {
        const WaterOutline before=seen+1==frame ? kept : now;
        kept=now;seen=frame;
        if(now==before) return;
        const auto& at=now.length>0 ? now : before;
        const float dx=at.x-eye.x,dz=at.z-eye.z,distance=dx*dx+dz*dz;
        if(distance<water_wake_reach*water_wake_reach) wake_found_.push_back({distance,WaterWake{now,before,depth}});
    };
    for(auto& [id,group]:avatar_groups_) {
        const Instance* instance=nullptr;
        for(const auto member:group.members) if(const auto found=objects_.find(member);found!=objects_.end()) {instance=&found->second.instance;break;}
        if(!instance || instance->avatar_preview) continue;
        // An avatar's root is about its middle: its feet a metre below, its head not quite as far above.
        const auto& root=instance->avatar_root;const float low=root.y-1.05f;
        WaterOutline now;float depth=0;
        if(low<water && root.y+.85f>water) {now={root.x,root.z,1,0,.28f,.28f};depth=water-low;}
        note(group.wake,group.wake_frame,now,depth);
    }
    const auto prim=[&](SceneId id) {
        const auto found=objects_.find(id);
        if(found==objects_.end()) return;
        auto& entry=found->second;const auto& instance=entry.instance;
        if(instance.hud || instance.skin || instance.avatar) return;
        const auto& at=instance.position;const auto& size=instance.scale;
        if(std::abs(at.x-eye.x)>water_wake_reach+16 || std::abs(at.z-eye.z)>water_wake_reach+16) return;
        WaterOutline now;float depth=0;
        if(std::abs(at.y-water)<(std::abs(size.x)+std::abs(size.y)+std::abs(size.z))*.5f) {
            // The prim's box: its three half axes as it is turned.
            float qx=0,qy=std::sin(instance.yaw*.5f),qz=0,qw=std::cos(instance.yaw*.5f);
            if(instance.use_rotation) {qx=instance.rotation.x;qy=instance.rotation.y;qz=instance.rotation.z;qw=instance.rotation.w;}
            const float axis[3][3]{
                {(1-2*(qy*qy+qz*qz))*size.x*.5f,2*(qx*qy+qw*qz)*size.x*.5f,2*(qx*qz-qw*qy)*size.x*.5f},
                {2*(qx*qy-qw*qz)*size.y*.5f,(1-2*(qx*qx+qz*qz))*size.y*.5f,2*(qy*qz+qw*qx)*size.y*.5f},
                {2*(qx*qz+qw*qy)*size.z*.5f,2*(qy*qz-qw*qx)*size.z*.5f,(1-2*(qx*qx+qy*qy))*size.z*.5f}};
            const float reach=std::abs(axis[0][1])+std::abs(axis[1][1])+std::abs(axis[2][1]);
            if(std::abs(at.y-water)<reach) {
                // Its outline in the surface: the two axes that lie flattest, the longer giving the direction.
                float flat[3],steep[3];int upright=0;
                const float half[3]{std::abs(size.x)*.5f,std::abs(size.y)*.5f,std::abs(size.z)*.5f};
                for(int i=0;i<3;++i) {flat[i]=std::hypot(axis[i][0],axis[i][2]);steep[i]=std::abs(axis[i][1])/std::max(half[i],1e-6f);}
                for(int i=1;i<3;++i) if(steep[i]>steep[upright]) upright=i;
                int along=(upright+1)%3,across=(upright+2)%3;
                if(flat[across]>flat[along]) std::swap(along,across);
                if(flat[along]>.04f && flat[along]<12) {
                    const float c=axis[along][0]/flat[along],s=axis[along][2]/flat[along];
                    now={at.x,at.z,c,s,flat[along],std::max(.04f,std::abs(axis[across][2]*c-axis[across][0]*s))};
                    depth=std::min(2.f,water-(at.y-reach));
                }
            }
        }
        note(entry.wake,entry.wake_frame,now,depth);
    };
    for(const auto id:moving_) prim(id);
    for(const auto& [id,damping]:damping_) prim(id);
    if(wake_found_.size()>water_wake_limit) {
        std::nth_element(wake_found_.begin(),wake_found_.begin()+water_wake_limit,wake_found_.end(),[](const auto& a,const auto& b){return a.first<b.first;});
        wake_found_.resize(water_wake_limit);
    }
    for(const auto& found:wake_found_) out.push_back(found.second);
}
bool WorldScene::pose_avatar(std::uint64_t epoch,SceneId id,std::uint64_t lifetime,std::string_view key,const Pose& pose,std::shared_ptr<const SkinPose> skin) {
    if(!avatar_scene_id(id) || epoch!=epoch_ || !active_) return false;
    const auto found=objects_.find(id);
    if(found==objects_.end() || found->second.lifetime!=lifetime || found->second.key!=key) return false;
    auto& instance=found->second.instance;
    if(bool(instance.skin)!=bool(skin)) return false;
    instance.position={pose.position[0],pose.position[2],-pose.position[1]};
    instance.rotation={pose.rotation[0],pose.rotation[2],-pose.rotation[1],pose.rotation[3]};
    instance.use_rotation=true; instance.skin=std::move(skin); return true;
}
bool WorldScene::apply(const SceneChange& change, Renderer& renderer, Camera& camera, const streaming::AssetClient& assets) {
    if (change.type == SceneChange::Type::clear) { epoch_=change.epoch; water_height_.reset(); renderer.clear_water_terrain(); held_removals_.clear(); clear(camera); return true; }
    if (change.type==SceneChange::Type::terrain_overrides) {
        if (change.terrain_overrides) {auto& land=land_[change.region];land.overrides=*change.terrain_overrides;land.pending=true;}
        return true;
    }
    if (change.type==SceneChange::Type::terrain_settings) {
        if (change.terrain_settings) set_terrain(change.region,*change.terrain_settings);
        land_[change.region].water_height=change.water_height;
        if (change.region==primary_region_) water_height_=change.water_height;
        return true;
    }
    if (change.type==SceneChange::Type::primary_region) {
        primary_region_=change.region;
        water_height_=land_[primary_region_].water_height;
        return true;
    }
    if (change.type==SceneChange::Type::terrain_remove) {
        for (auto it=pending_.begin();it!=pending_.end();) {
            const auto current=it++;
            if (current->second.type==SceneChange::Type::terrain && current->second.region==change.region) erase_pending(current);
        }
        for (auto it=terrain_regions_.begin();it!=terrain_regions_.end();) {
            if (it->second!=change.region) {++it;continue;}
            auto entry=terrain_.find(it->first);
            release(entry->second.key);
            terrain_.erase(entry); it=terrain_regions_.erase(it);
            ++object_topology_; ++static_scene_revision_;
        }
        if (const auto found=land_.find(change.region);found!=land_.end()) {
            for (const auto& [key,texture]:found->second.textures)
                if (texture.handle!=no_texture) retiring_textures_.push_back(texture.handle);
            land_.erase(found);
        }
        return true;
    }
    if (change.type == SceneChange::Type::camera) {
        if (!active_) {
            offline_camera_ = camera;
            primary_region_=change.region;
            water_height_=land_[primary_region_].water_height;
        }
        const auto& p = change.pose.position; const auto& d = change.direction;
        camera.position = {p[0],p[2]+2.f,-p[1]};
        const float length = std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
        if (std::isfinite(length) && length > .001f) {
            camera.yaw = std::atan2(d[0],-d[1]); camera.pitch = std::asin(std::clamp(d[2]/length,-1.f,1.f));
        }
        active_ = true; return true;
    }
    if (change.type == SceneChange::Type::light) {
        auto probe=probes_.find(change.id);
        if (!change.probe) {
            if (probe!=probes_.end() && probe->second.lifetime==change.lifetime) probes_.erase(probe);
        } else if ((probe!=probes_.end() && probe->second.lifetime<=change.lifetime) || (probe==probes_.end() && probes_.size()<4096)) {
            const auto& p=change.pose.position; const auto& q=change.pose.rotation; const auto& size=change.scale;
            probes_[change.id]={change.id,change.lifetime,{p[0],p[2],-p[1]},{size[0],size[2],size[1]},
                {q[0],q[2],-q[1],q[3]},change.probe->ambiance,change.probe->near_clip,change.probe->flags};
        }
        auto found=lights_.find(change.id);
        if (!change.light) {
            if (found!=lights_.end() && found->second.lifetime==change.lifetime) {
                drop_projector(change.id); lights_.erase(found);
            }
            return true;
        }
        if (found!=lights_.end() && change.lifetime<found->second.lifetime) return true;
        if (found==lights_.end()) {
            if (lights_.size()>=4096) { ++light_overflow_; return true; }
            found=lights_.emplace(change.id,LightEntry{}).first;
        } else if (found->second.lifetime!=change.lifetime || found->second.projector!=change.projector) {
            drop_projector(change.id);
        }
        auto& light=found->second;
        light.lifetime=change.lifetime; light.pose=change.pose; light.scale=change.scale;
        light.light=*change.light; light.projector=change.projector;
        if (assets && !light.projector_attached && !attach_projector(change.id)) projector_waiting_.insert(change.id);
        else projector_waiting_.erase(change.id);
        return true;
    }
    if (change.type==SceneChange::Type::sculpt_request) {
        drop_sculpt(change.id);
        sculpt_waits_[change.id]={change.epoch,change.lifetime,change.sculpt_asset,change.sculpt_type};
        if (!assets) sculpt_waits_[change.id].failed=true;
        else if (!attach_sculpt(change.id)) sculpt_waiting_objects_.insert(change.id);
        return true;
    }
    if (change.type==SceneChange::Type::sculpt_cancel || change.type==SceneChange::Type::sculpt_failed) {
        const auto found=sculpt_waits_.find(change.id);
        if (found!=sculpt_waits_.end() && found->second.epoch==change.epoch && found->second.lifetime==change.lifetime &&
            found->second.asset==change.sculpt_asset && found->second.type==change.sculpt_type)
            drop_sculpt(change.id,change.type==SceneChange::Type::sculpt_cancel);
        return true;
    }
    if (change.type == SceneChange::Type::remove) {
        const auto it = objects_.find(change.id);
        if (it != objects_.end() && it->second.lifetime == change.lifetime) {
            if (!avatar_scene_id(change.id)) ++static_scene_revision_;
            else worn_forget(change.id,it->second.instance.selection_object);
            flexing_.erase(change.id);
            forget_member(change.id,it->second.parent);
            release(it->second.key,lingering_mesh(it->second)); release_textures(it->second); release_materials(it->second); release_legacy(it->second);
            texture_waiting_objects_.erase(change.id); material_waiting_objects_.erase(change.id); legacy_waiting_objects_.erase(change.id); objects_.erase(it);++object_topology_;avatar_changed(change.id);
        }
        return true;
    }
    if (change.type==SceneChange::Type::object && change.probe) {
        const auto old=objects_.find(change.id);
        if (old!=objects_.end() && old->second.lifetime<=change.lifetime) {
            SceneChange removal; removal.type=SceneChange::Type::remove; removal.id=change.id; removal.lifetime=old->second.lifetime;
            return apply(removal,renderer,camera,assets);
        }
        return true;
    }
    auto& entries = change.type == SceneChange::Type::terrain ? terrain_ : objects_;
    auto existing = entries.find(change.id);
    if(existing!=entries.end() && change.lifetime<existing->second.lifetime) return true;
    auto resource = resources_.find(change.key);
    if (resource == resources_.end()) {
        if (!change.mesh) { failed_ = true; return true; }
        // A mesh worn as skin has its thickness measured, for light shining through thin parts.
        // The measurement is in the mesh's own units, so it needs their size in metres: what the
        // skin matrices of the pose it arrives with scale it by, bind matrices and joints together.
        float skin_reach=0;
        if(change.influences && change.appearance && change.avatar_id!=session::Uuid{} && !change.hud && !change.shadow_only) {
            const auto faces=std::max<std::size_t>(1,change.mesh->sections.size());
            bool skin=false;
            for(std::size_t face=0;face<faces && !skin;++face)
                if(const auto slot=avatar::bake_slot(change.appearance->face(face).texture))skin=avatar::skin_bake(*slot);
            if(skin) {
                float unit=0;
                if(change.skin && change.skin->palette_deferred) {
                    std::vector<DirectX::XMFLOAT4X4> formed;
                    if(change.skin->joints && change.skin->binding && expand_skin_palette(*change.skin->joints,*change.skin->binding,formed))
                        unit=skin_palette_scale(formed);
                } else if(change.skin && change.skin->palette)unit=skin_palette_scale(*change.skin->palette);
                if(!(unit>0))unit=change.mesh_unit;
                skin_reach=mesh::skin_reach_metres/std::max(unit,1e-6f);
            }
        }
        Renderer::Admission admission;
        auto handle = renderer.add_mesh(change.mesh,&admission,change.influences,skin_reach);
        if (!handle) {
            if((admission==Renderer::Admission::residency_full || admission==Renderer::Admission::memory_pressure) && !mesh_cache_.empty()) {trim_mesh_cache(renderer,true);return false;}
            if(admission==Renderer::Admission::memory_pressure)return false;
            if (admission == Renderer::Admission::upload_busy || !retiring_.empty()) return false;
            failed_ = true; return true;
        }
        const auto bytes = change.mesh->vertices.size()*sizeof(Vertex)+change.mesh->indices.size()*sizeof(std::uint32_t)+
                           (change.influences ? change.influences->size()*sizeof(mesh::Influence) : 0)+(change.mesh->morphs ? change.mesh->morphs->bytes() : 0)+
                           (skin_reach ? change.mesh->vertices.size()*sizeof(float) : 0);
        const auto sections=change.mesh->sections.empty() ? 1 : change.mesh->sections.size();
        resource = resources_.emplace(change.key,Resource{*handle,0,sections,bytes,bool(change.influences)}).first; resource_bytes_ += bytes;
    }
    if(resource->second.skinned!=bool(change.skin)) {
        // Which resource, and from what: the key's readable prefix (mesh ids are raw bytes) and both bindings.
        std::string key;for(const char c:change.key.substr(0,64))key+=(c>=32 && c<127) ? c : '.';
        throw std::runtime_error("Scene resource skin binding mismatch: key "+key+" resource "+(resource->second.skinned?"skinned":"rigid")+
            ", change "+(change.skin?"skinned":"rigid")+(change.hud?" hud":"")+(change.preview?" preview":"")+(change.flexible_prim?" flexible":"")+
            (avatar_scene_id(change.id)?" avatar":" world"));
    }
    if (existing != entries.end() && existing->second.lifetime == change.lifetime && existing->second.key != change.key) {
        if (!renderer.mesh_ready(resource->second.handle)) return false;
        release(existing->second.key,(existing->second.streamed_mesh && change.streamed_mesh) ||
            (existing->second.instance.skin && change.skin));
        uncache(resource->second);
        existing->second.key=change.key;++object_topology_;avatar_changed(change.id); ++resource->second.references;
    }
    if (existing != entries.end() && existing->second.lifetime != change.lifetime) {
        if (!renderer.mesh_ready(resource->second.handle)) return false;
        if(existing->second.key==change.key) --resource->second.references;
        else release(existing->second.key,lingering_mesh(existing->second));
        if (change.type==SceneChange::Type::object) {
            release_textures(existing->second); release_materials(existing->second); release_legacy(existing->second);
            texture_waiting_objects_.erase(change.id); material_waiting_objects_.erase(change.id); legacy_waiting_objects_.erase(change.id);
        }
        if(change.type==SceneChange::Type::object && avatar_scene_id(change.id))worn_forget(change.id,existing->second.instance.selection_object);
        forget_member(change.id,existing->second.parent);
        entries.erase(existing);++object_topology_;avatar_changed(change.id); existing = entries.end();
    }
    const bool fresh=existing==entries.end();
    if (existing == entries.end()) {
        uncache(resource->second);
        ++resource->second.references;
        existing = entries.emplace(change.id,Entry{change.lifetime,change.key,{}}).first;
        instance_refs_topology_=0;
        static std::atomic_uint64_t next_identity{0};
        existing->second.instance.render_identity=++next_identity;
        existing->second.instance.content_revision=1;
    }
    auto& entry=existing->second; auto& instance = entry.instance;
    if (change.type==SceneChange::Type::terrain || !avatar_scene_id(change.id)) ++static_scene_revision_;
    existing->second.streamed_mesh = change.streamed_mesh;
    existing->second.sculpt=change.sculpt;
    if (change.sculpt) {
        const auto found=sculpt_waits_.find(change.id);
        if (found!=sculpt_waits_.end() && found->second.epoch==change.epoch && found->second.lifetime==change.lifetime &&
            found->second.asset==change.sculpt_asset && found->second.type==change.sculpt_type) drop_sculpt(change.id);
    }
    if(instance.mesh!=resource->second.handle || instance.hud!=change.hud)++instance.content_revision;
    instance.id = change.id; instance.mesh = resource->second.handle; instance.skin=change.skin;
    if(instance.skin_open!=change.skin_open) {instance.skin_open=change.skin_open;++instance.content_revision;}
    instance.focus_lifetime=change.type==SceneChange::Type::object ? change.lifetime : 0;
    instance.hud=change.hud;
    instance.avatar_self=change.avatar_self || change.hud;
    instance.avatar_preview=change.preview;instance.avatar_head=change.avatar_head;
    if(instance.shadow_only!=change.shadow_only || instance.shadow_proxied!=change.shadow_proxied) {
        instance.shadow_only=change.shadow_only;instance.shadow_proxied=change.shadow_proxied;++instance.content_revision;
    }
    instance.selection=change.selection;
    if(change.type==SceneChange::Type::object && avatar_scene_id(change.id) && instance.selection_object!=change.selection_object) {
        worn_forget(change.id,instance.selection_object);worn_note(change.id,change.selection_object);
    }
    instance.selection_object=change.selection_object;
    entry.touch_object=change.touch_object;
    instance.touchable=entry.touch_object!=session::Uuid{};
    entry.commerce=change.commerce;
    entry.edit_flags=change.edit_flags;entry.own_flags=change.own_flags;entry.region_origin=change.region_origin;
    if(change.type==SceneChange::Type::object)entry.attachment_offset=change.attachment_offset;
    // Where the prim is drawn now, which is not its last sent pose while its motion is predicted.
    const bool was_moving=entry.motion.has_value();
    const Pose drawn{{instance.position.x,-instance.position.z,instance.position.y},{instance.rotation.x,-instance.rotation.z,instance.rotation.y,instance.rotation.w}};
    entry.motion=change.type==SceneChange::Type::object && !avatar_scene_id(change.id) ? change.motion : std::nullopt;
    if (entry.motion) moving_.insert(change.id); else moving_.erase(change.id);
    // A flexible prim keeps its simulation through updates that leave its lifetime and size alone.
    instance.flexible=change.type==SceneChange::Type::object && change.flexible_prim && change.skin;
    if(instance.flexible) {
        auto& flex=flexing_[change.id];
        if(flex.lifetime!=change.lifetime || flex.prim.size!=change.flexible_prim->size)flex.body.reset();
        flex.lifetime=change.lifetime;flex.prim=*change.flexible_prim;flex.faces=change.skin->section_centers.size();
    } else if(change.type==SceneChange::Type::object)flexing_.erase(change.id);
    // Every prim's own shape, for Edit linked parts (worn prims carry none).
    if(change.type==SceneChange::Type::object && !avatar_scene_id(change.id)) {
        entry.shape=change.shape;entry.material=change.material;entry.asset_id=change.asset_id;entry.flexible=change.flexible;entry.probe=change.probe;
    }
    // A linkset root this agent just made, which the simulator says to show selected.
    if(fresh && change.type==SceneChange::Type::object && (change.edit_flags&session::create_selected_flag) &&
       change.selection.root==change.id && created_.size()<16)created_.push_back(change.selection);
    instance.commerce_click=entry.commerce.click_action==session::click_buy ||
        (entry.commerce.click_action==session::click_pay && entry.commerce.takes_money);
    // Per prim, as in the reference viewer: a root set to ignore leaves its other prims clickable.
    instance.click_ignore=entry.commerce.part_click==session::click_ignore;
    if(instance.click_ignore)instance.touchable=false;
    if (change.type == SceneChange::Type::terrain) {
        terrain_regions_[change.id]=change.region;
        const auto& p=change.pose.position;
        if(change.mesh && p[0]==0 && p[1]==0)renderer.water_terrain(*change.mesh);
        instance.position = {p[0],p[2],-p[1]}; instance.scale = {1,1,1}; instance.color = {1,1,1};
        instance.rotation = {0,0,0,1}; instance.use_rotation = true;
        auto& land=land_[change.region];
        if (!land.surface) bind_terrain(change.region);
        if(instance.faces.size()!=1 || instance.faces[0].surface!=land.surface || instance.faces[0].terrain!=land.material)
            ++instance.content_revision;
        instance.faces.resize(1); instance.faces[0].surface=land.surface; instance.faces[0].terrain=land.material;
    } else {
        const auto& p = change.pose.position; const auto& q = change.pose.rotation; const auto& s = change.scale;
        instance.position = {p[0],p[2],-p[1]}; instance.scale = {s[0],s[2],s[1]};
        instance.rotation = {q[0],q[2],-q[1],q[3]}; instance.use_rotation = true;
        if (change.type==SceneChange::Type::object && !avatar_scene_id(change.id)) {
            // A non-physical prim moved by an update eases there from where it is drawn (damp_motion), as
            // the reference viewer damps it. New prims, predicted motion, edited parts, rigged meshes and
            // relinked prims are placed at once. A root whose predicted motion this update ends (a vehicle
            // or a keyframed mover coming to rest) eases from where the prediction had it: from its last sent
            // pose it jumped back by however far it had travelled since, then slid forward again.
            const auto& local=change.parent ? change.local : change.pose;
            const bool coasted=was_moving && !change.parent;
            const Pose& from_local=coasted ? drawn : entry.local_target;const Pose& from_world=coasted ? drawn : entry.world_target;
            const bool eligible=!fresh && entry.placed && !entry.motion && !instance.skin && entry.parent==change.parent &&
                (!change.parent || objects_.contains(change.parent)) && !(edit_ && edit_->parts.contains(change.id)) &&
                !linkset_moving(change.id,change.parent);
            auto damped=damping_.find(change.id);
            if (!eligible) {if (damped!=damping_.end()) damping_.erase(damped);}
            else {
                if (damped==damping_.end() && (local!=from_local || change.pose!=from_world))
                    damped=damping_.emplace(change.id,Damping{change.lifetime,from_local,from_world}).first;
                if (damped!=damping_.end()) show_pose(change.id,entry,damped->second.world);
            }
            if (entry.parent!=change.parent) {forget_member(change.id,entry.parent);if (change.parent) linkset_members_[change.parent].push_back(change.id);}
            entry.parent=change.parent;entry.local_target=local;entry.world_target=change.pose;entry.placed=true;
        }
        instance.color = change.appearance ? DirectX::XMFLOAT3{1,1,1} : DirectX::XMFLOAT3{.72f,.72f,.72f};
        bool textures_changed=false;
        if(entry.avatar_id!=change.avatar_id || entry.avatar_appearance!=change.avatar_appearance || entry.skin_layers!=change.skin_layers || entry.hair_part!=change.hair_part) {
            entry.avatar_id=change.avatar_id;entry.avatar_appearance=change.avatar_appearance;entry.skin_layers=change.skin_layers;entry.hair_part=change.hair_part;textures_changed=true;
        }
        if (entry.overrides!=change.overrides) { entry.overrides=change.overrides; textures_changed=true; }
        if (entry.light!=change.light || entry.projector!=change.projector) {
            entry.light=change.light; entry.projector=change.projector; textures_changed=true;
        }
        if (entry.pbr_faces!=change.pbr_faces) {
            std::vector<session::Uuid> next;
            if (assets) for (const auto& face:change.pbr_faces)
                if (std::any_of(face.material.begin(),face.material.end(),[](auto byte){return byte!=0;})) next.push_back(face.material);
            std::sort(next.begin(),next.end()); next.erase(std::unique(next.begin(),next.end()),next.end());
            release_materials(entry,next); material_waiting_objects_.erase(change.id);
            entry.materials=std::move(next); entry.pbr_faces=change.pbr_faces;
            for (const auto& id:entry.materials) if (!attach_material(id,change.id)) material_waiting_objects_.insert(change.id);
            textures_changed=true;
        }
        if (entry.appearance!=change.appearance || (change.appearance && entry.face_textures.size()!=resource->second.sections)) {
            std::vector<session::Uuid> next_textures, next_face_textures, next_legacy, next_face_legacy;
            std::vector<FaceMaterial> next_faces;
            if (change.appearance) {
                next_faces.resize(resource->second.sections); next_face_textures.resize(resource->second.sections); next_face_legacy.resize(resource->second.sections);
                for (std::size_t i=0;i<resource->second.sections;++i) {
                    const auto& source=change.appearance->face(i); auto& face=next_faces[i];
                    face.color={source.color[0]/255.f,source.color[1]/255.f,source.color[2]/255.f,source.color[3]/255.f};
                    face.scale={source.scale_s,source.scale_t}; face.offset={source.offset_s/32767.f,source.offset_t/32767.f};
                    face.rotation=float(source.rotation)*(2.f*std::numbers::pi_v<float>/32768.f);
                    face.fullbright=(source.bump & 0x20)!=0; face.alpha_blend=source.color[3]!=255;
                    next_face_textures[i]=source.texture;
                    next_face_legacy[i]=source.material;
                    if (assets && std::any_of(source.texture.begin(),source.texture.end(),[](auto b){return b!=0;}))
                        next_textures.push_back(source.texture);
                    if (assets && std::any_of(source.material.begin(),source.material.end(),[](auto b){return b!=0;})) next_legacy.push_back(source.material);
                }
                std::sort(next_textures.begin(),next_textures.end());
                next_textures.erase(std::unique(next_textures.begin(),next_textures.end()),next_textures.end());
                std::sort(next_legacy.begin(),next_legacy.end()); next_legacy.erase(std::unique(next_legacy.begin(),next_legacy.end()),next_legacy.end());
            }
            entry.region=change.region;
            release_legacy(entry,next_legacy); legacy_waiting_objects_.erase(change.id);
            entry.legacy_materials=std::move(next_legacy); entry.face_legacy_materials=std::move(next_face_legacy);
            for (const auto& id:entry.legacy_materials) if (!attach_legacy(id,change.id)) legacy_waiting_objects_.insert(change.id);
            entry.surface_textures=std::move(next_textures); entry.face_textures=std::move(next_face_textures);
            instance.faces=std::move(next_faces); entry.appearance=change.appearance;++instance.content_revision;
            textures_changed=true;
        }
        // Restarted whenever it changes, as the reference viewer resets its timer.
        if (entry.texture_animation!=change.texture_animation) {entry.texture_animation=change.texture_animation;entry.animation_began=animation_clock();}
        if (animate_faces(entry)) ++instance.content_revision;
        if (textures_changed || entry.surfaces.size()!=resource->second.sections) refresh_textures(change.id,assets);
        // A part being edited keeps its local placement; the simulator's is kept to compare.
        if (edit_) if (const auto part=edit_->parts.find(change.id);part!=edit_->parts.end() && part->second.lifetime==change.lifetime)
            part->second.simulator=build::Placement{change.pose.position,change.pose.rotation,change.scale};
    }
    return true;
}
void WorldScene::retire(Renderer& renderer) {
    // A millisecond's worth each time, and at least four of each: this runs between draws, where
    // nothing is beside it, and one frame handing back sixty-four of each took 9 ms.
    // More when a backlog builds (a crowd whose avatars keep changing detail), so that what is waiting
    // to be freed stays bounded: up to four milliseconds.
    const auto begin=std::chrono::steady_clock::now();
    const auto allowance=std::chrono::microseconds(1000)*std::min<std::size_t>(4,1+(retiring_.size()+retiring_textures_.size())/256);
    const auto spent=[&](unsigned i) {return i>=4 && (i&3)==0 && std::chrono::steady_clock::now()-begin>=allowance;};
    for (unsigned i = 0; i < 64 && !retiring_.empty() && !spent(i); ++i) {
        if (!renderer.try_remove_mesh(retiring_.front())) break;
        retiring_.pop_front();
    }
    for (unsigned i=0;i<64 && !retiring_textures_.empty() && !spent(i);++i) {
        if (!renderer.try_remove_texture(retiring_textures_.front())) break;
        retiring_textures_.pop_front();
    }
    if(std::exchange(eviction_refused_,false))trim_textures(renderer,std::chrono::steady_clock::now());
}
void WorldScene::erase_pending(PendingChanges::iterator it) {
    auto key=pending_keys_.find(it->second.key);
    if(key!=pending_keys_.end() && --key->second==0) {
        const auto resource=resources_.find(key->first);
        if(resource!=resources_.end() && !resource->second.references && !resource->second.cached &&
           !avatar_pending_resources_.contains(key->first)) release(key->first);
        pending_keys_.erase(key);
    }
    pending_.erase(it);
}
void WorldScene::queue_change(SceneChange change) {
    const PendingKey key{change.type==SceneChange::Type::terrain,change.id};
    if(const auto old=pending_.find(key);old!=pending_.end()) {
        if(old->second.epoch>change.epoch || (old->second.epoch==change.epoch && old->second.lifetime>change.lifetime))return;
        if(old->second.epoch==change.epoch && old->second.lifetime==change.lifetime && old->second.key==change.key) {
            // A flexible prim's skin weights travel with its mesh, as in WorldWorker::emit: the mesh alone
            // would make a rigid resource for a change that still carries a skin.
            if(!change.mesh) {change.mesh=old->second.mesh;if(!change.influences)change.influences=old->second.influences;}
            old->second=std::move(change);return;
        }
        erase_pending(old);
    }
    ++pending_keys_[change.key];pending_.emplace(key,std::move(change));
}
void WorldScene::update(WorldWorker& worker, Renderer& renderer, Camera& camera, const streaming::AssetClient& assets) {
    streaming_assets_=assets;damping_eye_=camera.position;
    advance_bake_previews(assets);
    metadata_memory_.usage(objects_.size()*sizeof(Entry)+textures_.size()*sizeof(TextureResource)+
        materials_.size()*sizeof(MaterialResource)+legacy_materials_.size()*sizeof(LegacyResource)+pending_.size()*(sizeof(SceneChange)+128));
    if(asset_context_revision_!=assets.context_revision()) {
        asset_context_revision_=assets.context_revision();
        // What the asset service asks for again on new capabilities (streaming::Cache::authorization_changed).
        const auto again=[](streaming::Failure failure) {return failure==streaming::Failure::access_denied || failure==streaming::Failure::unavailable;};
        for(auto& [id,resource]:materials_)if(again(resource.asset.status().failure)) {resource.retry={};schedule_material(id);}
        for(auto& [id,resource]:legacy_materials_)if(again(resource.asset.status().failure)) {resource.retry={};schedule_legacy(id);}
        for(auto& [key,resource]:textures_)if(again(resource.status.failure)) {resource.retry={};resource.refining=true;schedule_texture(key);}
    }
    trim_mesh_cache(renderer);sweep_lingering(std::chrono::steady_clock::now());
    texture_visibility_ms_=0; texture_visibility_objects_=0; texture_visibility_textures_=0; texture_visibility_lights_=0;
    eviction_refused_=false;retire(renderer);
    // Membership (see membership_cadence): open on the frames that take arrivals and departures.
    const auto membership_now=std::chrono::steady_clock::now();
    const bool membership_open=membership_interval_.count()==0 || pending_.size()>membership_backlog || membership_draining_ ||
        membership_now-membership_opened_>=membership_interval_;
    membership_held_=0;
    const auto near_camera=[&](float x,float y,float z,float sx,float sy,float sz) {
        const float dx=x-camera.position.x,dy=y-camera.position.y,dz=z-camera.position.z;
        const float reach=membership_near_+.5f*std::sqrt(sx*sx+sy*sy+sz*sz);
        return dx*dx+dy*dy+dz*dz<reach*reach;
    };
    const bool apply_timed=renderer.diagnostics_enabled();apply_ms_=0;
    if(membership_open) {
        membership_opened_=membership_now;
        // A held departure whose object was since replaced no longer matches its lifetime and does nothing.
        for(const auto& removal:held_removals_)if(worker.current(removal.epoch))apply(removal,renderer,camera,assets);
        held_removals_.clear();
    }
    for (unsigned i = 0; i < 64; ++i) {
        auto change=worker.pop();if(!change)break;
        if(!worker.current(change->epoch))continue;
        if(change->type==SceneChange::Type::object || change->type==SceneChange::Type::terrain) {
            queue_change(std::move(*change));continue;
        }
        if(change->type==SceneChange::Type::remove) {
            const auto old=pending_.find({false,change->id});
            if(old!=pending_.end() && old->second.lifetime<=change->lifetime)erase_pending(old);
            if(!membership_open && !avatar_scene_id(change->id)) {
                const auto found=objects_.find(change->id);
                if(found!=objects_.end() && found->second.lifetime==change->lifetime) {
                    const auto& instance=found->second.instance;
                    if(!instance.hud && !near_camera(instance.position.x,instance.position.y,instance.position.z,instance.scale.x,instance.scale.y,instance.scale.z)) {
                        held_removals_.push_back(std::move(*change));continue;
                    }
                }
            }
        } else if(change->type==SceneChange::Type::sculpt_cancel || change->type==SceneChange::Type::sculpt_failed) {
            const auto old=pending_.find({false,change->id});
            if(old!=pending_.end() && old->second.sculpt && old->second.lifetime==change->lifetime &&
               old->second.sculpt_asset==change->sculpt_asset && old->second.sculpt_type==change->sculpt_type)erase_pending(old);
        }
        apply(*change,renderer,camera,assets);
    }
    // One waiting copy must not serialize all world LODs at one replacement per frame.
    // Keep only the latest update per object and preserve its old GPU mesh until ready.
    // A frame that takes a held batch works through more of it; a held arrival is passed over and
    // does not count against the frame's work.
    const auto pending_work=std::min<std::size_t>(membership_open && membership_interval_.count() ? 256 : 64,pending_.size());
    const auto pending_count=pending_.size();
    for(std::size_t i=0,visited=0;i<pending_work && visited<pending_count && !pending_.empty();++visited) {
        auto it=pending_.upper_bound(pending_cursor_);if(it==pending_.end())it=pending_.begin();
        pending_cursor_=it->first;
        if(!membership_open && !it->first.first && !avatar_scene_id(it->first.second) && !it->second.hud &&
           !(it->second.edit_flags&session::create_selected_flag) && !objects_.contains(it->first.second)) {
            const auto& p=it->second.pose.position;const auto& s=it->second.scale;
            if(!near_camera(p[0],p[2],-p[1],s[0],s[1],s[2])) {++membership_held_;continue;}
        }
        ++i;
        if(!worker.current(it->second.epoch) || apply(it->second,renderer,camera,assets))erase_pending(it);
        // A batch is up to 256 changes, and one that brings its meshes and textures with it can take
        // tens of milliseconds. With a cadence it is worked through two milliseconds at a time, and
        // the updates that follow go on with it without waiting for the next interval.
        if(membership_interval_.count() && (i&7)==0 && std::chrono::steady_clock::now()-membership_now>=std::chrono::microseconds(2000)) {
            membership_draining_=membership_open && i<pending_work && !pending_.empty();break;
        }
        membership_draining_=false;
    }
    if(pending_.empty())membership_draining_=false;
    membership_held_+=unsigned(held_removals_.size());
    if(apply_timed)apply_ms_=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-membership_now).count();
    // Mesh demand must see camera movement even while a large texture visibility
    // scan is still being amortized across frames. set_view coalesces unchanged input.
    if(adaptive_ && active_)worker.set_view({camera.position.x,-camera.position.z,camera.position.y},object_detail_);
    update_terrain(renderer,assets);
    if (assets) {
        const auto deferred=std::min<std::size_t>(64,material_waiting_objects_.size());
        for (std::size_t i=0;i<deferred && !material_waiting_objects_.empty();++i) {
            auto next=material_waiting_objects_.upper_bound(material_retry_cursor_);
            if (next==material_waiting_objects_.end()) next=material_waiting_objects_.begin();
            const auto object_id=*next; material_retry_cursor_=object_id; material_waiting_objects_.erase(next);
            const auto object=objects_.find(object_id); if (object==objects_.end()) continue;
            bool complete=true;
            for (const auto& id:object->second.materials) if (!attach_material(id,object_id)) complete=false;
            if (!complete) material_waiting_objects_.insert(object_id);
        }
        const auto now=std::chrono::steady_clock::now();
        const auto work=std::min<std::size_t>(64,material_work_.size());
        for (std::size_t i=0;i<work;++i) {
            const auto id=material_work_.front(); material_work_.pop_front();
            auto found=materials_.find(id); if (found==materials_.end()) continue;
            auto& resource=found->second; resource.queued=false;
            if (resource.retry>now) { schedule_material(id); continue; }
            const auto previous=resource.asset.state;
            if(!resource.request) resource.request=assets.request_material(id);
            resource.asset=resource.request.snapshot();
            if(resource.asset.failure==streaming::Failure::context_reset) {
                // The request was the asset service's before a reset: make it again.
                resource.request=assets.request_material(id);
                resource.dependencies=streaming_.watch(assets,resource.request,adaptive_ ? 128 : 2048);
                resource.asset=resource.request.snapshot();
            }
            if (resource.asset.status().final() && previous!=material::State::ready)
                for (const auto object_id:resource.dependents) refresh_textures(object_id,assets);
            if (resource.asset.status().needs_poll()) {
                resource.retry=now+std::chrono::milliseconds(250); schedule_material(id);
            }
        }
    }
    if (assets) {
        const auto deferred=std::min<std::size_t>(64,legacy_waiting_objects_.size());
        for (std::size_t i=0;i<deferred && !legacy_waiting_objects_.empty();++i) {
            auto next=legacy_waiting_objects_.upper_bound(legacy_retry_cursor_);
            if (next==legacy_waiting_objects_.end()) next=legacy_waiting_objects_.begin();
            const auto object_id=*next; legacy_retry_cursor_=object_id; legacy_waiting_objects_.erase(next);
            const auto object=objects_.find(object_id); if (object==objects_.end()) continue;
            bool complete=true;
            for (const auto& id:object->second.legacy_materials) if (!attach_legacy(id,object_id)) complete=false;
            if (!complete) legacy_waiting_objects_.insert(object_id);
        }
        const auto now=std::chrono::steady_clock::now();
        const auto work=std::min<std::size_t>(64,legacy_work_.size());
        for (std::size_t i=0;i<work;++i) {
            const auto id=legacy_work_.front(); legacy_work_.pop_front();
            const auto found=legacy_materials_.find(id); if (found==legacy_materials_.end()) continue;
            auto& resource=found->second; resource.queued=false;
            if (resource.retry>now) { schedule_legacy(id); continue; }
            const auto previous=resource.asset.state;
            if(!resource.request) resource.request=assets.request_legacy(id,resource.region);
            resource.asset=resource.request.snapshot();
            if(resource.asset.failure==streaming::Failure::context_reset) {
                // The request was the asset service's before a region change (legacy::Assets::reset): make it again.
                // Kept, a material still on its way at a crossing never came (2026-12-09).
                resource.request=assets.request_legacy(id,resource.region);
                resource.dependencies=streaming_.watch(assets,resource.request,adaptive_ ? 128 : 2048);
                resource.asset=resource.request.snapshot();
            }
            if (resource.asset.status().final() && previous!=legacy::State::ready)
                for (const auto object_id:resource.dependents) refresh_textures(object_id,assets);
            if (resource.asset.status().needs_poll()) {
                resource.retry=now+std::chrono::milliseconds(250); schedule_legacy(id);
            }
        }
    }
    if (!assets) return;
    const auto projector_deferred=std::min<std::size_t>(64,projector_waiting_.size());
    for (std::size_t i=0;i<projector_deferred && !projector_waiting_.empty();++i) {
        auto next=projector_waiting_.upper_bound(projector_retry_cursor_);
        if (next==projector_waiting_.end()) next=projector_waiting_.begin();
        const auto id=*next; projector_retry_cursor_=id; projector_waiting_.erase(next);
        if (!attach_projector(id)) projector_waiting_.insert(id);
    }
    const auto sculpt_deferred=std::min<std::size_t>(64,sculpt_waiting_objects_.size());
    for (std::size_t i=0;i<sculpt_deferred && !sculpt_waiting_objects_.empty();++i) {
        auto next=sculpt_waiting_objects_.upper_bound(sculpt_retry_cursor_);
        if (next==sculpt_waiting_objects_.end()) next=sculpt_waiting_objects_.begin();
        const auto id=*next; sculpt_retry_cursor_=id; sculpt_waiting_objects_.erase(next);
        if (!attach_sculpt(id)) sculpt_waiting_objects_.insert(id);
    }
    const auto deferred=std::min<std::size_t>(64,texture_waiting_objects_.size());
    for (std::size_t i=0;i<deferred && !texture_waiting_objects_.empty();++i) {
        auto next=texture_waiting_objects_.upper_bound(texture_retry_cursor_);
        if (next==texture_waiting_objects_.end()) next=texture_waiting_objects_.begin();
        const auto object_id=*next; texture_retry_cursor_=object_id; texture_waiting_objects_.erase(next);
        const auto object=objects_.find(object_id); if (object==objects_.end()) continue;
        bool complete=true;
        for (const auto& id:object->second.textures) if (!attach_texture(id,object_id)) complete=false;
        if (!complete) texture_waiting_objects_.insert(object_id);
    }
    const auto now=std::chrono::steady_clock::now();
    if (visibility_scanning_ || visibility_building_ || visibility_listing_ || visibility_result_ || now>=next_visibility_) {
        const bool diagnostics=renderer.diagnostics_enabled();
        const auto started=diagnostics ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        update_texture_visibility(renderer,camera,now);
        if (diagnostics) texture_visibility_ms_=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
    }
    poll_texture_completions(assets,renderer);
    // Take this frame's batch first, so work rescheduled to the front (self
    // textures) waits for the next frame instead of repeating within this one.
    std::vector<TextureKey> batch;batch.reserve(64);
    while (batch.size()<64 && !texture_work_.empty()) {
        batch.push_back(texture_work_.front());texture_work_.pop_front();
        if (const auto found=textures_.find(batch.back());found!=textures_.end()) found->second.queued=false;
    }
    // The batch has a time as well as a count: an image that has arrived is scanned and its upload started here,
    // and a crowd's worth arriving together made a long frame. At least four go; the rest wait at the head.
    const auto batch_started=std::chrono::steady_clock::now();
    for (std::size_t index=0;index<batch.size();++index) {
        if (index>=4 && std::chrono::steady_clock::now()-batch_started>std::chrono::milliseconds(2)) {
            for (auto rest=batch.size();rest-->index;) if (const auto left=textures_.find(batch[rest]);left!=textures_.end() && !left->second.queued) {
                left->second.work=texture_work_.insert(texture_work_.begin(),batch[rest]);left->second.queued=true;
            }
            break;
        }
        const auto& key=batch[index];
        auto found=textures_.find(key);
        if (found==textures_.end() || found->second.queued) continue;
        auto& resource=found->second;
        const bool needs_sculpt=sculpt_work(resource);
        if(resource.pending_handle!=no_texture) {
            if(!renderer.texture_ready(resource.pending_handle)) {park_texture(key,true); continue;}
            if(resource.handle!=no_texture) retiring_textures_.push_back(resource.handle);
            // Still refining if what was uploaded is a preview, or if another image was asked for while it
            // uploaded: that one's arrival is passed over unless the texture is marked (schedule_texture).
            resource.handle=resource.pending_handle; resource.pending_handle=no_texture;
            resource.refining=resource.preview || resource.request_revision!=resource.pending_revision;
            resource.first_paint={};
            resource.resident_dimension=resource.pending_dimension;resource.resident_source=resource.pending_source;
            resource.resident_variant=resource.pending_variant;resource.resident_preview=resource.pending_preview;
            bind_texture(key,resource);
            // A step down asked for nothing: what it was smaller than is not asked for again here.
            if(std::exchange(resource.stepping_bytes,0))continue;
            const auto elapsed=std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now-resource.requested_at).count());
            texture_ready_us_+=elapsed; max_texture_ready_us_=std::max(max_texture_ready_us_,elapsed);
        }
        if(resource.stepped && !needs_sculpt) {
            if(!resource.visible || !renderer.can_admit_texture(std::max<std::uint64_t>(renderer.texture_budget()/16,256ull<<20)))continue;
            resource.stepped=false;
        }
        // Keep adequate resident mip chains. Pressure eviction, not zooming out,
        // releases them; otherwise every zoom round trip decodes/uploads twice.
        const auto detail=needs_sculpt ? 2048u : resource.handle!=no_texture && resource.requested_variant==resource.variant
            ? std::max(resource.detail,resource.requested_detail) : resource.detail;
        const auto variant=needs_sculpt ? 0u : resource.variant;
        const bool changed=resource.requested_detail!=detail || resource.requested_variant!=variant;
        if (!needs_sculpt && ((resource.handle!=no_texture && !resource.refining && !changed) ||
            (resource.dependents.empty() && resource.projector_dependents.empty()) || (resource.evicted && !resource.visible))) continue;
        if (resource.retry>now) { schedule_texture(key); continue; }
        const auto local=key.bake ? local_images_.end() : local_images_.find(key.id);
        const bool is_local=local!=local_images_.end();
        if(is_local && changed) {
            resource.requested_detail=detail; resource.requested_variant=variant; resource.requested_at=now;
            resource.image.reset(); resource.required_bytes=0;
        }
        if(!is_local && (changed || !resource.request)) {
            ++resource.request_revision;
            const streaming::TextureDemand demand{needs_sculpt ? std::max(100,resource.priority) : resource.priority,detail,texture::Sampling(variant)};
            auto request=key.bake ? assets.request_baked_texture(key.avatar,key.id,*key.bake,demand) : assets.request_texture(key.id,demand);
            resource.request=std::move(request); resource.image.reset(); resource.required_bytes=0;
            resource.requested_at=now;
            resource.requested_detail=detail; resource.requested_variant=variant;
            // The image now on its way is not the one resident. Unmarked, its arrival was passed over
            // (schedule_texture drops a resident texture that is not refining) and the texture kept the
            // 128-pixel image it had: a scan's result that came while that image was uploading left the
            // larger request to this path (captures: short.image_smaller_than_request, 2026-11-23).
            resource.refining=true;
        }
        // A snapshot may restart an evicted CPU decode. Apply GPU backpressure
        // first, so blocked textures do not churn through the decoded cache.
        // Self textures retry quickly: trim_textures makes room for them this frame.
        const auto backoff=resource.self ? std::chrono::milliseconds(50) : std::chrono::milliseconds(250);
        if (!needs_sculpt && (resource.handle!=no_texture || resource.self) && resource.residency_full && resource.required_bytes && !renderer.can_admit_texture(resource.required_bytes)) {
            resource.image.reset();
            if (!resource.visible) resource.evicted=true;
            if (resource.self) next_texture_trim_={};
            resource.retry=now+backoff; schedule_texture(key); continue;
        }
        if (!resource.image && is_local) {
            // A local file's picture, given mips here (it changes only when the file is saved again).
            if (!local->second.image) continue;
            auto image=std::make_shared<texture::Image>(*local->second.image);
            if (!texture::prepare_image(*image,detail,texture::Sampling(variant))) continue;
            image->alpha_mask=!image->opaque && texture::alpha_is_mask(image->rgba,image->width,image->height);
            resource.status=texture::Asset{texture::State::ready,image}.status(); resource.preview=false;
            resource.image=std::move(image); resource.opaque=resource.image->opaque; resource.mask=resource.image->alpha_mask;
            resource.strands_across=!resource.opaque && texture::strands_across(resource.image->rgba,resource.image->width,resource.image->height);
            resource.required_bytes=0;
        }
        if (!resource.image) {
            // The visibility worker owns reprioritization; a render tick must not restore an older score.
            auto asset=resource.request.snapshot(); resource.status=asset.status();
            // First paint (see the scan's adoption): until the image asked for can be used, the small one
            // stands in for it as a download's own preview does, and the texture goes on refining.
            if(resource.first_paint) {
                if(resource.handle!=no_texture || resource.self || needs_sculpt || resource.status.usable()) resource.first_paint={};
                else if(auto first=resource.first_paint.snapshot();first.status().usable() && first.image) {
                    asset=std::move(first);asset.preview=true;resource.status=asset.status();resource.first_paint={};
                } else if(!first.status().needs_poll()) resource.first_paint={};
            }
            // Nothing to do until the streamer announces this representation.
            if (resource.status.phase==streaming::Phase::pending) { park_texture(key,false); continue; }
            if (!resource.status.usable() && resource.status.needs_poll()) { resource.retry=now+std::chrono::milliseconds(250); schedule_texture(key); continue; }
            // The request was the asset service's before a reset: one is made again on the next pass.
            if (resource.status.failure==streaming::Failure::context_reset) { resource.request={}; resource.retry=now+std::chrono::milliseconds(250); schedule_texture(key); continue; }
            if (!resource.status.usable()) {
                // A failed final/refinement may leave a usable previous GPU image.
                // Retain it, but report the requested representation as failed.
                resource.refining=false; resource.preview=false; resource.residency_full=false;
                const auto failures=resource.sculpt_dependents;
                for (const auto object_id:failures) drop_sculpt(object_id,false);
                continue;
            }
            // A preview is for a texture with nothing to show. Over an image already resident it was a step
            // down: a larger image asked for after the encoded prefix had left memory came first as its
            // 128-pixel preview and replaced what was held until the whole of it arrived.
            if(resource.status.phase==streaming::Phase::preview && (needs_sculpt || resource.handle!=no_texture)) {park_texture(key,false);continue;}
            resource.preview=resource.status.phase==streaming::Phase::preview;
            resource.image=std::move(asset.image); resource.opaque=resource.image->opaque;resource.mask=resource.image->alpha_mask;
            resource.strands_across=!resource.opaque && texture::strands_across(resource.image->rgba,resource.image->width,resource.image->height);
            resource.required_bytes=0;
        }
        for (const auto object_id:resource.sculpt_dependents) {
            auto wait=sculpt_waits_.find(object_id);
            if (wait==sculpt_waits_.end() || wait->second.submitted || wait->second.failed) continue;
            if (!avatar_scene_id(object_id) && worker.submit_sculpt(wait->second.epoch,object_id,wait->second.lifetime,key.id,wait->second.type,resource.image))
                wait->second.submitted=true;
        }
        if (sculpt_work(resource)) {
            resource.image.reset(); resource.retry=now+std::chrono::milliseconds(250); schedule_texture(key); continue;
        }
        if ((resource.dependents.empty() && resource.projector_dependents.empty()) ||
            (resource.handle!=no_texture && !resource.refining && !changed)) { resource.image.reset(); continue; }
        // An image no larger than the one resident brings nothing: the whole image is already held, or
        // the cap came down while a larger one waited for room and the smaller request is what it has.
        // Uploading it would hold both for a while, and waiting for room to do so would press the cap.
        // The player's own are left alone: theirs may be the same size again, uncompressed.
        if (!is_local && !resource.self && resource.handle!=no_texture && !resource.resident_preview && !resource.preview &&
            resource.resident_variant==resource.requested_variant &&
            std::max(resource.image->width,resource.image->height)<=resource.resident_dimension) {
            resource.image.reset(); resource.refining=false; resource.residency_full=false; resource.required_bytes=0; continue;
        }
        if (!resource.required_bytes) resource.required_bytes=renderer.texture_allocation_bytes(resource.image->width,resource.image->height,
                                                                                                unsigned(resource.image->mips.size()+1),!resource.image->bc7.empty());
        // Nothing of it shown, and no room for the image: its smallest levels are, as the old viewer always shows a
        // texture at some level and Prism showed grey until room was made. It grows again as a step down does.
        if (!is_local && !needs_sculpt && !resource.self && resource.handle==no_texture && !renderer.can_admit_texture(resource.required_bytes))
            if (auto reduced=reduced_image(*resource.image,floor_side)) {
                resource.image=std::move(reduced);resource.stepped=true;
                resource.requested_detail=std::max(resource.image->width,resource.image->height);
                resource.required_bytes=renderer.texture_allocation_bytes(resource.image->width,resource.image->height,
                                                                          unsigned(resource.image->mips.size()+1),!resource.image->bc7.empty());
            }
        resource.evicted=false;
        Renderer::Admission admission; auto handle=renderer.add_texture(resource.image,&admission,resource.self,resource.handle!=no_texture);
        if (!handle) {
            resource.residency_full=admission==Renderer::Admission::residency_full;
            // Never pin the decoded cache while waiting for GPU space or upload slots.
            resource.image.reset();
            if (resource.residency_full && !resource.visible) resource.evicted=true;
            if (resource.residency_full && resource.self) next_texture_trim_={};
            resource.retry=now+backoff; schedule_texture(key); continue;
        }
        resource.residency_full=false; resource.pending_handle=*handle; resource.stepping_bytes=0;
        resource.pending_dimension=std::max(resource.image->width,resource.image->height);
        resource.pending_source=std::max(resource.image->source_width,resource.image->source_height);
        resource.pending_variant=resource.requested_variant;resource.pending_preview=resource.preview;
        resource.pending_revision=resource.request_revision;
        resource.image.reset(); park_texture(key,true);
    }
    trim_textures(renderer,now);
}
std::map<std::string,std::uint64_t> WorldScene::alpha_report() const {
    using material::SurfaceAlpha;using material::SurfaceModel;
    std::map<std::string,std::uint64_t> result;
    for (const auto& [id,entry]:objects_) {
        const std::string owner=entry.avatar_id!=session::Uuid{} ? "avatar." : "world.";
        // Instances that draw nothing still pay for per-instance preparation and, when rigged, a palette.
        const auto faces=std::min(entry.surfaces.size(),entry.instance.faces.size());
        const bool nothing_drawn=faces && std::all_of(entry.instance.faces.begin(),entry.instance.faces.begin()+faces,
            [](const FaceMaterial& face){return face.hidden || face.invisible;});
        const std::string kind=entry.instance.skin ? "rigged" : "rigid";
        ++result["instances."+owner+kind];
        if (nothing_drawn) ++result["instances."+owner+kind+".nothing_drawn"];
        for (std::size_t face=0;face<faces;++face) {
            const auto& source=entry.surfaces[face];const auto& drawn=entry.instance.faces[face];
            if (!drawn.surface) continue;
            const TextureResource* texture=nullptr;
            if (const auto& image=source.textures[unsigned(material::SurfaceSlot::base_color)].image)
                if (const auto key=texture_key(entry,*image,TextureRole::color))
                    if (const auto found=textures_.find(*key);found!=textures_.end()) texture=&found->second;
            const bool resident=texture && texture->handle!=no_texture;
            const char* texture_alpha=!texture ? "untextured" : !resident ? "texture_pending" : texture->opaque ? "opaque_texture" :
                texture->mask ? "cutout_texture" : "soft_texture";
            const auto mode=drawn.surface->alpha;const bool pbr=source.model==SurfaceModel::pbr;
            std::string reason;
            if (drawn.hidden) reason="hidden";
            else if (drawn.invisible) reason="invisible";
            else if (pbr) reason=mode==SurfaceAlpha::blend ? "blend.pbr" : mode==SurfaceAlpha::mask ? "mask.pbr" : "opaque.pbr";
            else if (source.base_color[3]<.999f) reason=std::string("blend.face_alpha.")+(source.alpha==SurfaceAlpha::automatic ? "no_material" : "material");
            else if (mode==SurfaceAlpha::mask) reason=source.alpha==SurfaceAlpha::mask ? "mask.authored" : "mask.automatic";
            else if (mode==SurfaceAlpha::blend) reason=std::string("blend.authored.")+texture_alpha;
            else if (mode==SurfaceAlpha::automatic && drawn.alpha_blend) reason=std::string("blend.automatic.")+(source.glow>0 ? "glow." : "")+texture_alpha;
            else if (mode==SurfaceAlpha::opaque && source.alpha==SurfaceAlpha::blend) reason="opaque.from_default_blend";
            else reason=std::string("opaque.")+texture_alpha;
            ++result[owner+reason];
        }
    }
    return result;
}
WorldScene::MaterialCounts WorldScene::material_counts(bool include_faces) const {
    MaterialCounts result; result.total=materials_.size(); result.deferred_objects=material_waiting_objects_.size();
    result.limit=!material_waiting_objects_.empty();
    if (include_faces) for (const auto& [id,entry]:objects_) {
        if (entry.light) ++result.lights;
        if (entry.projector) ++result.projectors;
        for (const auto& surface:entry.surfaces) {
            if (surface.glow>0) ++result.glow_faces;
            if (surface.unsupported_texgen) ++result.unsupported_texgen_faces;
        }
        for (const auto& face:entry.pbr_faces) if (std::any_of(face.material.begin(),face.material.end(),[](auto byte){return byte!=0;})) {
            ++result.faces;
            if (face.face>=entry.surfaces.size() || entry.surfaces[face.face].pbr_unresolved) ++result.unresolved_faces;
        }
    }
    for (const auto& [id,resource]:materials_) {
        if (resource.asset.status().final()) ++result.ready;
        else if (resource.asset.status().needs_poll()) ++result.pending;
        else ++result.failed;
    }
    for (const auto& [region,land]:land_) if (land.pbr) for (const auto& [id,root]:land.assets) {
        ++result.total;
        if (root.material.status().final()) ++result.ready;
        else if (root.material.status().needs_poll()) ++result.pending;
        else ++result.failed;
    }
    return result;
}
WorldScene::TextureCounts WorldScene::texture_counts(const Renderer& renderer) const {
    TextureCounts result; result.queued=texture_work_.size(); result.downloading=texture_downloads_.size(); result.uploading=texture_uploads_.size();
    result.ready_us=texture_ready_us_; result.max_ready_us=max_texture_ready_us_;
    result.deferred_objects=texture_waiting_objects_.size(); result.deferred_projectors=projector_waiting_.size();
    result.limit=!texture_waiting_objects_.empty() || !projector_waiting_.empty(); result.evictions=texture_evictions_; result.step_downs=texture_step_downs_;
    std::optional<TextureKey> group;
    bool pending=false, failed=false, evicted=false, visible_pending=false;
    const auto finish=[&] {
        if (!group) return;
        ++result.total;
        if (evicted) ++result.evicted;
        if (pending) { ++result.pending; if (visible_pending) ++result.visible_pending; }
        else if (failed) ++result.failed;
        else ++result.ready;
    };
    for (const auto& [key,texture]:textures_) {
        if (texture.dependents.empty() && texture.projector_dependents.empty()) continue;
        if (!group || group->id!=key.id || group->avatar!=key.avatar || group->bake!=key.bake) {
            finish(); group=key; pending=failed=evicted=visible_pending=false;
        }
        ++result.representations;
        result.limit |= texture.residency_full;
        evicted|=texture.evicted;
        if (texture.preview || texture.refining || texture.pending_handle!=no_texture) {
            ++result.representation_pending; pending=true; visible_pending|=texture.visible;
        } else if (!texture.status.usable() && !texture.status.needs_poll()) { ++result.representation_failed; failed=true; }
        else if (texture.handle!=no_texture && renderer.texture_ready(texture.handle)) ++result.representation_ready;
        else { ++result.representation_pending; pending=true; visible_pending|=texture.visible; }
    }
    finish();
    for (const auto& [region,land]:land_) for (const auto& [key,texture]:land.textures) {
        const auto root=land.assets.find(key.id);
        if (land.pbr && root!=land.assets.end()) continue;
        const bool resolving=root!=land.assets.end() && texture.failed && root->second.material.status().needs_poll();
        ++result.total; ++result.representations; result.limit|=texture.residency_full;
        if (texture.ready) {++result.ready; ++result.representation_ready;}
        else if (texture.failed && !resolving) {++result.failed; ++result.representation_failed;}
        else {++result.pending; ++result.visible_pending; ++result.representation_pending; ++result.queued;}
    }
    return result;
}
std::map<std::string,std::uint64_t> WorldScene::texture_report(const Renderer& renderer) const {
    std::map<std::string,std::uint64_t> result;
    result["detail_cap"]=texture_detail_cap_;
    for(const auto& [key,texture]:textures_) {
        if(!texture.visible || (texture.dependents.empty() && texture.projector_dependents.empty()))continue;
        ++result["visible"];
        ++result["wanted."+std::to_string(texture.detail)];
        if(!renderer.texture_ready(texture.handle)) {++result["not_resident"];continue;}
        const auto held=texture.resident_dimension;
        ++result["held."+std::to_string(held)];
        if(held>=texture.detail)continue;
        // Short of what the scene wants. The whole image may be held (it is smaller than was asked for);
        // otherwise, in this order: a larger one is decoded and waits for room, its request failed, it is
        // still on its way, or none of these, which is a fault to look for.
        if(texture.resident_source && held>=texture.resident_source)++result["whole_image"];
        else if(texture.residency_full && texture.required_bytes)++result["short.no_room"];
        else if(texture.status.phase==streaming::Phase::failed)++result["short.request_failed"];
        else if(texture.stepped && !texture.refining && texture.pending_handle==no_texture)++result["short.stepped_for_room"];
        else if(texture.requested_detail<texture.detail || texture.refining || texture.pending_handle!=no_texture)++result["short.awaiting_request"];
        else ++result["short.image_smaller_than_request."+std::to_string(held)+"_of_"+std::to_string(texture.requested_detail)];
    }
    return result;
}
void WorldScene::write_texture_issues(std::ostream& out,const Renderer& renderer) const {
    out << '['; unsigned written=0;
    for(const auto& [key,texture]:textures_) {
        if(texture.dependents.empty() && texture.projector_dependents.empty())continue;
        const bool resident=renderer.texture_ready(texture.handle);
        if(resident && !texture.refining && texture.pending_handle==no_texture && texture.status.usable())continue;
        if(written==128)break;
        if(written++)out << ',';
        out << "{\"id\":\"" << session::inventory_uuid(key.id) << "\",\"baked\":" << unsigned(key.bake.has_value())
            << ",\"role\":" << unsigned(key.role) << ",\"phase\":" << unsigned(texture.status.phase)
            << ",\"failure\":" << unsigned(texture.status.failure) << ",\"retryable\":" << unsigned(texture.status.retryable)
            << ",\"resident\":" << unsigned(resident) << ",\"upload_pending\":" << unsigned(texture.pending_handle!=no_texture)
            << ",\"upload_ready\":" << unsigned(renderer.texture_ready(texture.pending_handle))
            << ",\"queued\":" << unsigned(texture.queued) << ",\"visible\":" << unsigned(texture.visible)
            << ",\"refining\":" << unsigned(texture.refining) << ",\"residency_full\":" << unsigned(texture.residency_full)
            << ",\"requested_detail\":" << texture.requested_detail << ",\"desired_detail\":" << texture.detail << ",\"objects\":[";
        unsigned objects=0;
        for(const auto id:texture.dependents) {if(objects==16)break;if(objects++)out << ',';out << id;}
        out << "]}";
    }
    out << ']';
}
WorldScene::SculptCounts WorldScene::sculpt_counts(const Renderer& renderer,bool include_instances) const {
    SculptCounts result; result.deferred=sculpt_waiting_objects_.size();
    for (const auto& [id,wait]:sculpt_waits_) { if (wait.failed) ++result.failed; else ++result.pending; }
    if (include_instances) for (const auto& [id,entry]:objects_) if (entry.sculpt && renderer.mesh_ready(entry.instance.mesh)) ++result.ready;
    return result;
}
WorldScene::LightCounts WorldScene::light_counts() const {
    LightCounts result; result.total=lights_.size(); result.deferred=projector_waiting_.size(); result.overflow=light_overflow_;
    for (const auto& [id,light]:lights_) if (light.projector &&
        std::any_of(light.projector->texture.begin(),light.projector->texture.end(),[](auto byte){return byte!=0;})) ++result.projectors;
    return result;
}
std::vector<SceneProbe> WorldScene::probes() const {
    std::vector<SceneProbe> result; result.reserve(probes_.size());
    for (const auto& [id,probe]:probes_) result.push_back(probe);
    return result;
}
std::vector<SceneLight> WorldScene::lights() const {
    std::vector<SceneLight> result; result.reserve(lights_.size());
    for (const auto& [id,entry]:lights_) {
        const auto& p=entry.pose.position; const auto& q=entry.pose.rotation; const auto& scale=entry.scale;
        const auto intensity=entry.light.color[3]/255.f;
        SceneLight light; light.id=id; light.position={p[0],p[2],-p[1]}; light.scale={scale[0],scale[2],scale[1]};
        light.rotation={q[0],q[2],-q[1],q[3]};
        light.color={entry.light.color[0]/255.f*intensity,entry.light.color[1]/255.f*intensity,entry.light.color[2]/255.f*intensity};
        light.radius=std::clamp(entry.light.radius,0.f,20.f); light.cutoff=entry.light.cutoff;
        light.falloff=std::clamp(entry.light.falloff,0.f,2.f);
        if (entry.projector && std::any_of(entry.projector->texture.begin(),entry.projector->texture.end(),[](auto byte){return byte!=0;})) {
            light.projector=true; const auto& params=entry.projector->params;
            light.projector_params={params[0],params[1],params[2]};
            const auto texture=textures_.find({entry.projector->texture,TextureRole::color});
            if (texture!=textures_.end()) light.projector_texture=texture->second.handle;
        }
        result.push_back(light);
    }
    return result;
}
WorldScene::LegacyCounts WorldScene::legacy_counts(bool include_faces) const {
    LegacyCounts result; result.total=legacy_materials_.size(); result.deferred_objects=legacy_waiting_objects_.size();
    result.limit=!legacy_waiting_objects_.empty();
    if (include_faces) for (const auto& [id,entry]:objects_) for (std::size_t face=0;face<entry.face_legacy_materials.size();++face) {
        const auto& material_id=entry.face_legacy_materials[face];
        if (std::none_of(material_id.begin(),material_id.end(),[](auto b){return b!=0;})) continue;
        ++result.faces;
        if (face<entry.surfaces.size() && entry.surfaces[face].model==material::SurfaceModel::pbr) continue;
        const auto found=legacy_materials_.find(material_id);
        if (found==legacy_materials_.end() || !found->second.asset.status().final()) ++result.unresolved_faces;
    }
    for (const auto& [id,resource]:legacy_materials_) {
        if (resource.asset.status().final()) ++result.ready;
        else if (resource.asset.status().needs_poll()) ++result.pending;
        else ++result.failed;
    }
    return result;
}
std::size_t WorldScene::ready_mesh_instances(const Renderer& renderer) const {
    return std::count_if(objects_.begin(),objects_.end(),[&](const auto& entry) {
        return entry.second.streamed_mesh && renderer.mesh_ready(entry.second.instance.mesh);
    });
}
std::vector<Instance> WorldScene::instances() const {
    std::vector<Instance> result; result.reserve(terrain_.size()+objects_.size());
    for (const auto& [id,entry] : terrain_) result.push_back(entry.instance);
    for (const auto& [id,entry] : objects_) result.push_back(entry.instance);
    return result;
}
std::span<const Instance* const> WorldScene::instance_refs() {
    if(instance_refs_topology_==object_topology_)return instance_refs_;
    instance_refs_.clear(); instance_refs_.reserve(terrain_.size()+objects_.size());
    for (const auto& [id,entry]:terrain_) instance_refs_.push_back(&entry.instance);
    for (const auto& [id,entry]:objects_) instance_refs_.push_back(&entry.instance);
    instance_refs_topology_=object_topology_;
    return instance_refs_;
}
}
