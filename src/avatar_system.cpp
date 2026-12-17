#include "avatar_system.h"
#include "avatar_hand.h"
#include "avatar_face.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace prism::avatar {
namespace {
using namespace DirectX;
void require(bool value,const char* why) {if(!value) throw std::runtime_error(why);}
struct DerivedMorph {std::string_view name,source;MorphOperation operation;XMFLOAT3 direction;};
constexpr DerivedMorph derived[]{
    {"Breast_Physics_LeftRight_Driven","Breast_Female_Cleavage",MorphOperation::cleavage,{}},
    {"Breast_Physics_InOut_Driven","Breast_Female_Cleavage",MorphOperation::direct,{}},
    {"Breast_Physics_UpDown_Driven","Breast_Gravity",MorphOperation::direct,{}},
    {"Belly_Physics_Torso_UpDown_Driven","Big_Belly_Torso",MorphOperation::direction,{0,0,.05f}},
    {"Belly_Physics_Legs_UpDown_Driven","Big_Belly_Legs",MorphOperation::direction,{0,0,.05f}},
    {"Belly_Physics_Skirt_UpDown_Driven","skirt_belly",MorphOperation::direction,{0,0,.05f}},
    {"Butt_Physics_UpDown_Driven","Small_Butt",MorphOperation::direction,{0,0,.05f}},
    {"Butt_Physics_LeftRight_Driven","Small_Butt",MorphOperation::direction,{0,.03f,0}}
};
XMFLOAT3 prism_space(XMFLOAT3 value) {return {value.x,value.z,-value.y};}
XMVECTOR unit(XMVECTOR value,XMVECTOR fallback,unsigned& count) {
    const auto length=XMVectorGetX(XMVector3LengthSq(value));
    require(std::isfinite(length),"Nonfinite system morph normal");
    if(length<=1e-12f) {value=fallback;++count;}
    return XMVector3Normalize(value);
}
float mask_weight(const SystemMesh& base,const MorphMask& mask,unsigned vertex,bool invert) {
    const auto remap=base.remaps.find(vertex);
    const auto uv=base.vertices[remap==base.remaps.end() ? vertex : remap->second].texcoord;
    const auto x=unsigned(std::clamp(uv.x,0.f,1.f)*float(mask.width-1));
    const auto y=unsigned(std::clamp(uv.y,0.f,1.f)*float(mask.height-1));
    const auto weight=float(mask.pixels[std::size_t(y)*mask.width+x])/255.f;
    return invert ? 1-weight : weight;
}
}
SystemPart resolve_system_part(const AvatarDefinition& definition,unsigned index,std::shared_ptr<const SystemMesh> mesh) {
    require(index<definition.meshes.size() && mesh,"Invalid system mesh definition");
    const auto& entry=definition.meshes[index];const auto& base=mesh->reference ? *mesh->reference : *mesh;
    require(!base.reference && !base.vertices.empty() && base.binormals.size()==base.vertices.size(),"Invalid system mesh vertices");
    SystemPart out;out.mesh=std::move(mesh);
    if(!base.packed_weights.empty()) out.skin=resolve_system_skin(definition.skeleton,*out.mesh);
    else {
        const auto joint=definition.skeleton.find(entry.type=="eyeBallLeftMesh" ? "mEyeLeft" : entry.type=="eyeBallRightMesh" ? "mEyeRight" : "");
        require(joint!=no_joint,"Unknown rigid system mesh parent");out.rigid=true;
        out.skin.binding.joints.push_back(joint);out.skin.binding.position_overrides.emplace_back();
        const auto& t=out.mesh->transform;XMFLOAT4X4 bind;
        XMStoreFloat4x4(&bind,XMMatrixScalingFromVector(XMLoadFloat3(&t.scale))*XMMatrixRotationQuaternion(XMLoadFloat4(&t.rotation))*XMMatrixTranslationFromVector(XMLoadFloat3(&t.position)));
        out.skin.binding.bind.push_back(bind);out.skin.influences.resize(base.vertices.size());
        for(auto& influence:out.skin.influences) influence.weights[0]=1;
    }
    // LODs reference their base's morphs, while the two eye sides share files, not parameter instances.
    for(unsigned p=0;p<definition.parameters.size();++p) {
        const auto& parameter=definition.parameters[p];
        if(!parameter.morph || parameter.mesh<0) continue;
        const auto& owner=definition.meshes[parameter.mesh];
        if(owner.type!=entry.type || owner.file!=(entry.reference.empty() ? entry.file : entry.reference)) continue;
        ResolvedMorph binding;binding.parameter=p;std::string_view source=parameter.name;
        auto find=[&] {return std::find_if(base.morphs.begin(),base.morphs.end(),[&](const auto& m){return m.name==source;});};
        auto found=find();
        if(found==base.morphs.end()) for(const auto& rule:derived) if(rule.name==source) {
            source=rule.source;binding.operation=rule.operation;binding.direction=rule.direction;found=find();break;
        }
        if(found==base.morphs.end()) {
            const auto tag=source.find("_Driven");
            if(tag!=source.npos && tag>0) {source=source.substr(0,tag);found=find();}
        }
        if(found==base.morphs.end()) throw std::runtime_error("System mesh missing morph: "+parameter.name);
        binding.morph=unsigned(found-base.morphs.begin());out.morphs.push_back(binding);
    }
    return out;
}
std::optional<unsigned> animated_morph_channel(std::string_view name) {
    for(unsigned i=1;i<hand_morph_names.size();++i)if(name==hand_morph_names[i])return i;
    for(unsigned i=0;i<expressions.size();++i)if(name==expressions[i].name)return expression_first+i;
    if(name=="Blink_Left")return blink_left;if(name=="Blink_Right")return blink_right;return {};
}
void deform_system_part(const AvatarDefinition& definition,const SystemPart& part,const AvatarShape& shape,const MorphMasks& masks,SystemGeometry& out,bool animated_base) {
    require(part.mesh && shape.weights.size()==definition.parameters.size(),"Invalid system morph input");
    const auto& base=part.mesh->reference ? *part.mesh->reference : *part.mesh;
    for(const auto& mask:masks) require(mask.pixels.empty() || (mask.width>0 && mask.width<=2048 && mask.height>0 && mask.height<=2048 &&
        mask.pixels.size()==std::size_t(mask.width)*mask.height),"Invalid baked morph mask");
    out.vertices=base.vertices;out.binormals=base.binormals;out.pending_masks=0;out.normal_fallbacks=0;
    for(const auto& binding:part.morphs) {
        const auto& p=definition.parameters.at(binding.parameter);
        if(animated_base && animated_morph_channel(p.name))continue;
        const auto weight=(p.sex & (shape.male ? 2u : 1u)) ? shape.weights[binding.parameter] : p.initial;
        require(std::isfinite(weight) && weight>=p.minimum && weight<=p.maximum,"Invalid system morph weight");
        if(weight==0) continue;
        const MorphMask* mask=nullptr;
        if(p.mask_slot>=0) {
            require(unsigned(p.mask_slot)<masks.size(),"Invalid morph mask slot");mask=&masks[p.mask_slot];
            if(mask->pixels.empty()) {++out.pending_masks;continue;}
        }
        for(const auto& delta:base.morphs.at(binding.morph).deltas) {
            const float amount=weight*(mask ? mask_weight(base,*mask,delta.vertex,p.mask_invert) : 1);
            auto position=XMLoadFloat3(&delta.position),normal=XMLoadFloat3(&delta.normal),binormal=XMLoadFloat3(&delta.binormal);
            if(binding.operation==MorphOperation::direction) {position=XMLoadFloat3(&binding.direction);normal=binormal=XMVectorZero();}
            else if(binding.operation==MorphOperation::cleavage) {
                const auto factor=XMVectorSet(.75f,delta.position.y<0 ? -.75f : .75f,.75f,0);
                position*=factor;normal*=factor;binormal*=factor;
            }
            auto& v=out.vertices.at(delta.vertex);auto& b=out.binormals[delta.vertex];
            XMStoreFloat3(&v.position,XMLoadFloat3(&v.position)+position*amount);
            XMStoreFloat3(&v.normal,XMLoadFloat3(&v.normal)+normal*(amount*.65f));
            XMStoreFloat3(&b,XMLoadFloat3(&b)+binormal*(amount*.65f));
            v.texcoord.x+=delta.texcoord.x*amount;v.texcoord.y+=delta.texcoord.y*amount;
        }
    }
    out.normal_lengths.resize(out.vertices.size());
    for(unsigned i=0;i<out.vertices.size();++i) {
        auto& v=out.vertices[i];auto& b=out.binormals[i];
        out.normal_lengths[i]=XMVectorGetX(XMVector3Length(XMLoadFloat3(&v.normal)));
        const auto normal=unit(XMLoadFloat3(&v.normal),XMVectorSet(0,0,1,0),out.normal_fallbacks);
        const auto binormal=XMLoadFloat3(&b);const auto projected=binormal-normal*XMVector3Dot(binormal,normal);
        const auto axis=std::abs(XMVectorGetX(normal))<.9f ? XMVectorSet(1,0,0,0) : XMVectorSet(0,1,0,0);
        XMStoreFloat3(&b,unit(projected,XMVector3Cross(normal,axis),out.normal_fallbacks));XMStoreFloat3(&v.normal,normal);
        require(std::isfinite(v.position.x) && std::isfinite(v.position.y) && std::isfinite(v.position.z) &&
                std::isfinite(v.texcoord.x) && std::isfinite(v.texcoord.y),"Nonfinite system morph vertex");
        v.position=prism_space(v.position);v.normal=prism_space(v.normal);b=prism_space(b);
    }
}
std::shared_ptr<const MorphData> prepare_avatar_morphs(const AvatarDefinition& definition,const SystemPart& part,const AvatarShape& shape,const SystemGeometry& geometry) {
    const auto& base=part.mesh->reference ? *part.mesh->reference : *part.mesh;
    require(geometry.vertices.size()==base.vertices.size() && geometry.normal_lengths.size()==base.vertices.size(),"Animated morph base mismatch");
    std::vector<std::pair<const SystemMorph*,unsigned>> morphs;
    for(const auto& binding:part.morphs) {
        const auto& p=definition.parameters.at(binding.parameter);
        const auto channel=animated_morph_channel(p.name);if(!channel)continue;
        const auto initial=*channel==expression_first ? 1.f : 0.f;
        require(p.minimum==0 && p.maximum==1 && p.initial==initial && p.mask_slot<0 && binding.operation==MorphOperation::direct &&
                shape.weights.at(binding.parameter)==initial,"Unsupported animated morph definition");
        if(!(p.sex & (shape.male ? 2u : 1u)))continue;
        morphs.push_back({&base.morphs.at(binding.morph),*channel});
    }
    if(morphs.empty())return {};
    auto out=std::make_shared<MorphData>();out->ranges.resize(base.vertices.size());
    for(const auto& [morph,pose]:morphs)for(const auto& d:morph->deltas)++out->ranges.at(d.vertex).count;
    unsigned offset=0;
    for(unsigned i=0;i<out->ranges.size();++i) {
        auto& range=out->ranges[i];range.first=offset;range.normal_length=geometry.normal_lengths[i];offset+=range.count;
    }
    if(!offset)return {};
    out->deltas.resize(offset);std::vector<unsigned> written(base.vertices.size());
    for(const auto& [morph,pose]:morphs)for(const auto& d:morph->deltas) {
        auto normal=prism_space(d.normal);normal.x*=.65f;normal.y*=.65f;normal.z*=.65f;
        out->deltas[out->ranges[d.vertex].first+written[d.vertex]++]={prism_space(d.position),normal,d.texcoord,pose};
    }
    require(valid_morph_data(*out,base.vertices.size()),"Invalid prepared avatar morphs");return out;
}
Vertex morph_vertex(const Vertex& base,const MorphData& data,unsigned vertex,const MorphWeights& weights) {
    require(valid_morph_weights(weights),"Invalid morph weights");const auto& range=data.ranges.at(vertex);
    auto result=base;auto normal=XMLoadFloat3(&base.normal)*range.normal_length;
    for(unsigned i=0;i<range.count;++i) {
        const auto& d=data.deltas.at(range.first+i);const auto weight=weights.at(d.weight);
        XMStoreFloat3(&result.position,XMLoadFloat3(&result.position)+XMLoadFloat3(&d.position)*weight);
        normal+=XMLoadFloat3(&d.normal)*weight;
        result.texcoord.x+=d.texcoord.x*weight;result.texcoord.y+=d.texcoord.y*weight;
    }
    unsigned ignored=0;XMStoreFloat3(&result.normal,unit(normal,XMLoadFloat3(&base.normal),ignored));return result;
}
void build_system_palette(const SystemPart& part,const SkeletonPose& pose,std::vector<XMFLOAT4X4>& palette) {
    if(!part.rigid) {build_skin_palette(part.skin.binding,pose,palette);return;}
    require(part.skin.binding.joints.size()==1 && part.skin.binding.bind.size()==1,"Invalid rigid system binding");
    const auto joint=part.skin.binding.joints.front();require(joint<pose.rotations.size() && joint<pose.world.size(),"Missing rigid system joint");
    // The identity mesh-LOD parent passes position/rotation, but does not inherit the eye bone's scale.
    auto rigid=XMMatrixRotationQuaternion(XMLoadFloat4(&pose.rotations[joint]));rigid.r[3]=XMLoadFloat4x4(&pose.world[joint]).r[3];
    const auto basis=XMMatrixSet(1,0,0,0,0,0,-1,0,0,1,0,0,0,0,0,1);palette.resize(1);
    XMStoreFloat4x4(&palette[0],XMMatrixTranspose(basis)*XMLoadFloat4x4(&part.skin.binding.bind[0])*rigid*basis);
}
}
