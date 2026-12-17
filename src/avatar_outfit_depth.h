#pragma once
#include "avatar_pose.h"
#include "scene.h"
#include <climits>
#include <span>
#include <stop_token>

namespace prism::avatar {
// One mesh an avatar wears, for measuring how open the far sides of its skin's thin parts are
// against everything else it wears (SkinSettings::outfit). A rigged mesh is placed by its geometry
// in the rig and the rest pose's palette for it; a rigid one by `placement`, from its mesh to the
// avatar's root, in Prism axes, as the rest pose holds its attachment point.
struct OutfitMesh {
    std::shared_ptr<const MeshData> mesh;
    std::shared_ptr<const std::vector<mesh::Influence>> influences;
    unsigned geometry=UINT_MAX;
    DirectX::XMFLOAT4X4 placement{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    // Faces that block nothing: fully transparent, or showing an invisible image. Missing faces block.
    std::vector<bool> hidden;
    // Skin to measure; every mesh blocks light, skin included.
    bool skin=false;
    // Per face of a rigged mesh: 0 not skin, 1 showing a bake painted on the body, 2 showing the head's.
    std::vector<std::uint8_t> skin_faces;
};
struct OutfitDepth {
    // For each skin mesh, its openness per vertex in the rest pose (skin_thickness.h, skin_depth),
    // measured against all the meshes together; null for the others, for any that could not be
    // placed, and for all when openness was not asked for. Values are bytes, 255 open, padded with
    // 255 to whole words (SkinOpenness).
    std::vector<std::shared_ptr<const SkinOpenness>> open;
    // For each mesh, a bit per face (of the first 32) that is a layer painted over the head's skin:
    // a rigged face that is not skin itself but lies on it, within skin_layer_reach of the head's
    // skin and facing the same way, such as a mesh head's lip layer for lipstick appliers, or an
    // eyeshadow or brow layer. The scene shades those as skin (world_scene.cpp, bind_surfaces).
    std::vector<std::uint32_t> layers;
};
inline constexpr float skin_layer_reach=.003f; // metres from the skin a layer may lie
// `openness`: measures openness and leaves layers empty; otherwise finds layers alone, which is
// quick (only the head's skin is placed whole, and a few hundred vertices of each other face).
OutfitDepth outfit_depth(const EvaluatedPose& rest,std::span<const OutfitMesh> meshes,bool openness,std::stop_token stop={});
}
