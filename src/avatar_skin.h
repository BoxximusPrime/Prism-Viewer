#pragma once
#include "avatar_definition.h"
#include "mesh_decode.h"
#include <optional>

namespace prism::avatar {
struct SkeletonPose {
    std::vector<DirectX::XMFLOAT4> rotations;
    std::vector<DirectX::XMFLOAT4X4> world;
};
struct ResolvedSkin {
    std::vector<std::uint16_t> joints;
    // Per slot, the attachment point it is rigged to (the reference viewer's attachment points are nodes of
    // its joint tree, so a skin may name one), or no_joint. Such a slot's joint is the point's bone. Empty: none.
    std::vector<std::uint16_t> attachments;
    std::vector<DirectX::XMFLOAT4X4> bind;
    std::vector<std::optional<DirectX::XMFLOAT3>> position_overrides;
    float pelvis_offset=0;
    bool lock_scale=false;
    unsigned fallback_joints=0;
};
struct SkinOverrideInput {
    const ResolvedSkin* skin=nullptr;
    // Original asset UUID sort rank, preserved in replay. Zero is not a rank.
    std::uint32_t rank=0;
};
struct ShapeOverrides {
    std::vector<std::uint32_t> position_winners, scale_winners;
    // By attachment point index: a skin's position override for that point, and the rank that set it.
    std::vector<std::optional<DirectX::XMFLOAT3>> attachment_positions;
    std::vector<std::uint32_t> attachment_winners;
    float pelvis_offset=0;
    const DirectX::XMFLOAT3* attachment_position(unsigned point) const {
        return point<attachment_positions.size() && attachment_positions[point] ? &*attachment_positions[point] : nullptr;
    }
};
struct SkinBounds {
    DirectX::XMFLOAT3 minimum{}, maximum{};
    bool valid=false;
};
struct SkinSample {
    DirectX::XMFLOAT3 position{}, normal{};
    bool degenerate_normal=false;
};

ResolvedSkin resolve_skin(const SkeletonDefinition& skeleton,std::span<const AttachmentDefinition> attachments,const mesh::Skin& skin);
// Start from the shape each time. Removing a mesh then restores its shaped values.
ShapeOverrides apply_skin_overrides(const SkeletonDefinition& skeleton,std::span<const SkinOverrideInput> bindings,
                                   std::span<LocalTransform> shaped_joints);
void evaluate_skeleton(const SkeletonDefinition& skeleton,std::span<const LocalTransform> locals,SkeletonPose& pose);
void build_skin_palette(const ResolvedSkin& skin,const SkeletonPose& pose,std::vector<DirectX::XMFLOAT4X4>& palette);
// position: a skin's override of the point's position on its bone, if any.
DirectX::XMFLOAT4X4 attachment_transform(const AttachmentDefinition& attachment,std::span<const LocalTransform> locals,const SkeletonPose& pose,
                                         const DirectX::XMFLOAT3* position=nullptr);
constexpr unsigned attachment_selector(std::uint8_t state) { return ((unsigned(state)>>4)|(unsigned(state)<<4))&0x7f; }
// The oracle and bounds use the same Prism-space geometry as the GPU path.
SkinSample skin_vertex(const prism::Vertex& vertex,const mesh::Influence& influence,std::span<const DirectX::XMFLOAT4X4> palette);
std::vector<SkinBounds> make_influence_bounds(std::span<const prism::Vertex> vertices,std::span<const mesh::Influence> influences,unsigned joints);
SkinBounds evaluate_skin_bounds(std::span<const SkinBounds> influence_bounds,std::span<const DirectX::XMFLOAT4X4> palette);
}
