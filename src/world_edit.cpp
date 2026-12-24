// Build mode's side of the scene: what the handles act on, and showing a drag before the simulator has it.
#include "world_scene.h"
#include "prim_geometry.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <set>

namespace prism::world {
namespace {
build::Placement placement(const Instance& instance) {
    const auto& p=instance.position;const auto& q=instance.rotation;const auto& s=instance.scale;
    return {{p.x,-p.z,p.y},{q.x,-q.z,q.y,q.w},{s.x,s.z,s.y}};
}
bool close(const build::Placement& a,const build::Placement& b) {
    float position=0,scale=0,alignment=0;
    for(unsigned i=0;i<3;++i) {
        position=std::max(position,std::abs(a.position[i]-b.position[i]));
        scale=std::max(scale,std::abs(a.scale[i]-b.scale[i]));
    }
    for(unsigned i=0;i<4;++i)alignment+=a.rotation[i]*b.rotation[i];
    return position<.01f && scale<.01f && std::abs(alignment)>.9995f;
}
constexpr auto edit_hold=std::chrono::seconds(3);
}

std::optional<session::CommerceObject> WorldScene::world_part(SceneId id,std::uint64_t lifetime) const {
    const auto found=objects_.find(id);
    if(!active_ || !id || avatar_scene_id(id) || found==objects_.end() || found->second.lifetime!=lifetime)return {};
    const auto& entry=found->second;
    if(entry.instance.avatar || entry.instance.hud || entry.commerce.part.id==session::Uuid{})return {};
    return entry.commerce.part;
}

void WorldScene::place_part(SceneId id,Instance& instance,const build::Placement& p) {
    instance.position={p.position[0],p.position[2],-p.position[1]};
    instance.rotation={p.rotation[0],p.rotation[2],-p.rotation[1],p.rotation[3]};
    instance.scale={p.scale[0],p.scale[2],p.scale[1]};
    instance.use_rotation=true;
    // A light or probe sits where its prim is and is sized by it, so it follows the drag rather than waiting for the simulator.
    if(const auto light=lights_.find(id);light!=lights_.end()) {
        light->second.pose={p.position,p.rotation};light->second.scale=p.scale;
    }
    if(const auto probe=probes_.find(id);probe!=probes_.end()) {
        probe->second.position=instance.position;probe->second.rotation=instance.rotation;probe->second.scale=instance.scale;
    }
}

void WorldScene::prim_vertices(SceneId id,std::vector<build::Vec3>& out) const {
    out.clear();
    const auto found=objects_.find(id);
    if(!active_ || found==objects_.end())return;
    const auto& entry=found->second;
    const auto unit=[&]() -> const std::vector<build::Vec3>& {
        static const std::vector<build::Vec3> box=[]{
            std::vector<build::Vec3> corners;
            for(unsigned c=0;c<8;++c)corners.push_back({c&1 ? .5f : -.5f,c&2 ? .5f : -.5f,c&4 ? .5f : -.5f});
            return corners;
        }();
        if(entry.streamed_mesh || entry.sculpt || flexible_shape(entry.shape) || entry.key.empty())return box;
        if(const auto cached=vertex_cache_.find(entry.key);cached!=vertex_cache_.end())return cached->second;
        FullObject object;object.pcode=9;object.scale={1,1,1};object.shape=entry.shape;
        const auto geometry=make_geometry(object);
        if(geometry.kind!=GeometryKind::prim || geometry.mesh.vertices.empty())return box;
        // The same corner appears once per face it borders: keep one of each (to a tenth of a millimetre at unit size).
        std::set<std::array<std::int32_t,3>> seen;std::vector<build::Vec3> vertices;
        for(const auto& vertex:geometry.mesh.vertices) {
            const build::Vec3 p{vertex.position.x,-vertex.position.z,vertex.position.y}; // Y up to Z up
            if(seen.insert({std::int32_t(std::lround(p[0]*1e4f)),std::int32_t(std::lround(p[1]*1e4f)),std::int32_t(std::lround(p[2]*1e4f))}).second)
                vertices.push_back(p);
        }
        if(vertex_cache_.size()>=512)vertex_cache_.clear();
        return vertex_cache_.emplace(entry.key,std::move(vertices)).first->second;
    }();
    const auto p=placement(entry.instance);
    out.reserve(unit.size());
    for(const auto& v:unit) {
        const auto turned=build::rotate(p.rotation,{v[0]*p.scale[0],v[1]*p.scale[1],v[2]*p.scale[2]});
        out.push_back({p.position[0]+turned[0],p.position[1]+turned[1],p.position[2]+turned[2]});
    }
}

std::vector<SceneId> WorldScene::prims_along(const build::Vec3& origin,const build::Vec3& direction,float slack,std::span<const SceneId> skip,std::size_t limit) const {
    std::vector<std::pair<float,SceneId>> nearby;
    if(!active_)return {};
    for(const auto& [id,entry]:objects_) {
        const auto& instance=entry.instance;
        if(avatar_scene_id(id) || instance.avatar || instance.hud || !instance.selection.root)continue;
        if(std::binary_search(skip.begin(),skip.end(),id))continue;
        const auto p=placement(instance);
        const float radius=.5f*std::sqrt(p.scale[0]*p.scale[0]+p.scale[1]*p.scale[1]+p.scale[2]*p.scale[2]);
        build::Vec3 offset;for(unsigned i=0;i<3;++i)offset[i]=p.position[i]-origin[i];
        const float along=offset[0]*direction[0]+offset[1]*direction[1]+offset[2]*direction[2];
        if(along<-radius || along>512)continue;
        float apart=0;for(unsigned i=0;i<3;++i){const float d=offset[i]-direction[i]*along;apart+=d*d;}
        const float reach=radius+slack*std::max(along,.1f);
        if(apart<=reach*reach)nearby.push_back({along,id});
    }
    std::sort(nearby.begin(),nearby.end());
    if(nearby.size()>limit)nearby.resize(limit);
    std::vector<SceneId> out;out.reserve(nearby.size());
    for(const auto& [along,id]:nearby)out.push_back(id);
    return out;
}

std::optional<SelectionKey> WorldScene::selection_of(SceneId id) const {
    const auto found=objects_.find(id);
    if(!active_ || found==objects_.end() || !found->second.instance.selection.root)return {};
    return found->second.instance.selection;
}

std::optional<WorldScene::EditTarget> WorldScene::edit_target(const SelectionKey& key,SceneId part,std::span<const std::pair<SceneId,std::uint32_t>> faces) const {
    if(!active_ || !key.root)return {};
    // The root: a world prim by its own id, a worn one by the attachment component that draws it.
    const Entry* root=nullptr;SceneId root_id=0;
    if(const auto found=objects_.find(key.root);found!=objects_.end() && found->second.instance.selection==key){root=&found->second;root_id=key.root;}
    else for(const auto& [id,entry]:objects_)
        if(entry.instance.selection==key && entry.instance.selection_object==key.root){root=&entry;root_id=id;break;}
    if(!root)return {};
    const bool worn=avatar_scene_id(root_id) || root->instance.avatar;
    // The prim edited: the root, or the one prim Edit linked parts picked.
    const Entry* edited=root;SceneId edited_id=root_id;
    if(part && part!=root_id) {
        const auto found=objects_.find(part);
        if(found==objects_.end() || found->second.instance.selection!=key)return {};
        edited=&found->second;edited_id=part;
    }
    const bool single=part!=0;
    EditTarget out;out.key=key;out.part=single ? edited_id : 0;out.child=edited_id!=root_id;
    out.root=single ? edited->commerce.part : root->commerce.root;
    out.flags=edited->edit_flags;out.region_origin=root->region_origin;
    out.placement=placement(edited->instance);out.click_action=root->commerce.click_action;
    out.shape=edited->shape;out.material=edited->material;out.asset_id=edited->asset_id;out.flexible=edited->flexible;
    out.light=edited->light;out.projector=edited->projector;out.probe=edited->probe;
    out.attachment=worn || root->instance.hud;out.hud=root->instance.hud;
    out.self_attachment=worn && root->instance.avatar_self && root->attachment_offset.has_value();
    out.rigged=worn && root->instance.skin && !root->instance.flexible;
    if(out.child)out.parent=placement(root->instance);
    else if(out.self_attachment && !out.rigged) {
        // The attachment point: where the root is drawn, less its offset from the point. While an edit is shown in
        // its place, where its avatar draws it: the offset is the simulator's until the simulator takes the edit.
        std::optional<build::Placement> drawn;
        if(edit_)if(const auto found=edit_->parts.find(root_id);found!=edit_->parts.end())drawn=found->second.drawn;
        const auto world=drawn ? *drawn : placement(root->instance);const auto& offset=*root->attachment_offset;
        build::Placement point;point.rotation=build::multiply(world.rotation,build::conjugate(offset.rotation));
        const auto shift=build::rotate(point.rotation,offset.position);
        for(unsigned i=0;i<3;++i)point.position[i]=world.position[i]-shift[i];
        out.parent=point;
    }
    // The faces picked, by prim.
    const auto picked=[&](SceneId id) {
        std::vector<std::uint32_t> list;
        for(const auto& [prim,face]:faces)if(prim==id)list.push_back(face);
        return list;
    };
    // The box in the edited prim's frame, from every part's own box (the one prim's alone when editing one).
    const auto inverse=build::conjugate(out.placement.rotation);
    build::Vec3 low{1e9f,1e9f,1e9f},high{-1e9f,-1e9f,-1e9f};
    for(const auto& [id,prim]:objects_) {
        if(prim.instance.selection!=key || (single && id!=edited_id))continue;
        ++out.parts;
        auto chosen=picked(id);
        const auto p=placement(prim.instance);
        if(prim.commerce.part.id!=session::Uuid{} && (faces.empty() || !chosen.empty()))
            out.members.push_back({prim.commerce.part,prim.own_flags,prim.appearance,id,std::move(chosen),p.scale,unsigned(prim.instance.faces.size()),prim.pbr_faces,p});
        for(unsigned corner=0;corner<8;++corner) {
            build::Vec3 local;for(unsigned i=0;i<3;++i)local[i]=(corner>>i&1 ? .5f : -.5f)*p.scale[i];
            const auto world=build::rotate(p.rotation,local);
            build::Vec3 offset;for(unsigned i=0;i<3;++i)offset[i]=p.position[i]+world[i]-out.placement.position[i];
            const auto in_root=build::rotate(inverse,offset);
            for(unsigned i=0;i<3;++i){low[i]=std::min(low[i],in_root[i]);high[i]=std::max(high[i],in_root[i]);}
        }
    }
    if(!out.parts || out.root.id==session::Uuid{})return {};
    build::Vec3 middle;for(unsigned i=0;i<3;++i){middle[i]=(low[i]+high[i])*.5f;out.target.box_half[i]=std::max(.0005f,(high[i]-low[i])*.5f);}
    const auto shift=build::rotate(out.placement.rotation,middle);
    for(unsigned i=0;i<3;++i)out.target.position[i]=out.placement.position[i]+shift[i];
    out.target.rotation=out.placement.rotation;out.target.box_center={};out.target.scale=out.placement.scale;
    return out;
}

std::optional<std::array<build::Vec3,2>> WorldScene::face_frame(SceneId id,std::uint32_t face) const {
    const auto found=objects_.find(id);
    if(!active_ || found==objects_.end())return {};
    const auto& entry=found->second;
    if(entry.streamed_mesh || entry.sculpt || flexible_shape(entry.shape) || entry.key.empty())return {};
    FullObject object;object.pcode=9;object.scale={1,1,1};object.shape=entry.shape;
    const auto geometry=make_geometry(object);
    if(geometry.kind!=GeometryKind::prim || face>=geometry.mesh.sections.size())return {};
    const auto& section=geometry.mesh.sections[face];
    if(section.index_count<3 || section.first_index+2>=geometry.mesh.indices.size())return {};
    const auto& v=geometry.mesh.vertices;const auto* i=&geometry.mesh.indices[section.first_index];
    if(i[0]>=v.size() || i[1]>=v.size() || i[2]>=v.size())return {};
    const auto& a=v[i[0]];const auto& b=v[i[1]];const auto& c=v[i[2]];
    // The tangent along increasing U from the first triangle, as the reference viewer's tangent pass finds it, and the
    // binormal from the normal and tangent with the handedness V gives.
    const auto sub=[](const DirectX::XMFLOAT3& p,const DirectX::XMFLOAT3& q){return build::Vec3{p.x-q.x,p.y-q.y,p.z-q.z};};
    const auto e1=sub(b.position,a.position),e2=sub(c.position,a.position);
    const float s1=b.texcoord.x-a.texcoord.x,t1=b.texcoord.y-a.texcoord.y,s2=c.texcoord.x-a.texcoord.x,t2=c.texcoord.y-a.texcoord.y;
    const float det=s1*t2-s2*t1;
    if(std::abs(det)<1e-12f)return {};
    build::Vec3 tangent,bitangent;
    for(unsigned k=0;k<3;++k){tangent[k]=(e1[k]*t2-e2[k]*t1)/det;bitangent[k]=(e2[k]*s1-e1[k]*s2)/det;}
    const build::Vec3 n{a.normal.x,a.normal.y,a.normal.z};
    const auto dot=[](const build::Vec3& p,const build::Vec3& q){return p[0]*q[0]+p[1]*q[1]+p[2]*q[2];};
    const auto cross=[](const build::Vec3& p,const build::Vec3& q){return build::Vec3{p[1]*q[2]-p[2]*q[1],p[2]*q[0]-p[0]*q[2],p[0]*q[1]-p[1]*q[0]};};
    const float along=dot(tangent,n);for(unsigned k=0;k<3;++k)tangent[k]-=n[k]*along;
    const float length=std::sqrt(dot(tangent,tangent));
    if(length<1e-9f)return {};
    for(auto& x:tangent)x/=length;
    auto binormal=cross(n,tangent);
    if(dot(binormal,bitangent)<0)for(auto& x:binormal)x=-x;
    // Y up to Z up (the geometry's render axes back to Second Life's).
    const auto sl=[](const build::Vec3& r){return build::Vec3{r[0],-r[2],r[1]};};
    return std::array<build::Vec3,2>{sl(n),sl(binormal)};
}

std::shared_ptr<const legacy::Material> WorldScene::legacy_material(const session::Uuid& id,bool* pending) const {
    const auto found=legacy_materials_.find(id);
    const bool ready=found!=legacy_materials_.end() && found->second.asset.state==legacy::State::ready && found->second.asset.value;
    if(pending)*pending=found!=legacy_materials_.end() && found->second.asset.state==legacy::State::pending;
    return ready ? found->second.asset.value : nullptr;
}

std::optional<session::Uuid> WorldScene::face_texture(SceneId id,std::uint64_t identity,std::int32_t face) const {
    const auto found=objects_.find(id);
    if(!active_ || !id || avatar_scene_id(id) || found==objects_.end() || face<0)return {};
    const auto& entry=found->second;
    if(entry.instance.avatar || entry.instance.hud || entry.instance.render_identity!=identity || !entry.appearance)return {};
    return entry.appearance->face(std::size_t(face)).texture;
}

std::vector<WorldScene::FaceTexture> WorldScene::nearby_textures(const SelectionKey& selected,const DirectX::XMFLOAT3& center,float radius,std::size_t limit) const {
    std::vector<FaceTexture> out;
    if(!active_)return out;
    const float range=radius*radius;
    for(const auto& [id,entry]:objects_) {
        if(out.size()>=limit)break;
        if(avatar_scene_id(id) || entry.instance.avatar || entry.instance.hud || !entry.appearance)continue;
        const bool chosen=selected.root && entry.instance.selection==selected;
        const auto& p=entry.instance.position;
        const float dx=p.x-center.x,dy=p.y-center.y,dz=p.z-center.z;
        if(!chosen && dx*dx+dy*dy+dz*dz>range)continue;
        const auto faces=std::max<std::size_t>(entry.instance.faces.size(),1);
        for(std::size_t f=0;f<faces && out.size()<limit;++f)out.push_back({entry.appearance->face(f).texture,chosen});
    }
    return out;
}

void WorldScene::begin_edit(const SelectionKey& key,const build::Target& start,SceneId part,std::span<const std::pair<SelectionKey,SceneId>> others) {
    // A drag begun before the simulator has confirmed the last one starts from where that one left the parts.
    end_edit(edit_ && edit_->expected.has_value());
    Edit edit;edit.key=key;edit.start=start;edit.anchor=part ? part : key.root;
    for(const auto& [id,entry]:objects_) {
        const auto& selection=entry.instance.selection;
        if(selection==key && (!part || id==part)) {
            edit.parts.emplace(id,Edit::Part{entry.lifetime,placement(entry.instance),{},{},key});
            // A worn linkset's root is drawn by an attachment component, not under its own id.
            if(!part && entry.instance.selection_object==key.root && avatar_scene_id(id))edit.anchor=id;
            continue;
        }
        if(!selection.root)continue;
        for(const auto& [other,prim]:others)
            if(selection==other && (!prim || id==prim)){edit.parts.emplace(id,Edit::Part{entry.lifetime,placement(entry.instance),{},{},other});break;}
    }
    if(!edit.parts.empty())edit_=std::move(edit);
}
void WorldScene::follow_edit(SceneId id,std::uint64_t lifetime,const Pose& drawn) {
    const auto part=edit_->parts.find(id);
    if(part==edit_->parts.end() || part->second.lifetime!=lifetime)return;
    const auto found=objects_.find(id);
    if(found==objects_.end())return;
    auto& instance=found->second.instance;
    part->second.drawn=build::Placement{drawn.position,drawn.rotation,{instance.scale.x,instance.scale.z,instance.scale.y}};
    if(edit_->expected && id==edit_->anchor && close(*part->second.drawn,*edit_->expected))edit_->arrived=true;
    place_part(id,instance,build::apply(edit_->transform,edit_->start,part->second.start));
}
void WorldScene::preview_edit(const build::Transform& transform) {
    if(edit_){edit_->transform=transform;edit_->expected.reset();}
}
void WorldScene::hold_edit(const build::Placement& root) {
    if(edit_){edit_->expected=root;edit_->held=std::chrono::steady_clock::now();}
}
void WorldScene::cancel_edit() {end_edit();}
std::vector<WorldScene::EditStart> WorldScene::edit_starts() const {
    std::vector<EditStart> out;
    if(edit_)for(const auto& [id,part]:edit_->parts)out.push_back({id,part.key,part.start.scale});
    return out;
}
WorldScene::CostRoots WorldScene::cost_roots(std::span<const SelectionKey> keys,std::uint64_t region) const {
    CostRoots out;
    if(!active_ || keys.empty())return out;
    for(const auto& [id,entry]:objects_) {
        const auto& prim=entry.instance;
        if(!prim.selection.root || prim.avatar || prim.hud || avatar_scene_id(id) || entry.commerce.root.id==session::Uuid{} ||
           std::find(keys.begin(),keys.end(),prim.selection)==keys.end())continue;
        if(entry.commerce.root.region!=region)return {};
        if(entry.commerce.part==entry.commerce.root)out.roots.push_back(entry.commerce.root.id);
        // Added up, so the order the prims are met in does not matter.
        std::uint64_t h=std::hash<std::string>{}(entry.key)^id*0x9e3779b97f4a7c15ull;
        const auto mix=[&](std::uint64_t v){h=(h^v)*0x100000001b3ull;h^=h>>29;};
        mix(entry.own_flags);mix(std::bit_cast<std::uint32_t>(prim.scale.x));mix(std::bit_cast<std::uint32_t>(prim.scale.y));mix(std::bit_cast<std::uint32_t>(prim.scale.z));
        out.signature+=h;
    }
    std::sort(out.roots.begin(),out.roots.end());out.roots.erase(std::unique(out.roots.begin(),out.roots.end()),out.roots.end());
    return out;
}
std::vector<SceneId> WorldScene::link_order(const SelectionKey& key) const {
    if(!active_ || !key.root)return {};
    SceneId root=0;std::vector<std::pair<std::uint64_t,SceneId>> children;
    for(const auto& [id,entry]:objects_) {
        if(entry.instance.selection!=key)continue;
        if(!root && (id==key.root || entry.instance.selection_object==key.root))root=id;else children.push_back({entry.lifetime,id});
    }
    if(!root)return {};
    std::sort(children.begin(),children.end());
    std::vector<SceneId> order{root};
    for(const auto& [lifetime,id]:children)order.push_back(id);
    return order;
}
// Parts go back to where the simulator last put them; one it has not mentioned goes back to where the
// drag began, or, once the simulator has taken the edit, stays where the edit put it.
void WorldScene::end_edit(bool taken) {
    if(!edit_)return;
    for(const auto& [id,part]:edit_->parts) {
        const auto found=objects_.find(id);
        if(found!=objects_.end() && found->second.lifetime==part.lifetime)
            place_part(id,found->second.instance,part.simulator ? *part.simulator : taken ? build::apply(edit_->transform,edit_->start,part.start) : part.start);
    }
    edit_.reset();++static_scene_revision_;
}
void WorldScene::apply_edit() {
    if(!edit_)return;
    for(const auto& [id,part]:edit_->parts) {
        const auto found=objects_.find(id);
        if(found==objects_.end() || found->second.lifetime!=part.lifetime || found->second.instance.selection!=part.key) {end_edit();return;}
    }
    if(edit_->expected) {
        const auto anchor=edit_->parts.find(edit_->anchor);
        const bool arrived=edit_->arrived || (anchor!=edit_->parts.end() && anchor->second.simulator && close(*anchor->second.simulator,*edit_->expected));
        if(arrived || std::chrono::steady_clock::now()-edit_->held>edit_hold) {end_edit(arrived);return;}
    }
    for(const auto& [id,part]:edit_->parts)place_part(id,objects_.at(id).instance,build::apply(edit_->transform,edit_->start,part.start));
    ++static_scene_revision_;
}

}
