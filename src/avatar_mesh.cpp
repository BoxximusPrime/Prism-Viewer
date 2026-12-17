#include "avatar_mesh.h"
#include <stdexcept>
#include "packet_reader.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <set>

namespace prism::avatar {
namespace {
using namespace DirectX;
bool finite(float value) {return std::isfinite(value) && std::abs(value)<=65536;}
bool finite(XMFLOAT3 v) {return finite(v.x) && finite(v.y) && finite(v.z);}
bool finite(XMFLOAT2 v) {return finite(v.x) && finite(v.y);}
XMFLOAT3 vector(session::PacketReader& reader) {return {reader.f32(),reader.f32(),reader.f32()};}
XMFLOAT2 uv(session::PacketReader& reader) {return {reader.f32(),reader.f32()};}
std::optional<std::string> name(session::PacketReader& reader) {
    const auto raw=reader.take(64); if (!reader.ok()) return {};
    const auto end=std::find(raw.begin(),raw.end(),0);
    if (end==raw.begin() || !std::all_of(raw.begin(),end,[](auto c){return c>=32 && c<127;})) return {};
    return std::string(raw.begin(),end);
}
}
std::size_t SystemMesh::bytes() const {
    std::size_t result=sizeof(SystemMesh)+vertices.capacity()*sizeof(prism::Vertex)+binormals.capacity()*sizeof(XMFLOAT3)+
        detail_texcoords.capacity()*sizeof(XMFLOAT2)+packed_weights.capacity()*sizeof(float)+indices.capacity()*sizeof(std::uint32_t)+
        joint_names.capacity()*sizeof(std::string)+morphs.capacity()*sizeof(SystemMorph)+remaps.size()*(sizeof(std::pair<const std::uint32_t,std::uint32_t>)+4*sizeof(void*));
    for (const auto& j:joint_names) result+=j.capacity();
    for (const auto& m:morphs) result+=m.name.capacity()+m.deltas.capacity()*sizeof(MorphDelta);
    return result;
}
SystemMeshResult decode_system_mesh(std::span<const std::uint8_t> bytes,std::shared_ptr<const SystemMesh> reference,std::stop_token stop) {
    SystemMeshResult result;
    if (stop.stop_requested()) {result.error=SystemMeshError::cancelled; return result;}
    if (bytes.size()>system_mesh_file_limit) {result.error=SystemMeshError::too_large; return result;}
    session::PacketReader reader(bytes); const auto header=reader.take(24);
    constexpr std::string_view magic="Linden Binary Mesh 1.0";
    if (!reader.ok() || !std::equal(magic.begin(),magic.end(),header.begin())) return result;
    const auto weighted=reader.u8(),detail=reader.u8(); if (weighted>1 || detail>1) return result;
    auto mesh=std::make_shared<SystemMesh>(); mesh->reference=std::move(reference);
    auto& transform=mesh->transform; transform.position=vector(reader); const auto angles=vector(reader); const auto order=reader.u8();
    transform.scale=vector(reader);
    if (!reader.ok() || !finite(transform.position) || !finite(transform.scale) || !finite(angles) || order>5 ||
        transform.scale.x<=0 || transform.scale.y<=0 || transform.scale.z<=0) return result;
    // Published LLM files use XYZ, including legacy files with another order byte.
    XMStoreFloat4(&transform.rotation,XMQuaternionRotationMatrix(XMMatrixRotationX(XMConvertToRadians(angles.x))*
        XMMatrixRotationY(XMConvertToRadians(angles.y))*XMMatrixRotationZ(XMConvertToRadians(angles.z))));
    std::size_t vertices=0;
    if (mesh->reference) {
        if (mesh->reference->reference || mesh->reference->vertices.empty() || mesh->reference->vertices.size()>65535 ||
            bool(weighted)!=!mesh->reference->packed_weights.empty() || bool(detail)!=!mesh->reference->detail_texcoords.empty()) return result;
        vertices=mesh->reference->vertices.size();
    } else {
        vertices=reader.u16();
        const auto stride=44+(weighted ? 4 : 0)+(detail ? 8 : 0);
        if (!vertices || vertices>reader.remaining()/stride) return result;
        mesh->vertices.resize(vertices); mesh->binormals.resize(vertices);
        for (auto& v:mesh->vertices) {v.position=vector(reader); if (!finite(v.position)) return result;}
        for (auto& v:mesh->vertices) {v.normal=vector(reader); if (!finite(v.normal)) return result;}
        for (auto& v:mesh->binormals) {v=vector(reader); if (!finite(v)) return result;}
        for (auto& v:mesh->vertices) {v.texcoord=uv(reader); if (!finite(v.texcoord)) return result;}
        if (detail) {mesh->detail_texcoords.resize(vertices); for (auto& v:mesh->detail_texcoords) {v=uv(reader); if (!finite(v)) return result;}}
        if (weighted) {
            mesh->packed_weights.resize(vertices);
            for (auto& v:mesh->packed_weights) {v=reader.f32(); if (!finite(v) || v<0 || v>1024) return result;}
        }
    }
    const auto faces=reader.u16(); if (!faces || faces>reader.remaining()/6) return result;
    mesh->indices.reserve(std::size_t(faces)*3);
    for (unsigned i=0;i<unsigned(faces)*3;++i) {const auto index=reader.u16(); if (index>=vertices) return result; mesh->indices.push_back(index);}
    if (!mesh->reference) {
        const auto joints=weighted ? reader.u16() : 0;
        if ((weighted && !joints) || joints>definition_joint_limit || joints>reader.remaining()/64) return result;
        std::set<std::string> names;
        for (unsigned i=0;i<joints;++i) {
            auto value=name(reader); if (!value || !names.insert(*value).second) return result; mesh->joint_names.push_back(std::move(*value));
        }
        names.clear(); std::size_t total_deltas=0;
        for (;;) {
            if (stop.stop_requested()) {result.error=SystemMeshError::cancelled; return result;}
            auto value=name(reader); if (!value) return result; if (*value=="End Morphs") break;
            if (mesh->morphs.size()>=1024) {result.error=SystemMeshError::too_large; return result;}
            if (!names.insert(*value).second) return result;
            SystemMorph morph; morph.name=std::move(*value); const auto count=reader.u32();
            if (count>system_morph_delta_limit-total_deltas) {result.error=SystemMeshError::too_large; return result;}
            if (count>reader.remaining()/48 || count>vertices) return result;
            total_deltas+=count; morph.deltas.reserve(count); std::set<std::uint32_t> used;
            for (unsigned i=0;i<count;++i) {
                if ((i&255)==0 && stop.stop_requested()) {result.error=SystemMeshError::cancelled; return result;}
                MorphDelta d; d.vertex=reader.u32(); d.position=vector(reader); d.normal=vector(reader); d.binormal=vector(reader); d.texcoord=uv(reader);
                if (d.vertex>=vertices || !used.insert(d.vertex).second || !finite(d.position) || !finite(d.normal) || !finite(d.binormal) || !finite(d.texcoord)) return result;
                morph.deltas.push_back(d);
            }
            mesh->morphs.push_back(std::move(morph));
        }
        // Older valid meshes end after End Morphs; newer files append the shared-UV remaps.
        if (reader.remaining()) {
            const auto remaps=reader.u32(); if (remaps>vertices || remaps>reader.remaining()/8) return result;
            for (unsigned i=0;i<remaps;++i) {
                const auto from=reader.u32(),to=reader.u32();
                if (from>=vertices || to>=vertices || !mesh->remaps.emplace(from,to).second) return result;
            }
        }
    }
    if (mesh->reference && reader.remaining()) {
        // Canonical LOD exports retain an empty joints/morphs/remaps trailer.
        if (weighted && reader.u16()!=0) return result;
        const auto end=name(reader);
        if (!end || *end!="End Morphs" || (reader.remaining() && reader.u32()!=0)) return result;
    }
    if (!reader.done()) return result;
    if (stop.stop_requested()) {result.error=SystemMeshError::cancelled; return result;}
    result.error=SystemMeshError::none; result.mesh=std::move(mesh); return result;
}
SystemSkin resolve_system_skin(const SkeletonDefinition& skeleton,const SystemMesh& mesh) {
    const auto require=[](bool ok,const char* why){if(!ok) throw std::runtime_error(why);};
    const auto& base=mesh.reference ? *mesh.reference : mesh;
    require(!base.reference && !base.packed_weights.empty() && base.packed_weights.size()==base.vertices.size() &&
            base.joint_names.size()<=definition_joint_limit,"Invalid weighted system mesh");
    require(!skeleton.joints.empty() && skeleton.joints.size()<=definition_joint_limit,"Invalid system skeleton");
    std::set<std::uint16_t> selected;
    for(const auto& name:base.joint_names) {
        const auto joint=skeleton.find(name);
        require(joint<skeleton.joints.size() && !skeleton.joints[joint].extended && !skeleton.joints[joint].volume,
                "Unknown or non-base system skin joint");
        require(selected.insert(joint).second,"Duplicate system skin joint");
    }
    SystemSkin result;
    const auto append=[&](std::uint16_t index) {
        DirectX::XMFLOAT3 pivot{};
        for(auto joint=index;joint!=no_joint;joint=skeleton.joints[joint].parent) {
            const auto& node=skeleton.joints[joint];
            require(node.parent==no_joint || node.parent<joint,"Unordered system skin hierarchy");
            if(!node.extended) {pivot.x+=node.pivot.x;pivot.y+=node.pivot.y;pivot.z+=node.pivot.z;}
        }
        require(finite(pivot),"Invalid system skin pivot");
        DirectX::XMFLOAT4X4 bind; DirectX::XMStoreFloat4x4(&bind,DirectX::XMMatrixTranslation(-pivot.x,-pivot.y,-pivot.z));
        result.binding.joints.push_back(index);result.binding.bind.push_back(bind);result.binding.position_overrides.emplace_back();
    };
    for(std::uint16_t joint=0;joint<skeleton.joints.size();++joint) if(selected.contains(joint)) {
        auto parent=skeleton.joints[joint].parent;
        require(parent<joint,"System skin joint lacks a parent");
        while(skeleton.joints[parent].extended && skeleton.joints[parent].parent!=no_joint) {
            const auto next=skeleton.joints[parent].parent;require(next<parent,"Unordered system ancestor");parent=next;
        }
        if(result.binding.joints.empty() || result.binding.joints.back()!=parent) append(parent);
        append(joint);
    }
    require(!result.binding.joints.empty(),"Empty system skin palette");
    result.influences.reserve(base.packed_weights.size());
    for(float packed:base.packed_weights) {
        require(std::isfinite(packed) && packed>=0 && packed<float(result.binding.joints.size()),"System skin weight outside palette");
        const auto joint=std::uint16_t(packed);const auto weight=packed-float(joint);
        require(weight==0 || std::size_t(joint)+1<result.binding.joints.size(),"System skin adjacent joint outside palette");
        mesh::Influence influence{};influence.joints[0]=joint;influence.weights[0]=1-weight;
        if(weight>0) {influence.joints[1]=joint+1;influence.weights[1]=weight;}
        result.influences.push_back(influence);
    }
    return result;
}
}
