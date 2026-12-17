#pragma once
#include "avatar_mesh.h"
#include <array>

namespace prism::avatar {
enum class MorphOperation { direct, cleavage, direction };
struct ResolvedMorph {
    unsigned parameter=0, morph=0;
    MorphOperation operation=MorphOperation::direct;
    DirectX::XMFLOAT3 direction{};
};
struct SystemPart {
    std::shared_ptr<const SystemMesh> mesh;
    SystemSkin skin;
    std::vector<ResolvedMorph> morphs;
    bool rigid=false;
};
struct MorphMask {
    unsigned width=0,height=0;
    std::span<const std::uint8_t> pixels;
};
using MorphMasks=std::array<MorphMask,11>;
struct SystemGeometry {
    // Shape and masks change this base; animated morph deltas remain a separate GPU stream.
    std::vector<prism::Vertex> vertices;
    std::vector<DirectX::XMFLOAT3> binormals;
    std::vector<float> normal_lengths;
    unsigned pending_masks=0, normal_fallbacks=0;
};
SystemPart resolve_system_part(const AvatarDefinition&,unsigned mesh_index,std::shared_ptr<const SystemMesh>);
// Produces Prism-space geometry, shared by every LOD that references this base mesh.
void deform_system_part(const AvatarDefinition&,const SystemPart&,const AvatarShape&,const MorphMasks&,SystemGeometry&,bool animated_base=false);
std::optional<unsigned> animated_morph_channel(std::string_view);
std::shared_ptr<const MorphData> prepare_avatar_morphs(const AvatarDefinition&,const SystemPart&,const AvatarShape&,const SystemGeometry&);
Vertex morph_vertex(const Vertex&,const MorphData&,unsigned vertex,const MorphWeights&);
void build_system_palette(const SystemPart&,const SkeletonPose&,std::vector<DirectX::XMFLOAT4X4>&);
}
