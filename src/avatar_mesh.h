#pragma once
#include "avatar_definition.h"
#include "avatar_skin.h"
#include "scene.h"
#include <memory>
#include <stop_token>

namespace prism::avatar {
struct MorphDelta {
    std::uint32_t vertex=0;
    DirectX::XMFLOAT3 position{}, normal{}, binormal{};
    DirectX::XMFLOAT2 texcoord{};
};
struct SystemMorph {
    std::string name;
    std::vector<MorphDelta> deltas;
};
struct SystemMesh {
    // LLM coordinates remain in SL space. LODs share the base mesh's vertex/morph data.
    LocalTransform transform;
    std::shared_ptr<const SystemMesh> reference;
    std::vector<prism::Vertex> vertices;
    std::vector<DirectX::XMFLOAT3> binormals;
    std::vector<DirectX::XMFLOAT2> detail_texcoords;
    std::vector<float> packed_weights;
    std::vector<std::string> joint_names;
    std::vector<std::uint32_t> indices;
    std::vector<SystemMorph> morphs;
    std::map<std::uint32_t,std::uint32_t> remaps;
    std::size_t bytes() const;
};
enum class SystemMeshError { none, invalid, too_large, cancelled };
struct SystemMeshResult {SystemMeshError error=SystemMeshError::invalid; std::shared_ptr<const SystemMesh> mesh;};
inline constexpr std::size_t system_mesh_file_limit=8*1024*1024, system_morph_delta_limit=262144;
SystemMeshResult decode_system_mesh(std::span<const std::uint8_t> bytes,std::shared_ptr<const SystemMesh> reference={},std::stop_token stop={});
struct SystemSkin {ResolvedSkin binding;std::vector<mesh::Influence> influences;};
// Weighted system meshes use adjacent entries in a skeleton-ordered pivot palette.
// Their legacy mesh-node transform is not part of this deformation.
SystemSkin resolve_system_skin(const SkeletonDefinition&,const SystemMesh&);
}
