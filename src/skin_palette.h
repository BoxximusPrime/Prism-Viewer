#pragma once
#include "finite.h"
#include "skin_data.h"
#include <DirectXMath.h>
#include <vector>

namespace prism {
// Immutable rig data and one joint publication shared by all of an avatar's skins.
struct SkinBindJoint {
    DirectX::XMFLOAT4X4 left; // inverse Prism basis * SL bind matrix
    DirectX::XMUINT4 joint{};
};
static_assert(sizeof(SkinBindJoint)==80);
struct SkinBinding {std::vector<SkinBindJoint> joints;};
struct SkinJoints {
    std::vector<DirectX::XMFLOAT4X4> world; // SL space; rigid system joints follow skeleton joints
    std::uint64_t revision=0;
};
inline bool valid_skin_palette(std::span<const DirectX::XMFLOAT4X4> palette) {
    if(palette.size()>mesh::max_skin_joints)return false;
    for(const auto& matrix:palette) {
        for(const auto& row:matrix.m)for(auto value:row)if(!is_finite(value))return false;
        const auto determinant=mesh::relative_skin_determinant(std::span<const float,16>(&matrix._11,16));
        if(!is_finite(determinant) || std::abs(determinant)<1e-10f ||
           std::abs(matrix._14)>=1e-6f || std::abs(matrix._24)>=1e-6f ||
           std::abs(matrix._34)>=1e-6f || std::abs(matrix._44-1)>=1e-6f)return false;
    }
    return true;
}

// How much a skin's matrices scale the mesh they deform: the cube root of each one's volume change,
// taken at the middle of their range so a few unusual joints do not decide it. Zero when none is usable.
inline float skin_palette_scale(std::span<const DirectX::XMFLOAT4X4> palette) {
    std::vector<float> scales;scales.reserve(palette.size());
    for(const auto& m:palette) {
        const float volume=std::abs(m._11*(m._22*m._33-m._23*m._32)-m._12*(m._21*m._33-m._23*m._31)+m._13*(m._21*m._32-m._22*m._31));
        if(is_finite(volume) && volume>0)scales.push_back(std::cbrt(volume));
    }
    if(scales.empty())return 0;
    std::nth_element(scales.begin(),scales.begin()+scales.size()/2,scales.end());
    return scales[scales.size()/2];
}

// Validation travels with an immutable publication. A reused vector must get a
// new revision and a new check; callers without one still validate at consumption.
class SkinPaletteValidation {
public:
    SkinPaletteValidation()=default;
    SkinPaletteValidation(const std::vector<DirectX::XMFLOAT4X4>& palette,std::uint64_t revision,
                          const SkinJoints* joints=nullptr,const SkinBinding* binding=nullptr)
        :owner_(&palette),revision_(revision),valid_(valid_skin_palette(palette)),joints_(joints),binding_(binding) {}
    // For a palette certified from its joint and bind factors, whose contents were not formed.
    SkinPaletteValidation(const std::vector<DirectX::XMFLOAT4X4>& palette,std::uint64_t revision,bool valid,
                          const SkinJoints* joints,const SkinBinding* binding)
        :owner_(&palette),revision_(revision),valid_(valid),joints_(joints),binding_(binding) {}
    bool matches(const std::vector<DirectX::XMFLOAT4X4>* palette,std::uint64_t revision) const {
        return revision && revision_==revision && owner_==palette;
    }
    bool valid() const {return valid_;}
    bool source(const std::vector<DirectX::XMFLOAT4X4>* palette,std::uint64_t revision,
                const SkinJoints* joints,const SkinBinding* binding) const {
        return valid_ && matches(palette,revision) && joints && binding && joints_==joints && binding_==binding && joints->revision==revision;
    }
private:
    const std::vector<DirectX::XMFLOAT4X4>* owner_=nullptr;
    std::uint64_t revision_=0;
    bool valid_=false;
    const SkinJoints* joints_=nullptr;
    const SkinBinding* binding_=nullptr;
};
// Forms a deferred palette on demand: the CPU counterpart of the GPU expansion pass.
// Appends binding.joints.size() matrices; returns false, appending nothing, on a bad reference.
inline bool expand_skin_palette(const SkinJoints& joints,const SkinBinding& binding,std::vector<DirectX::XMFLOAT4X4>& out) {
    for(const auto& bind:binding.joints)if(bind.joint.x>=joints.world.size())return false;
    const auto basis=DirectX::XMMatrixSet(1,0,0,0, 0,0,-1,0, 0,1,0,0, 0,0,0,1);
    for(const auto& bind:binding.joints) {
        DirectX::XMFLOAT4X4 value;
        DirectX::XMStoreFloat4x4(&value,DirectX::XMMatrixMultiply(DirectX::XMMatrixMultiply(DirectX::XMLoadFloat4x4(&bind.left),
            DirectX::XMLoadFloat4x4(&joints.world[bind.joint.x])),basis));
        out.push_back(value);
    }
    return true;
}
}
