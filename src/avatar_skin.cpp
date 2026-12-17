#include "finite.h"
#include "avatar_skin.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <stdexcept>

namespace prism::avatar {
namespace {
using namespace DirectX;
void require(bool condition,const char* why) { if (!condition) throw std::runtime_error(why); }
bool finite(XMFLOAT3 v) { return is_finite(v.x) && is_finite(v.y) && is_finite(v.z); }
XMMATRIX matrix(const mesh::SkinMatrix& values) {
    XMFLOAT4X4 m; std::memcpy(&m,values.data(),sizeof(m));
    require(std::all_of(values.begin(),values.end(),[](float v){return is_finite(v) && std::abs(v)<=65536;}),"Invalid skin matrix");
    require(std::abs(m._14)<1e-6f && std::abs(m._24)<1e-6f && std::abs(m._34)<1e-6f && std::abs(m._44-1)<1e-6f,"Non-affine skin matrix");
    const auto result=XMLoadFloat4x4(&m);
    require(std::abs(mesh::relative_skin_determinant(values))>1e-12,"Singular skin matrix"); return result;
}
void influences(const mesh::Influence& in,std::size_t size) {
    float sum=0;
    for (unsigned i=0;i<4;++i) {
        require(is_finite(in.weights[i]) && in.weights[i]>=0 && in.weights[i]<=1,"Invalid skin weight");
        if (in.weights[i]>0) require(in.joints[i]<size,"Skin weight index out of range"); sum+=in.weights[i];
    }
    require(std::abs(sum-1)<1e-4f,"Skin weights not normalized");
}
void expand(SkinBounds& bounds,XMFLOAT3 value) {
    require(finite(value),"Nonfinite skin bound");
    if (!bounds.valid) { bounds.minimum=bounds.maximum=value; bounds.valid=true; return; }
    XMStoreFloat3(&bounds.minimum,XMVectorMin(XMLoadFloat3(&bounds.minimum),XMLoadFloat3(&value)));
    XMStoreFloat3(&bounds.maximum,XMVectorMax(XMLoadFloat3(&bounds.maximum),XMLoadFloat3(&value)));
}
}
ResolvedSkin resolve_skin(const SkeletonDefinition& skeleton,std::span<const AttachmentDefinition> attachments,const mesh::Skin& skin) {
    require(!skin.joints.empty() && skin.joints.size()<=mesh::max_skin_joints && skin.joints.size()==skin.inverse_bind.size() &&
            (skin.alternate_bind.empty() || skin.alternate_bind.size()==skin.joints.size()),"Skin joint/matrix counts differ");
    ResolvedSkin out; const auto bind=matrix(skin.bind_shape); out.lock_scale=skin.lock_scale;
    require(is_finite(skin.pelvis_offset) && std::abs(skin.pelvis_offset)<=65536,"Invalid pelvis offset");
    out.pelvis_offset=skin.alternate_bind.empty() ? 0 : skin.pelvis_offset;
    const auto pelvis=skeleton.find("mPelvis");
    for (unsigned i=0;i<skin.joints.size();++i) {
        auto index=skeleton.find(skin.joints[i]); std::uint16_t point=no_joint;
        // Bento ears and old attachment-point rigs name points ("Alt Left Ear", "Chest"), which the reference viewer
        // finds as nodes of its joint tree. Without this they fell to the pelvis and dragged ears into the body.
        if (index==no_joint) for (unsigned a=0;a<attachments.size();++a)
            if (!attachments[a].hud && attachments[a].joint!=no_joint && attachments[a].name==skin.joints[i]) { point=std::uint16_t(a); index=attachments[a].joint; break; }
        const bool known=index!=no_joint;
        if (index==no_joint) { index=pelvis; ++out.fallback_joints; }
        require(index!=no_joint,"Skin lacks a resolvable fallback joint"); out.joints.push_back(index); out.attachments.push_back(point);
        XMFLOAT4X4 transform; XMStoreFloat4x4(&transform,bind*matrix(skin.inverse_bind[i])); out.bind.push_back(transform);
        std::optional<XMFLOAT3> override;
        if (known && !skin.alternate_bind.empty()) {
            const auto alternate=matrix(skin.alternate_bind[i]); XMFLOAT3 position; XMStoreFloat3(&position,alternate.r[3]);
            const auto& rest=point==no_joint ? skeleton.joints[index].rest.position : attachments[point].transform.position;
            const auto delta=XMVectorSubtract(XMLoadFloat3(&position),XMLoadFloat3(&rest));
            if (XMVectorGetX(XMVector3LengthSq(delta))>1e-8f) override=position;
        }
        out.position_overrides.push_back(override);
    }
    return out;
}
ShapeOverrides apply_skin_overrides(const SkeletonDefinition& skeleton,std::span<const SkinOverrideInput> bindings,
                                   std::span<LocalTransform> locals) {
    require(locals.size()==skeleton.joints.size() && bindings.size()<=4096,"Shape/override count invalid");
    ShapeOverrides out; out.position_winners.resize(locals.size()); out.scale_winners.resize(locals.size());
    std::uint32_t pelvis_rank=0; std::map<std::uint32_t,const ResolvedSkin*> unique;
    for (const auto& input:bindings) {
        require(input.skin && input.rank,"Skin override input lacks identity");
        const auto [it,added]=unique.emplace(input.rank,input.skin);
        require(added || it->second==input.skin,"Conflicting skin override rank"); if (!added) continue;
        const auto& skin=*input.skin;
        require(skin.joints.size()==skin.position_overrides.size() && (skin.attachments.empty() || skin.attachments.size()==skin.joints.size()),
                "Incomplete resolved skin overrides");
        for (unsigned i=0;i<skin.joints.size();++i) {
            const auto index=skin.joints[i]; require(index<locals.size(),"Resolved override joint out of range");
            if (!skin.position_overrides[i]) continue;
            // An override on an attachment point moves the point, not its bone (and its scale is never shaped).
            if (const auto point=skin.attachments.empty() ? no_joint : skin.attachments[i];point!=no_joint) {
                if (point>=out.attachment_winners.size()) { out.attachment_winners.resize(point+1); out.attachment_positions.resize(point+1); }
                if (input.rank>=out.attachment_winners[point]) { out.attachment_positions[point]=*skin.position_overrides[i]; out.attachment_winners[point]=input.rank; }
                continue;
            }
            if (input.rank>=out.position_winners[index]) {
                locals[index].position=*skin.position_overrides[i]; out.position_winners[index]=input.rank;
            }
            if (skin.lock_scale && input.rank>=out.scale_winners[index]) {
                locals[index].scale=skeleton.joints[index].rest.scale; out.scale_winners[index]=input.rank;
            }
        }
        if (skin.pelvis_offset!=0 && input.rank>pelvis_rank) { pelvis_rank=input.rank; out.pelvis_offset=skin.pelvis_offset; }
    }
    return out;
}
void evaluate_skeleton(const SkeletonDefinition& skeleton,std::span<const LocalTransform> locals,SkeletonPose& pose) {
    require(locals.size()==skeleton.joints.size() && locals.size()<=definition_joint_limit,"Skeleton pose size invalid");
    pose.world.resize(locals.size()); pose.rotations.resize(locals.size());
    for (unsigned i=0;i<locals.size();++i) {
        const auto& local=locals[i]; const auto parent=skeleton.joints[i].parent;
        require(parent==no_joint || parent<i,"Skeleton hierarchy is not parent ordered");
        // A shape can mirror a face bone (negative scale, as in the reference viewer); only zero is singular.
        require(finite(local.position) && finite(local.scale) && local.scale.x!=0 && local.scale.y!=0 && local.scale.z!=0,"Invalid pose transform");
        auto rotation=XMLoadFloat4(&local.rotation); auto position=XMLoadFloat3(&local.position);
        const auto length=XMVectorGetX(XMVector4LengthSq(rotation));
        require(is_finite(length) && std::abs(length-1)<1e-4f,"Invalid pose rotation");
        if (parent!=no_joint) {
            const auto parent_rotation=XMLoadFloat4(&pose.rotations[parent]);
            position=XMVector3Rotate(XMVectorMultiply(position,XMLoadFloat3(&locals[parent].scale)),parent_rotation);
            position=XMVectorAdd(position,XMLoadFloat4x4(&pose.world[parent]).r[3]);
            rotation=XMQuaternionNormalize(XMQuaternionMultiply(rotation,parent_rotation));
        }
        XMStoreFloat4(&pose.rotations[i],rotation);
        // SL scales child offsets, but does not multiply scale through the bone hierarchy.
        auto world=XMMatrixScalingFromVector(XMLoadFloat3(&local.scale))*XMMatrixRotationQuaternion(rotation);
        world.r[3]=XMVectorSetW(position,1); XMStoreFloat4x4(&pose.world[i],world);
    }
}
void build_skin_palette(const ResolvedSkin& skin,const SkeletonPose& pose,std::vector<XMFLOAT4X4>& palette) {
    require(skin.joints.size()==skin.bind.size() && skin.joints.size()<=mesh::max_skin_joints,"Incomplete resolved binding");
    const auto basis=XMMatrixSet(1,0,0,0, 0,0,-1,0, 0,1,0,0, 0,0,0,1);
    const auto inverse_basis=XMMatrixTranspose(basis); palette.resize(skin.joints.size());
    for (unsigned i=0;i<skin.joints.size();++i) {
        require(skin.joints[i]<pose.world.size(),"Palette joint out of range");
        XMStoreFloat4x4(&palette[i],inverse_basis*XMLoadFloat4x4(&skin.bind[i])*XMLoadFloat4x4(&pose.world[skin.joints[i]])*basis);
    }
}
XMFLOAT4X4 attachment_transform(const AttachmentDefinition& a,std::span<const LocalTransform> locals,const SkeletonPose& pose,const XMFLOAT3* moved) {
    require(a.joint<locals.size() && a.joint<pose.world.size() && a.joint<pose.rotations.size(),"Attachment joint out of range");
    const auto rotation=XMLoadFloat4(&pose.rotations[a.joint]);
    auto position=XMVector3Rotate(XMVectorMultiply(XMLoadFloat3(moved ? moved : &a.transform.position),XMLoadFloat3(&locals[a.joint].scale)),rotation);
    position=XMVectorAdd(position,XMLoadFloat4x4(&pose.world[a.joint]).r[3]);
    auto matrix=XMMatrixRotationQuaternion(XMQuaternionMultiply(XMLoadFloat4(&a.transform.rotation),rotation));
    matrix.r[3]=XMVectorSetW(position,1); XMFLOAT4X4 out; XMStoreFloat4x4(&out,matrix); return out;
}
SkinSample skin_vertex(const prism::Vertex& vertex,const mesh::Influence& influence,std::span<const XMFLOAT4X4> palette) {
    influences(influence,palette.size()); require(finite(vertex.position) && finite(vertex.normal),"Invalid skin vertex");
    auto blended=XMMatrixSet(0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0); unsigned dominant=0;
    for (unsigned i=0;i<4;++i) {
        if (influence.weights[i]>influence.weights[dominant]) dominant=i;
        if (influence.weights[i]>0) blended+=XMLoadFloat4x4(&palette[influence.joints[i]])*influence.weights[i];
    }
    SkinSample out; XMStoreFloat3(&out.position,XMVector3TransformCoord(XMLoadFloat3(&vertex.position),blended));
    // Inverse transpose of the blended linear transform preserves normals under fitted-mesh scale.
    const auto normalized=[](FXMMATRIX matrix) {
        XMFLOAT4X4 m;XMStoreFloat4x4(&m,matrix);float scale=0;
        for(unsigned row=0;row<3;++row) for(unsigned column=0;column<3;++column) scale=std::max(scale,std::abs(m.m[row][column]));
        if(!scale || !is_finite(scale)) return XMMatrixScaling(0,0,0);
        return XMMatrixSet(m._11/scale,m._12/scale,m._13/scale,0,m._21/scale,m._22/scale,m._23/scale,0,
                           m._31/scale,m._32/scale,m._33/scale,0,0,0,0,1);
    };
    auto linear=normalized(blended);const float determinant=XMVectorGetX(XMMatrixDeterminant(linear));
    out.degenerate_normal=!is_finite(determinant) || std::abs(determinant)<1e-10f;
    const auto normal_matrix=out.degenerate_normal ? normalized(XMLoadFloat4x4(&palette[influence.joints[dominant]])) : linear;
    auto normal=XMVector3TransformNormal(XMLoadFloat3(&vertex.normal),XMMatrixTranspose(XMMatrixInverse(nullptr,normal_matrix)));
    const float length=XMVectorGetX(XMVector3LengthSq(normal)); require(is_finite(length) && length>1e-16f,"Undefined skin normal");
    XMStoreFloat3(&out.normal,XMVector3Normalize(normal)); require(finite(out.position),"Nonfinite deformed position"); return out;
}
std::vector<SkinBounds> make_influence_bounds(std::span<const prism::Vertex> vertices,std::span<const mesh::Influence> weights,unsigned joints) {
    require(vertices.size()==weights.size() && joints>0 && joints<=mesh::max_skin_joints,"Influence bounds size invalid");
    std::vector<SkinBounds> out(joints);
    for (unsigned i=0;i<vertices.size();++i) {
        influences(weights[i],joints);
        for (unsigned k=0;k<4;++k) if (weights[i].weights[k]>0) expand(out[weights[i].joints[k]],vertices[i].position);
    }
    return out;
}
SkinBounds evaluate_skin_bounds(std::span<const SkinBounds> bounds,std::span<const XMFLOAT4X4> palette) {
    require(bounds.size()==palette.size(),"Influence bound/palette counts differ"); SkinBounds out;
    for (unsigned i=0;i<bounds.size();++i) if (bounds[i].valid) {
        const auto& b=bounds[i]; const auto matrix=XMLoadFloat4x4(&palette[i]);
        const auto& m=palette[i];
        if(m._14==0 && m._24==0 && m._34==0 && m._44==1) {
            // Affine interval arithmetic replaces eight corner transforms. Expand
            // by a few ULPs so cancellation/rounding cannot shrink culling bounds.
            const auto x0=matrix.r[0]*b.minimum.x,x1=matrix.r[0]*b.maximum.x;
            const auto y0=matrix.r[1]*b.minimum.y,y1=matrix.r[1]*b.maximum.y;
            const auto z0=matrix.r[2]*b.minimum.z,z1=matrix.r[2]*b.maximum.z;
            const auto padding=(XMVectorMax(XMVectorAbs(x0),XMVectorAbs(x1))+XMVectorMax(XMVectorAbs(y0),XMVectorAbs(y1))+
                                XMVectorMax(XMVectorAbs(z0),XMVectorAbs(z1))+XMVectorAbs(matrix.r[3]))*(4*std::numeric_limits<float>::epsilon());
            XMFLOAT3 low,high;
            XMStoreFloat3(&low,XMVectorMin(x0,x1)+(XMVectorMin(y0,y1)+(XMVectorMin(z0,z1)+matrix.r[3]))-padding);
            XMStoreFloat3(&high,XMVectorMax(x0,x1)+(XMVectorMax(y0,y1)+(XMVectorMax(z0,z1)+matrix.r[3]))+padding);
            expand(out,low);expand(out,high);
            continue;
        }
        // Preserve the existing interpretation of near-affine imported matrices.
        for (unsigned mask=0;mask<8;++mask) {
            const auto p=XMVectorSet(mask&1 ? b.maximum.x : b.minimum.x,mask&2 ? b.maximum.y : b.minimum.y,mask&4 ? b.maximum.z : b.minimum.z,1);
            XMFLOAT3 transformed; XMStoreFloat3(&transformed,XMVector3TransformCoord(p,matrix)); expand(out,transformed);
        }
    }
    return out;
}
}
