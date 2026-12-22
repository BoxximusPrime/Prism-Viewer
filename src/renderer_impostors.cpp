#include "renderer_impostors.h"
#include <algorithm>
#include <cmath>
#include <cfloat>
#include <utility>

namespace prism {
using namespace DirectX;
namespace {
float distance(XMFLOAT3 a,XMFLOAT3 b) {return XMVectorGetX(XMVector3Length(XMLoadFloat3(&a)-XMLoadFloat3(&b)));}
bool finite(XMFLOAT3 p) {return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);}
}

std::span<const SceneId> Renderer::impostor_avatars() const {
    return max_full_avatars_ && impostors_ ? std::span<const SceneId>(impostors_->avatars) : std::span<const SceneId>{};
}
std::span<const SceneId> Renderer::impostor_refreshes() const {
    return max_full_avatars_ && impostors_ ? std::span<const SceneId>(impostors_->refreshes) : std::span<const SceneId>{};
}
InstanceView Renderer::prepare_impostors(InstanceView source,const Camera& camera,double seconds,const FrameLighting* lighting) {
    impostor_counts_={};
    if(!impostors_ && !max_full_avatars_)return source;
    if(!impostors_)impostors_=std::make_unique<ImpostorState>();
    auto& state=*impostors_;
    const bool layout_followed=std::exchange(state.layout_valid,false);
    state.instances.clear();state.quads.clear();state.updates.clear();state.avatars.clear();state.refreshes.clear();
    state.suppressed.assign(source.size(),false);state.capture.assign(source.size(),-1);
    if(!max_full_avatars_ && state.entries.empty() && state.spares.empty()) {state.groups.clear();return source;}
    const bool epoch_changed=state.epoch!=(lighting ? lighting->epoch : 0);
    const auto light=lighting ? lighting->environment.sun_direction : DirectX::XMFLOAT3{};
    const bool changed=epoch_changed || state.width!=width_ || state.height!=height_ ||
        state.lit!=bool(lighting) || state.probes!=bool(lighting && lighting->reflection_probes) || state.shadows!=shadow_mode_;
    state.epoch=lighting ? lighting->epoch : 0;state.width=width_;state.height=height_;state.lit=bool(lighting);
    state.probes=lighting && lighting->reflection_probes;state.shadows=shadow_mode_;state.light=light;
    if(changed)for(auto& [id,entry]:state.entries)entry.valid=false;
    if(epoch_changed)state.groups.clear();
    using Group=ImpostorState::Group;
    auto& groups=state.groups;
    const bool steady=impostor_steady_;
    // The camera turning or travelling fast: on any frame of the last 0.15 s, since a pointer moves it on some
    // frames and not on others.
    if(const double dt=seconds-state.camera_seconds;dt>0 && dt<1) {
        const float turn=std::abs(std::remainder(camera.yaw-state.camera_yaw,XM_2PI))+std::abs(camera.pitch-state.camera_pitch);
        if(turn>.5*dt || distance(camera.position,state.camera_position)>4*dt)state.camera_moved=seconds;
    }
    state.camera_position=camera.position;state.camera_yaw=camera.yaw;state.camera_pitch=camera.pitch;state.camera_seconds=seconds;
    const bool fast=steady && seconds>=state.camera_moved && seconds-state.camera_moved<.15,moving=fast && impostor_settle_;
    // A capture's texture given up, for the next avatar that wants that size (ImpostorState::spares).
    const auto release=[&](ImpostorState::Entry& entry) {
        if(entry.texture==no_texture)return;
        state.spares.push_back({entry.texture,entry.bytes,entry.resolution,entry.depth,entry.color,entry.target});
        entry.texture=no_texture;entry.target=nullptr;entry.depth=nullptr;entry.color=nullptr;entry.valid=false;entry.bytes=0;entry.resolution=0;
    };
    const auto drop_spare=[&] {
        if(state.spares.empty() || !try_remove_texture(state.spares.front().texture))return false;
        state.bytes-=state.spares.front().bytes;state.spares.erase(state.spares.begin());return true;
    };
    const auto view=camera_view(camera),projection=camera_projection(camera,width_,height_),vp=view*projection;
    const ViewFrustum frustum(vp,camera);
    // What one part, at place i of the list, tells its avatar's group.
    const auto examine=[&](Group& group,std::size_t part_index,std::size_t i) {
        const auto& object=source[i];
        group.root=object.avatar_root;group.rotation=object.avatar_rotation;group.self|=object.avatar_self;
        group.own=object.avatar_own;group.animesh_object=object.animesh_object;
        if(part_index==group.parts.size()) {group.parts.emplace_back();group.dirty=true;group.content=state.next_content++;}
        auto& part=group.parts[part_index];
        const bool content_changed=part.id!=object.id || part.identity!=object.render_identity || part.revision!=object.content_revision || part.mesh!=object.mesh;
        const bool ready=mesh_ready(object.mesh) && object.render_identity && object.content_revision;
        const bool geometry_changed=part.mesh!=object.mesh || part.ready!=ready;
        if(content_changed || geometry_changed || !object.render_identity || !object.content_revision) {
            const bool was_visible=part.visible;
            part.id=object.id;part.identity=object.render_identity;part.revision=object.content_revision;part.mesh=object.mesh;
            part.ready=ready;
            part.visible=false;
            if(has_mesh(object.mesh)) {
                const auto& mesh=*meshes_[std::uint32_t(object.mesh)].mesh;
                for(std::size_t face=0;face<mesh.sections.size();++face)
                    part.visible|=mesh.sections[face].index_count && (face>=object.faces.size() || !(object.faces[face].hidden || object.faces[face].invisible));
            }
            if(geometry_changed || part.visible!=was_visible) {group.dirty=true;part.bounds_valid=false;}
        }
        if(content_changed || !object.render_identity || !object.content_revision) {
            part.textures.clear();
            for(const auto& face:object.faces) {
                if(face.hidden || face.invisible)continue;
                if(face.texture!=no_texture)part.textures.emplace_back(face.texture,texture_ready(face.texture));
                if(face.surface)for(const auto& texture:face.surface->textures)
                    if(texture.present && texture.handle!=no_texture)part.textures.emplace_back(texture.handle,texture_ready(texture.handle));
            }
            std::sort(part.textures.begin(),part.textures.end());
            part.textures.erase(std::unique(part.textures.begin(),part.textures.end()),part.textures.end());
            group.dependencies_dirty=true;group.content=state.next_content++;
        } else if(group.textures_dirty) {
            // A texture event changes image readiness, not geometry or skin bounds.
            for(auto& [handle,was_ready]:part.textures)if(const bool now_ready=texture_ready(handle);now_ready!=was_ready) {
                was_ready=now_ready;group.content=state.next_content++;
            }
        }
        if(selection_.root && object.selection==selection_)group.geometry=true;
        if(!part.visible) {group.ready&=part.ready;return;}
        const std::array<float,13> transform{object.position.x-group.root.x,object.position.y-group.root.y,object.position.z-group.root.z,
            object.scale.x,object.scale.y,object.scale.z,object.rotation.x,object.rotation.y,object.rotation.z,object.rotation.w,
            object.yaw,float(object.use_rotation),object.animated ? float(seconds) : 0};
        if(!part.bounds_valid || part.transform!=transform || part.skin!=object.skin) {
            part.transform=transform;part.skin=object.skin;group.dirty=true;
            const auto bounds=streaming_bounds(object);
            part.bounds_valid=bounds.known && finite(bounds.center) && std::isfinite(bounds.radius);
            if(has_mesh(object.mesh)) {
                const auto& mesh=*meshes_[std::uint32_t(object.mesh)].mesh;
                part.bounds_valid&=bool(object.skin)==bool(mesh.weights);
                if(object.skin)part.bounds_valid&=object.skin->palette && object.skin->palette->size()>=mesh.palette_size &&
                    object.skin->section_centers.size()==mesh.sections.size() && valid_palette(*object.skin) && valid_morph_weights(object.skin->morph_weights);
            }
            const auto center=XMLoadFloat3(&bounds.center)-XMLoadFloat3(&group.root),radius=XMVectorReplicate(bounds.radius);
            XMStoreFloat3(&part.minimum,center-radius);XMStoreFloat3(&part.maximum,center+radius);
        }
        group.ready&=part.ready && part.bounds_valid;
    };
    // Reading every part of every avatar to learn that nothing had changed was 0.8 ms of every frame in a crowd
    // (21,000 instances, 70 avatars). The scene's list says which places changed since its last update
    // (SceneLayout): while no instance has arrived, left or moved in it, a group's parts are where they were, and
    // a group none of whose parts changed is as it was left. One with a part not ready, a texture event or a
    // selection to look for is gone through as before.
    const auto* layout=source.layout();
    const bool unmoved=impostor_groups_ && layout && layout_followed && !epoch_changed && !selection_.root &&
        layout->serial==state.layout_serial && layout->update==state.layout_update+1 && layout->changed.size()==source.size();
    if(layout) {state.layout_valid=true;state.layout_serial=layout->serial;state.layout_update=layout->update;}
    if(unmoved) {
        for(auto& [id,g]:groups) {
            bool changed=!g.parts_ready || g.textures_dirty || g.parts.size()!=g.objects.size();
            for(std::size_t part=0;part<g.objects.size() && !changed;++part)changed=layout->changed[g.objects[part]]!=0;
            g.was_full=g.full;g.was_shown=g.shown;g.shown=false;g.geometry=g.away=g.visible=g.full=g.urgent=g.dirty=false;g.resolution=64;
            if(!changed) {g.ready=true;g.self=g.self_parts;continue;}
            g.self=false;g.ready=true;
            for(std::size_t part=0;part<g.objects.size();++part)examine(g,part,g.objects[part]);
            g.parts_ready=g.ready;g.self_parts=g.self;
        }
    } else {
        for(auto& [id,g]:groups) {
            g.objects.clear();g.was_full=g.full;g.was_shown=g.shown;g.shown=false;g.self=g.geometry=g.away=g.visible=g.full=g.urgent=g.dirty=false;g.ready=true;g.resolution=64;
        }
        Group* last_group=nullptr; // an avatar's parts are consecutive: one lookup for each avatar, not each part
        for(std::size_t i=0;i<source.size();++i) {
            const auto& object=source[i];if(!object.avatar || object.hud || object.impostor)continue;
            if(!last_group || last_group->id!=object.avatar) {last_group=&groups[object.avatar];last_group->id=object.avatar;}
            const auto part_index=last_group->objects.size();last_group->objects.push_back(i);
            examine(*last_group,part_index,i);
        }
        for(auto& [id,g]:groups) {g.parts_ready=g.ready;g.self_parts=g.self;}
    }
    std::erase_if(groups,[](const auto& item){return item.second.objects.empty();});
    // RLV's plain textures came, went or changed: the captures of Animesh objects show others now.
    if(const auto& vision=vision_frame_;vision.blank!=state.blank || vision.blank_texture!=state.blank_texture) {
        state.blank=vision.blank;state.blank_texture=vision.blank_texture;
        for(auto& [id,g]:groups)if(g.animesh_object)g.content=state.next_content++;
    }
    std::vector<Group*> ranked,beside;
    std::uint64_t away=0;
    for(auto& [id,group]:groups) {
        if(group.parts.size()!=group.objects.size()) {
            group.parts.resize(group.objects.size());group.dirty=true;group.dependencies_dirty=true;group.content=state.next_content++;
        }
        if(group.dependencies_dirty) {
            group.textures.clear();
            for(const auto& part:group.parts)for(const auto& [handle,ready]:part.textures)group.textures.push_back(handle);
            std::sort(group.textures.begin(),group.textures.end());
            group.textures.erase(std::unique(group.textures.begin(),group.textures.end()),group.textures.end());
            group.dependencies_dirty=false;
        }
        group.textures_dirty=false;
        if(group.dirty) {
            auto minimum=XMVectorReplicate(FLT_MAX),maximum=XMVectorReplicate(-FLT_MAX);
            for(const auto& part:group.parts)if(part.visible && part.bounds_valid) {
                minimum=XMVectorMin(minimum,XMLoadFloat3(&part.minimum));maximum=XMVectorMax(maximum,XMLoadFloat3(&part.maximum));
            }
            XMStoreFloat3(&group.minimum,minimum);XMStoreFloat3(&group.maximum,maximum);++impostor_counts_.bounds_rebuilt;
        } else ++impostor_counts_.bounds_reused;
        if(group.minimum.x>group.maximum.x)continue;
        const auto minimum=XMLoadFloat3(&group.minimum)+XMLoadFloat3(&group.root),maximum=XMLoadFloat3(&group.maximum)+XMLoadFloat3(&group.root);
        XMFLOAT4 sphere;XMStoreFloat4(&sphere,(minimum+maximum)*.5f);sphere.w=XMVectorGetX(XMVector3Length(maximum-minimum))*.5f;
        group.visible=frustum.intersects(sphere);
        if(!group.visible) {
            group.waiting=group.near_since=group.visible_since=-1;
            // Out of view, an avatar was neither full nor cached, so it was posed every frame as a full
            // one is: 19 to 26 of 89 in a club (2026-11-14), each giving every part a new skin for the
            // draw to take in. It is scheduled as a cached one instead: its pose kept, and made again
            // five times a second. Its shadow can reach into view, so one near the camera is left alone.
            // It also keeps the capture it has and, with one, stays out of the list as it was in view (an
            // impostor casts no shadow there either): a camera turning through a crowd had each avatar's 300
            // parts enter the list as it left the view and leave it as it came back, with a new capture to make.
            if(max_full_avatars_ && !group.self) {
                if(const float range=distance(camera.position,group.root);range>6.f) {
                    state.avatars.push_back(id);state.refreshes.push_back(id);group.away=steady && !group.geometry;away+=group.away;
                } else if(steady && impostor_away_hidden_ && !group.geometry) {group.score=range;beside.push_back(&group);}
            }
            continue;
        }
        if(group.visible_since<0 || seconds<group.visible_since)group.visible_since=seconds;
        group.left=group.bottom=FLT_MAX;group.right=group.top=-FLT_MAX;
        for(float x:{group.minimum.x,group.maximum.x})for(float y:{group.minimum.y,group.maximum.y})for(float z:{group.minimum.z,group.maximum.z}) {
            const auto point=XMVector3TransformCoord(XMVectorSet(x,y,z,1)+XMLoadFloat3(&group.root),view);
            // A capture plane cannot represent geometry crossing the near plane.
            if(-XMVectorGetZ(point)<=.15f)group.geometry=true;
            const auto p=XMVector3TransformCoord(point,projection);
            group.left=std::min(group.left,XMVectorGetX(p));group.right=std::max(group.right,XMVectorGetX(p));
            group.bottom=std::min(group.bottom,XMVectorGetY(p));group.top=std::max(group.top,XMVectorGetY(p));
        }
        group.depth=-XMVectorGetZ(XMVector3TransformCoord(XMLoadFloat3(&group.root),view));
        group.pixels=std::max((group.right-group.left)*width_,(group.top-group.bottom)*height_)*.5f;
        if(!finite(group.root) || !std::isfinite(group.pixels) || group.depth<=.15f || group.pixels<=0)group.geometry=true;
        // Restore geometry under the pointer so attachment picking uses the original faces.
        for(const auto& pixel:{selection_pixel_,world_pointer_.click_pixel,world_pointer_.hover_pixel,world_pointer_.camera_pixel})if(pixel) {
            const float x=(float((*pixel)[0])+.5f)*2/width_-1,y=1-(float((*pixel)[1])+.5f)*2/height_;
            if(x>=group.left && x<=group.right && y>=group.bottom && y<=group.top)group.geometry=true;
        }
        const auto direction=XMVector3Normalize(XMLoadFloat3(&camera.position)-XMLoadFloat3(&group.root));
        XMStoreFloat3(&group.direction,direction);
        group.score=distance(camera.position,group.root);
        // A small preference for already-full avatars prevents swaps at a crowded boundary.
        if(steady ? group.was_full : !state.entries.contains(id))group.score*=.9f;
        ranked.push_back(&group);
    }
    const auto nearer=[](const Group* a,const Group* b) {
        if(a->self!=b->self)return a->self;
        return a->score!=b->score ? a->score<b->score : a->id<b->id;
    };
    std::sort(ranked.begin(),ranked.end(),nearer);
    // Those left alone near the camera for their shadows are no more than half as many as are in full in
    // view: a camera in the middle of a crowd has most of it within 6 m and behind it.
    if(const auto most=std::max<std::size_t>(1,max_full_avatars_/2);beside.size()>most) {
        std::sort(beside.begin(),beside.end(),nearer);
        for(auto i=most;i<beside.size();++i) {beside[i]->away=true;++away;state.avatars.push_back(beside[i]->id);state.refreshes.push_back(beside[i]->id);}
    }
    // While the camera moves fast no avatar joins those in full, and those that are stay until nearer ones do.
    // The last few avatars in a view that is emptying are the nearest in it, so a camera turning away from a
    // crowd took most of it through the nearest few on its way out, 300 parts into the list and out again for
    // each (2026-11-23). A second at most, for a camera that never rests.
    std::size_t taken=0;
    for(std::size_t i=0;i<ranked.size();++i) {
        auto& group=*ranked[i];const bool top=!max_full_avatars_ || group.self || i<max_full_avatars_;
        if(!top) {group.near_since=-1;continue;}
        if(group.near_since<0 || seconds<group.near_since)group.near_since=seconds;
        group.full=!moving || !max_full_avatars_ || group.self || group.was_full || seconds-group.near_since>=1;
        taken+=group.full;
    }
    for(std::size_t i=max_full_avatars_;moving && i<ranked.size() && taken<max_full_avatars_;++i)if(ranked[i]->was_full) {ranked[i]->full=true;++taken;}
    for(auto* group:ranked)if(group->full) {group->shown=true;group->waiting=-1;++impostor_counts_.full;}
    // Unseen and promoted entries retire through the renderer's normal fenced texture path.
    for(auto it=state.entries.begin();it!=state.entries.end();) {
        const auto group=groups.find(it->first);
        // An avatar keeps its capture while it is there at all. One left in the list near the camera gave
        // its capture up, then was pushed out of those few by a nearer one and had none: a camera turned
        // away from a crowd it stood in and back had 45 avatars to draw as their parts at once (a 62 ms
        // frame). So did one in full: as the view empties the last few in it are the nearest in it, so most
        // of a crowd was in full as it left the view, and 44 of 68 left with nothing (2026-11-23).
        const bool keep=max_full_avatars_ && group!=groups.end() && (steady || (group->second.visible && !group->second.full));
        if(keep) {++it;continue;}
        if(steady)release(it->second);
        else {
            if(it->second.texture!=no_texture && !try_remove_texture(it->second.texture)) {++it;continue;}
            state.bytes-=it->second.bytes;
        }
        it=state.entries.erase(it);
    }
    // Spares beyond a few, and all of them once impostors are off, go the same way.
    while(state.spares.size()>(steady && max_full_avatars_ ? 16u : 0u) && drop_spare());
    // Few enough in view for all to be in full: what is left has captures only for avatars out of view.
    if(!max_full_avatars_ || (taken==ranked.size() && !away)) {impostor_counts_.bytes=state.bytes;return source;}
    if(state.mesh==no_texture) {
        auto mesh=std::make_shared<MeshData>();mesh->name="avatar impostor";
        mesh->vertices={{{-1,-1,0},{0,0,1},{0,1}},{{1,-1,0},{0,0,1},{1,1}},{{1,1,0},{0,0,1},{1,0}},{{-1,1,0},{0,0,1},{0,0}}};
        mesh->indices={0,1,2,0,2,3,0,1,2,0,2,3};mesh->sections={{0,4,0,6},{0,4,6,6}};
        const auto handle=add_mesh(mesh);if(handle)state.mesh=*handle;
    }
    if(state.mesh==no_texture || !mesh_ready(state.mesh))return source;
    const auto budget=std::min<std::uint64_t>(128ull<<20,std::max<std::uint64_t>(8ull<<20,texture_budget_/16));
    // Those out of view count too, so that an avatar's share does not change as the camera turns.
    const auto eligible=std::uint64_t(std::count_if(ranked.begin(),ranked.end(),[&](const Group* g){return (steady || !g->full) && !g->geometry;}))+away;
    const auto per_avatar_budget=budget/std::max<std::uint64_t>(1,eligible);
    const auto fit=[&](float pixels) {
        unsigned resolution=64;while(resolution<512 && resolution<pixels*1.25f+8)resolution*=2;
        // Share the cache across the crowd instead of filling it with the first few avatars.
        while(resolution>64 && std::uint64_t(resolution)*resolution*16>per_avatar_budget)resolution/=2;
        return resolution;
    };
    std::vector<Group*> updates;
    for(auto* group:ranked) {
        // One with a part not ready has nothing to capture: what it was last captured as stays (below).
        auto& g=*group;if((g.full && !steady) || g.geometry || !g.ready)continue;
        auto& entry=state.entries[g.id];
        g.resolution=fit(g.pixels);
        // A larger size is kept until the avatar is well inside the next one down: at a boundary every small
        // move of the camera asked for another texture.
        if(steady && entry.resolution>g.resolution && fit(g.pixels*1.5f)>=entry.resolution)g.resolution=entry.resolution;
        if(g.full) {
            // One in full is captured once a second, for when it leaves the view; it is not drawn from it.
            if(const double age=seconds-entry.updated;!entry.valid || age>=1 || age<0) {g.priority=std::clamp(age,1.,5.);updates.push_back(group);}
            continue;
        }
        // Out of the nearest few in view, it is its parts until captured as it is now, as before.
        if(steady && g.was_full)entry.valid=false;
        const auto angle=XMVectorGetX(XMVector3Dot(XMLoadFloat3(&g.direction),XMLoadFloat3(&entry.direction)));
        const auto rotation=std::abs(XMVectorGetX(XMVector4Dot(XMLoadFloat4(&g.rotation),XMLoadFloat4(&entry.rotation))));
        g.urgent=!entry.valid || entry.content!=g.content || angle<.99863f || rotation<.99905f ||
            std::abs(std::remainder(camera.yaw-entry.yaw,XM_2PI))>.05236f || std::abs(camera.pitch-entry.pitch)>.05236f ||
            g.pixels>entry.pixels*1.2f || g.pixels<entry.pixels*.7f || distance(g.root,entry.root)>.5f || seconds<entry.updated ||
            (lighting && XMVectorGetX(XMVector3Dot(XMLoadFloat3(&light),XMLoadFloat3(&entry.light)))<.99985f);
        const double age=seconds-entry.updated,interval=g.pixels>=128 ? .1 : .2;
        if(g.urgent || age>=interval) {
            // First those with nothing to show, which are drawn as their parts meanwhile.
            g.priority=(!entry.valid || (steady && angle<.5f) ? 2000 : entry.content!=g.content || (steady && age>1) ? 1000 : g.urgent ? .2 : 0)+age;updates.push_back(group);
        }
    }
    std::stable_sort(updates.begin(),updates.end(),[](const Group* a,const Group* b){return a->priority>b->priority;});
    for(auto* group:updates) {
        // Two a frame keep the crowd's captures fresh. Those with nothing to show are drawn as their parts
        // until they have one, which costs far more than a capture: up to six a frame while there are any.
        if(state.updates.size()>=(steady && group->priority>=2000 ? 6u : 2u))break;
        auto& g=*group;auto& entry=state.entries[g.id];
        if(entry.texture!=no_texture && entry.resolution!=g.resolution) {
            if(steady)release(entry);
            else {
                if(!try_remove_texture(entry.texture))continue;
                entry.texture=no_texture;entry.target=nullptr;entry.depth=nullptr;entry.color=nullptr;entry.valid=false;
                state.bytes-=entry.bytes;entry.bytes=0;entry.resolution=0;
            }
        }
        if(entry.texture==no_texture && steady) {
            const auto spare=std::find_if(state.spares.begin(),state.spares.end(),[&](const auto& s){return s.resolution==g.resolution;});
            if(spare!=state.spares.end()) {
                entry.texture=spare->texture;entry.bytes=spare->bytes;entry.resolution=spare->resolution;
                entry.depth=spare->depth;entry.color=spare->color;entry.target=spare->target;state.spares.erase(spare);
            } else while(state.bytes+std::uint64_t(g.resolution)*g.resolution*16>budget && drop_spare());
        }
        if(entry.texture==no_texture) {
            std::lock_guard lock(resources_); // a texture slot; the application thread may be adding one
            const auto bytes=std::uint64_t(g.resolution)*g.resolution*16;
            if(state.bytes+bytes>budget || !can_admit_texture(bytes))continue;
            auto slot=std::find_if(textures_.begin(),textures_.end(),[](const auto& s){return !s.texture;});
            const auto index=unsigned(slot-textures_.begin());
            if(slot==textures_.end()) {if(textures_.size()>=texture_capacity_)continue;textures_.emplace_back();}
            GpuTexture gpu;gpu.bytes=std::uint64_t(g.resolution)*g.resolution*8;
            gpu.texture=device_->createTexture(nvrhi::TextureDesc().setWidth(g.resolution).setHeight(g.resolution).setFormat(nvrhi::Format::RGBA16_FLOAT)
                .setIsRenderTarget(true).setDebugName("avatar impostor color").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
            auto depth=device_->createTexture(nvrhi::TextureDesc().setWidth(g.resolution).setHeight(g.resolution).setFormat(nvrhi::Format::D32S8)
                .setIsRenderTarget(true).setDebugName("avatar impostor depth").enableAutomaticStateTracking(nvrhi::ResourceStates::DepthWrite));
            if(!gpu.texture || !depth)continue;
            auto target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(gpu.texture).setDepthAttachment(depth));
            if(!target)continue;
            gpu.allocation_bytes=device_->getTextureMemoryRequirements(gpu.texture).size+device_->getTextureMemoryRequirements(depth).size;
            if(state.bytes+gpu.allocation_bytes>budget || !can_admit_texture(gpu.allocation_bytes))continue;
            gpu.ready=true;entry.bytes=gpu.allocation_bytes;entry.color=gpu.texture;
            live_texture_bytes_+=gpu.bytes;live_texture_allocation_bytes_+=gpu.allocation_bytes;if(!textures_[index].texture)++live_textures_;textures_[index].texture=std::move(gpu);
            entry.texture=(std::uint64_t(textures_[index].generation)<<32)|index;entry.depth=depth;entry.target=target;
            entry.resolution=g.resolution;state.bytes+=entry.bytes;
        }
        if(entry.quad.faces.empty() || entry.quad.faces[0].texture!=entry.texture) {
            // Another texture is new content for the same quad: one that kept no identity took a new place
            // among the quads, and the draw matched every object for it.
            if(!steady || !entry.quad.id)entry.quad.id=entry.quad.render_identity=0xffff000000000000ull|state.next_identity++;
            ++entry.quad.content_revision;entry.quad.mesh=state.mesh;entry.quad.impostor=true;
            entry.quad.faces.resize(2);
            for(auto& face:entry.quad.faces) {face.texture=entry.texture;face.impostor=true;}
            entry.quad.faces[0].alpha_mask=true;entry.quad.faces[0].alpha_cutoff=.995f;
            entry.quad.faces[1].alpha_blend=true;
        }
        const float cx=(g.left+g.right)*.5f,cy=(g.bottom+g.top)*.5f;
        // Transparent padding keeps filtering away from the wrapped texture border.
        const float half_x=(g.right-g.left)*.5f*float(g.resolution)/(g.resolution-8);
        const float half_y=(g.top-g.bottom)*.5f*float(g.resolution)/(g.resolution-8);
        auto crop=XMMatrixIdentity();crop.r[0]=XMVectorSet(1/half_x,0,0,0);crop.r[1]=XMVectorSet(0,1/half_y,0,0);
        crop.r[3]=XMVectorSet(-cx/half_x,-cy/half_y,0,1);XMStoreFloat4x4(&entry.projection,vp*crop);
        const auto inverse=XMMatrixInverse(nullptr,view);
        const float px=XMVectorGetX(projection.r[0]),py=XMVectorGetY(projection.r[1]);
        // shortcut: cached depth is planar; use depth reprojection if intersecting silhouettes need higher fidelity.
        XMStoreFloat3(&entry.quad.position,XMVector3TransformCoord(XMVectorSet(cx*g.depth/px,cy*g.depth/py,-g.depth,1),inverse));
        entry.quad.scale={half_x*g.depth/px,half_y*g.depth/py,1};entry.quad.use_rotation=true;
        XMStoreFloat4(&entry.quad.rotation,XMQuaternionRotationMatrix(inverse));
        entry.root=g.root;entry.rotation=g.rotation;entry.direction=g.direction;entry.light=light;
        entry.yaw=camera.yaw;entry.pitch=camera.pitch;entry.pixels=g.pixels;entry.content=g.content;
        entry.updated=seconds;entry.valid=true;
        for(const auto index:g.objects)state.capture[index]=int(state.updates.size());
        state.updates.push_back(&entry);g.urgent=false;
        state.refreshes.push_back(g.id);
    }
    state.quads.reserve(ranked.size());
    // One that comes into view with no capture to show waits for one out of the list, a third of a second at
    // most, where it was drawn as its parts meanwhile: a camera that came back to a crowd from its other side
    // had 28 at once, 13,000 instances where there had been 6,000 and frames of 23 to 59 ms until, six a
    // frame, they were captured (2026-11-23). One that was on screen the frame before is never left out.
    const auto parts=[&](Group& g,bool capturable) {
        if(steady && impostor_defer_ && capturable && !g.was_shown && g.ready && !g.geometry) {
            if(g.waiting<0 || seconds<g.waiting)g.waiting=seconds;
            if(seconds-g.waiting<.3) {for(const auto index:g.objects)state.suppressed[index]=true;++impostor_counts_.pending;return;}
        }
        g.shown=true;g.waiting=-1;++impostor_counts_.fallbacks;
    };
    const auto facing=XMQuaternionRotationMatrix(XMMatrixInverse(nullptr,view));
    for(auto* group:ranked) {
        auto& g=*group;if(g.full)continue;
        const auto found=g.geometry ? state.entries.end() : state.entries.find(g.id);
        if(found==state.entries.end() || !found->second.valid) {parts(g,true);continue;}
        const auto& entry=found->second;
        // Refresh pressure must not turn a crowded scene back into full geometry, and neither must a change:
        // an avatar whose content changed (a texture arriving, a part put on) or with a part not yet ready
        // was drawn as its parts until it was captured again, a frame or three later, and its 300 parts
        // entering and leaving the list had the draw match every object on a quarter of the frames in a
        // crowd (2026-11-23). It stays as it was last captured; it is next in line for a capture.
        // A part that never becomes ready (a mesh that cannot be had) must not leave a still picture.
        if(!g.ready || entry.content!=g.content) {
            // The two seconds run from its coming into view: one that came back with a mesh on its way (a
            // nearer camera asks for a higher level of detail) had a capture older than that at once.
            if(!impostor_keep_stale_ || (!g.ready && seconds-std::max(entry.updated,g.visible_since)>2)) {parts(g,false);continue;}
            ++impostor_counts_.stale;
        }
        // One captured from far round the avatar (the camera came back to it from the other side) is a card
        // seen from its edge: its parts until it is captured, which is before the others.
        // While the camera moves fast one already on screen keeps its card, turned to face the camera, until it
        // is captured: a camera flown 50 m through a crowd in half a second went round 20 avatars faster than
        // six a frame are captured, and they were their parts, 10,000 instances and 20 to 29 ms of render
        // thread a frame (2026-11-23).
        const bool turned=steady && XMVectorGetX(XMVector3Dot(XMLoadFloat3(&g.direction),XMLoadFloat3(&entry.direction)))<.5f;
        if(turned && !(fast && impostor_defer_ && g.was_shown)) {parts(g,true);continue;}
        auto quad=entry.quad;
        if(turned)XMStoreFloat4(&quad.rotation,facing);
        XMStoreFloat3(&quad.position,XMLoadFloat3(&quad.position)+XMLoadFloat3(&g.root)-XMLoadFloat3(&entry.root));
        quad.avatar_own=g.own; // hidden with the rest of the agent's own (RLV's @showself)
        if(silhouette(g.root,g.own || g.animesh_object))quad.color={0,0,0};
        state.quads.push_back(std::move(quad));for(const auto index:g.objects)state.suppressed[index]=true;
        state.avatars.push_back(g.id);
        ++impostor_counts_.cached;g.shown=true;g.waiting=-1;
    }
    // One without a capture (it was never in view with every part ready) is out of
    // the list as well. In the list it was skinned and drawn into the shadow maps in full, which an avatar in
    // view beyond the nearest few never is: a camera turned away from a crowd of 57 drew 39 of them there,
    // 26.8 M shadow triangles against 6.0 M facing them (2026-11-23).
    if(away)for(const auto& [id,g]:groups)if(g.away) {
        const auto found=state.entries.find(id);const bool captured=found!=state.entries.end() && found->second.valid;
        if(!captured && !impostor_away_hidden_)continue;
        if(captured) {
            auto quad=found->second.quad;
            XMStoreFloat3(&quad.position,XMLoadFloat3(&quad.position)+XMLoadFloat3(&g.root)-XMLoadFloat3(&found->second.root));
            quad.avatar_own=g.own; // hidden with the rest of the agent's own (RLV's @showself)
            if(silhouette(g.root,g.own || g.animesh_object))quad.color={0,0,0};
            state.quads.push_back(std::move(quad));++impostor_counts_.held;
        }
        for(const auto index:g.objects)state.suppressed[index]=true;
        ++impostor_counts_.away;
    }
    // Only selected captures need original geometry beyond this point. The list keeps its places from
    // frame to frame: what is drawn in full, then the quads in the order they were made, then the parts
    // of this frame's captures, which are other avatars every frame. Left where they stood, those parts
    // moved every place after them, and the draw matched every object again each frame (Renderer::draw
    // matches a list whose head is last frame's without walking it).
    if(impostor_capture_tail_)std::sort(state.quads.begin(),state.quads.end(),[](const Instance& a,const Instance& b){return a.id<b.id;});
    state.placed_suppressed.clear();state.placed_capture.clear();
    for(std::size_t i=0;i<source.size();++i)if(!state.suppressed[i] || (!impostor_capture_tail_ && state.capture[i]>=0)) {
        state.instances.push_back(&source[i]);state.placed_suppressed.push_back(state.suppressed[i]);state.placed_capture.push_back(state.capture[i]);
    }
    for(const auto& quad:state.quads)state.instances.push_back(&quad);
    state.placed_suppressed.resize(state.instances.size(),false);state.placed_capture.resize(state.instances.size(),-1);
    if(impostor_capture_tail_)for(std::size_t i=0;i<source.size();++i)if(state.suppressed[i] && state.capture[i]>=0) {
        state.instances.push_back(&source[i]);state.placed_suppressed.push_back(true);state.placed_capture.push_back(state.capture[i]);
    }
    state.suppressed.swap(state.placed_suppressed);state.capture.swap(state.placed_capture);
    impostor_counts_.captures=unsigned(state.updates.size());impostor_counts_.bytes=state.bytes;
    return InstanceView(std::span<const Instance* const>(state.instances));
}
}
