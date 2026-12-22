#include "world_scene.h"
#include <algorithm>
#include <cmath>

namespace prism::world {
std::optional<WorldScene::CommerceSelection> WorldScene::object_commerce(SceneId id,std::uint64_t identity) const {
    const auto found=objects_.find(id);
    if(!active_ || found==objects_.end())return {};
    const auto& entry=found->second;
    if(entry.commerce.part.id==session::Uuid{} || !entry.instance.selection.root ||
       (identity && entry.instance.render_identity!=identity))return {};
    // By scene id: a local id names the prim only in the first region the world saw.
    const auto root=objects_.find(entry.instance.selection.root);
    if(root==objects_.end() || root->second.commerce.part!=entry.commerce.root ||
       root->second.instance.selection!=entry.instance.selection)return {};
    return CommerceSelection{entry.commerce,entry.instance.selection};
}

std::vector<area_search::Object> WorldScene::area_objects(const DirectX::XMFLOAT3& center,float radius) const {
    std::vector<area_search::Object> out;
    if(!active_)return out;
    const float range=radius*radius;
    for(const auto& [id,entry]:objects_) {
        // A root is the prim its linkset's commerce names as the root; worn prims, avatars and HUDs are left out.
        if(avatar_scene_id(id) || entry.instance.avatar || entry.instance.hud || !entry.instance.selection.root ||
           entry.commerce.part.id==session::Uuid{} || entry.commerce.part!=entry.commerce.root)continue;
        const auto& p=entry.instance.position;
        const float dx=p.x-center.x,dy=p.y-center.y,dz=p.z-center.z,d=dx*dx+dy*dy+dz*dz;
        if(d>range)continue;
        out.push_back({entry.instance.selection,entry.commerce.root,std::sqrt(d),entry.own_flags});
    }
    return out;
}

std::optional<SelectionKey> WorldScene::object_selection(const session::Uuid& id) const {
    if(!active_ || id==session::Uuid{})return {};
    for(const auto& [scene,entry]:objects_)
        if((entry.commerce.part.id==id || entry.commerce.root.id==id) && !entry.instance.avatar && !entry.instance.hud && entry.instance.selection.root)
            return entry.instance.selection;
    return {};
}
std::vector<SelectionKey> WorldScene::local_selections(std::uint64_t region,std::span<const std::uint32_t> locals) const {
    std::vector<SelectionKey> out;
    if(!active_ || locals.empty())return out;
    std::vector<std::uint32_t> wanted(locals.begin(),locals.end());std::sort(wanted.begin(),wanted.end());
    for(const auto& [scene,entry]:objects_) {
        const auto& part=entry.commerce.part;
        if(part.region!=region || entry.instance.avatar || entry.instance.hud || !entry.instance.selection.root)continue;
        if(std::binary_search(wanted.begin(),wanted.end(),part.local))out.push_back(entry.instance.selection);
    }
    std::sort(out.begin(),out.end(),[](const SelectionKey& a,const SelectionKey& b){return std::tie(a.root,a.lifetime,a.epoch)<std::tie(b.root,b.lifetime,b.epoch);});
    out.erase(std::unique(out.begin(),out.end()),out.end());
    return out;
}
std::vector<session::Uuid> WorldScene::linkset_prims(SceneId prim) const {
    std::vector<session::Uuid> out;
    const auto found=objects_.find(prim);
    if(!active_ || !prim || found==objects_.end() || !found->second.instance.selection.root)return out;
    const auto key=found->second.instance.selection;
    for(const auto& [scene,entry]:objects_)
        if(entry.instance.selection==key && entry.commerce.part.id!=session::Uuid{} && !entry.instance.avatar && !entry.instance.hud)
            out.push_back(entry.commerce.part.id);
    return out;
}
bool WorldScene::has_prim(const session::Uuid& id) const {
    if(!active_ || id==session::Uuid{})return false;
    if(prim_ids_) {const auto found=prim_ids_->lower_bound({id,0});return found!=prim_ids_->end() && found->first==id;}
    for(const auto& [scene,entry]:objects_)if(entry.commerce.part.id==id)return true;
    return false;
}
void WorldScene::index_prims() const {
    if(prim_ids_)return;
    std::vector<std::pair<session::Uuid,SceneId>> ids;ids.reserve(objects_.size());
    for(const auto& [scene,entry]:objects_)if(entry.commerce.part.id!=session::Uuid{})ids.emplace_back(entry.commerce.part.id,scene);
    std::ranges::sort(ids); // a set is made from sorted ones without a search for each
    prim_ids_.emplace(ids.begin(),ids.end());
}
session::Uuid WorldScene::linkset_root(const session::Uuid& id) const {
    if(!active_ || id==session::Uuid{})return {};
    index_prims();
    for(auto it=prim_ids_->lower_bound({id,0});it!=prim_ids_->end() && it->first==id;++it)
        if(const auto entry=objects_.find(it->second);entry!=objects_.end() && !entry->second.instance.avatar && !entry->second.instance.hud && entry->second.instance.selection.root)
            return entry->second.commerce.root.id;
    return {};
}
std::optional<WorldScene::ObjectFrame> WorldScene::prim_frame(const session::Uuid& id) const {
    if(!active_ || id==session::Uuid{})return {};
    index_prims();
    for(auto it=prim_ids_->lower_bound({id,0});it!=prim_ids_->end() && it->first==id;++it) {
        const auto entry=objects_.find(it->second);
        if(entry==objects_.end() || entry->second.instance.avatar || entry->second.instance.hud)continue;
        const auto& p=entry->second.instance.position;const auto& s=entry->second.instance.scale;
        const float size=std::sqrt(s.x*s.x+s.y*s.y+s.z*s.z);
        if(std::isfinite(p.x+p.y+p.z+size))return ObjectFrame{p,size,{it->second,entry->second.lifetime},p};
    }
    return {};
}
std::optional<WorldScene::PrimPlace> WorldScene::prim_place(const session::Uuid& id) const {
    if(!active_ || id==session::Uuid{})return {};
    index_prims();
    for(auto it=prim_ids_->lower_bound({id,0});it!=prim_ids_->end() && it->first==id;++it) {
        const auto found=objects_.find(it->second);if(found==objects_.end())continue;
        const auto& entry=found->second;const auto& instance=entry.instance;
        if(instance.avatar_preview || instance.shadow_only)continue;
        PrimPlace out;out.root=entry.commerce.root.id;out.part=entry.commerce.part;out.hud=instance.hud;
        const auto& p=instance.skin && instance.avatar && !instance.flexible ? instance.avatar_root : instance.position;
        out.position={p.x,-p.z,p.y};
        if(instance.avatar || instance.hud)if(const auto content=avatar_content_.find(it->second);content!=avatar_content_.end()) {
            // Animesh is drawn on an avatar of its own, named by its root: worn when it names a wearer, else in the world.
            const auto& source=*content->second.content;
            out.wearer=source.wearer!=session::Uuid{} ? source.wearer : source.avatar_id==out.root ? session::Uuid{} : source.avatar_id;
        }
        return out;
    }
    return {};
}
session::CommerceObject WorldScene::prim_object(SceneId scene) const {
    const auto found=objects_.find(scene);return active_ && found!=objects_.end() ? found->second.commerce.part : session::CommerceObject{};
}
std::optional<Vec3> WorldScene::prim_hit(SceneId scene,const DirectX::XMFLOAT3& origin,const DirectX::XMFLOAT3& direction) const {
    using namespace DirectX;
    const auto found=objects_.find(scene);
    if(!active_ || found==objects_.end())return {};
    const auto& instance=found->second.instance;
    if(instance.hud || (instance.skin && !instance.flexible))return {};
    // The ray in the prim's own axes, against its box.
    const auto turn=instance.use_rotation ? XMQuaternionConjugate(XMLoadFloat4(&instance.rotation)) : XMQuaternionRotationRollPitchYaw(0,-instance.yaw,0);
    XMFLOAT3 from,way;
    XMStoreFloat3(&from,XMVector3Rotate(XMLoadFloat3(&origin)-XMLoadFloat3(&instance.position),turn));
    XMStoreFloat3(&way,XMVector3Rotate(XMLoadFloat3(&direction),turn));
    const float start[3]{from.x,from.y,from.z},step[3]{way.x,way.y,way.z},half[3]{instance.scale.x*.5f,instance.scale.y*.5f,instance.scale.z*.5f};
    float enter=0,leave=INFINITY;
    for(unsigned i=0;i<3;++i) {
        if(std::abs(step[i])<1e-6f) {if(std::abs(start[i])>half[i]+.01f)return {};continue;}
        const float a=(-half[i]-start[i])/step[i],b=(half[i]-start[i])/step[i];
        enter=std::max(enter,std::min(a,b));leave=std::min(leave,std::max(a,b));
    }
    if(!(enter<=leave) || !std::isfinite(enter))return {};
    const float x=origin.x+direction.x*enter,y=origin.y+direction.y*enter,z=origin.z+direction.z*enter;
    return Vec3{x,-z,y};
}
// An entry of objects_ gets, changes or loses its id on the grid (null for none): the index, when there is one, follows.
void WorldScene::name_prim(SceneId scene,const session::Uuid& was,const session::Uuid& now) {
    if(!prim_ids_ || was==now)return;
    if(was!=session::Uuid{})prim_ids_->erase({was,scene});
    if(now!=session::Uuid{})prim_ids_->emplace(now,scene);
}

std::optional<WorldScene::ObjectFrame> WorldScene::object_frame(const SelectionKey& key) const {
    if(!active_ || !key.root)return {};
    // Each prim counts as the sphere around its box; the frame is centred on the box around those, wide enough for all.
    struct Part {DirectX::XMFLOAT3 at;float radius;};
    std::vector<Part> parts;
    ObjectFrame frame;
    DirectX::XMFLOAT3 low{INFINITY,INFINITY,INFINITY},high{-INFINITY,-INFINITY,-INFINITY};
    for(const auto& [id,entry]:objects_) {
        const auto& instance=entry.instance;
        if(instance.selection!=key || instance.avatar || instance.hud)continue;
        const auto& p=instance.position;const auto& s=instance.scale;
        const float r=.5f*std::sqrt(s.x*s.x+s.y*s.y+s.z*s.z);
        if(!std::isfinite(p.x+p.y+p.z+r))continue;
        parts.push_back({p,r});
        low={std::min(low.x,p.x-r),std::min(low.y,p.y-r),std::min(low.z,p.z-r)};
        high={std::max(high.x,p.x+r),std::max(high.y,p.y+r),std::max(high.z,p.z+r)};
        if(id==key.root){frame.anchor=CameraAnchor{id,entry.lifetime};frame.origin=p;}
    }
    if(parts.empty())return {};
    frame.center={(low.x+high.x)*.5f,(low.y+high.y)*.5f,(low.z+high.z)*.5f};
    for(const auto& part:parts) {
        const float dx=part.at.x-frame.center.x,dy=part.at.y-frame.center.y,dz=part.at.z-frame.center.z;
        frame.radius=std::max(frame.radius,std::sqrt(dx*dx+dy*dy+dz*dz)+part.radius);
    }
    return frame;
}

std::optional<session::Touch> WorldScene::world_touch(SceneId id,std::uint64_t identity,const session::TouchSurface& surface) const {
    const auto found=objects_.find(id);
    if(!active_ || found==objects_.end())return {};
    const auto& entry=found->second;
    if(entry.instance.hud || entry.instance.render_identity!=identity || !entry.instance.touchable)return {};
    session::Touch touch;
    touch.local_id=std::uint32_t(entry.instance.selection_object ? entry.instance.selection_object : id);
    touch.object=entry.touch_object;
    touch.surface=surface;
    return touch;
}

std::optional<session::AttachmentItem> WorldScene::attachment_detach_item(SceneId id,const session::Uuid& self) const {
    const auto found=avatar_content_.find(id);
    if(!active_ || found==avatar_content_.end() || !objects_.contains(id))return {};
    const auto& source=*found->second.content;
    // Worn Animesh is drawn on its own skeleton and names its wearer.
    const auto& wearer=source.wearer!=session::Uuid{} ? source.wearer : source.avatar_id;
    if(self==session::Uuid{} || wearer!=self || (!source.hud && !source.selection.root))return {};
    session::AttachmentItem item;
    item.id=source.attachment_item;
    item.owner=self;
    return item;
}

// Every part of a worn linkset carries its root's inventory item and selection. A HUD has no selection.
SelectionKey WorldScene::worn_selection(const session::Uuid& item,const session::Uuid& self) const {
    if(!active_ || self==session::Uuid{} || item==session::Uuid{})return {};
    for(const auto& [id,entry]:avatar_content_) {
        const auto& source=*entry.content;
        if((source.avatar_id==self || source.wearer==self) && source.attachment_item==item && source.selection.root && objects_.contains(id))return source.selection;
    }
    return {};
}

SelectionKey WorldScene::attachment_selection(const session::Uuid& avatar,std::uint64_t scene) const {
    if(!active_ || avatar==session::Uuid{} || !scene)return {};
    for(const auto& [id,entry]:avatar_content_) {
        const auto& source=*entry.content;
        if((source.avatar_id==avatar || source.wearer==avatar) && !source.hud && std::uint64_t(source.selection.root)==scene && objects_.contains(id))return source.selection;
    }
    return {};
}

std::optional<session::Touch> WorldScene::hud_touch(SceneId id,std::optional<unsigned> face,const avatar::hud::View& view,float x,float y) const {
    const auto entry=objects_.find(id);const auto content=avatar_content_.find(id);
    if(!active_ || entry==objects_.end() || content==avatar_content_.end() || !entry->second.instance.hud || !content->second.content->hud || !content->second.content->mesh)return {};
    const auto& instance=entry->second.instance;const auto& source=*content->second.content;
    session::Touch touch;touch.local_id=source.hud_local_id;touch.object=source.hud_object;
    touch.grab_position={instance.position.x,-instance.position.z,instance.position.y};
    touch.surface.uv=touch.surface.st={-1,-1,0};
    const auto matrix=avatar::hud::transform(instance.position,instance.rotation,instance.scale);
    auto sample=avatar::hud::pick(*source.mesh,matrix,view,x,y,[&](const auto& hit){return !face || *face==hit.face;});
    if(!sample)return touch;
    const auto* material=sample->face<instance.faces.size() ? &instance.faces[sample->face] : nullptr;
    if(source.appearance && (source.appearance->face(sample->face).media&6u)==2u) {
        const auto planar=avatar::hud::pick(*source.mesh,matrix,view,x,y,[&](const auto& hit){return hit.face==sample->face;},
            DirectX::XMFLOAT3{instance.scale.x,instance.scale.z,instance.scale.y});
        if(planar)sample=planar;
    }
    touch.surface.face=std::int32_t(sample->face);touch.surface.st={sample->st.x,sample->st.y,0};
    touch.surface.uv={sample->uv.x,sample->uv.y,0};
    if(material) {
        // Script touch UV follows the face's texture entry, even when a PBR material is rendered.
        const auto c=std::cos(material->rotation),s=std::sin(material->rotation);const auto u=sample->uv.x-.5f,v=sample->uv.y-.5f;
        touch.surface.uv={(u*c+v*s)*material->scale.x+material->offset.x+.5f,(-u*s+v*c)*material->scale.y+material->offset.y+.5f,0};
    }
    touch.surface.position={sample->position.x,sample->position.y,sample->position.z};
    touch.surface.normal={sample->normal.x,sample->normal.y,sample->normal.z};touch.surface.binormal={sample->binormal.x,sample->binormal.y,sample->binormal.z};
    return touch;
}

std::optional<std::pair<SceneId,session::Touch>> WorldScene::pick_hud_touch(const avatar::hud::View& view,float x,float y) const {
    std::optional<std::pair<SceneId,session::Touch>> closest;
    if(!active_)return closest;
    // Scripted HUD controls can use fully transparent prims over their artwork.
    for(const auto& [id,content]:avatar_content_) {
        if(!content.content->hud || content.content->touch_object==session::Uuid{})continue;
        const auto touch=hud_touch(id,{},view,x,y);
        if(touch && touch->surface.face>=0 && (!closest || touch->surface.position[0]<closest->second.surface.position[0]))
            closest.emplace(id,*touch);
    }
    return closest;
}
}
