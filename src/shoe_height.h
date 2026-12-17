#pragma once
#include "avatar_skin.h"
#include "scene.h"
#include <array>
#include <optional>
#include <span>
#include <string_view>

// Auto hover height from shoes (doc/shoe-height.md): the avatar is sampled in its shaped rest pose
// (T-pose), never shown, and the hover height is whatever puts the lowest visible vertex of the
// chosen attachment on the ground.
namespace prism::avatar {
// Whether an attachment's name reads as footwear: whole English words such as "Heels" or "boots".
bool likely_footwear(std::string_view name);
// Height under x,y of the simulator's support plane (normal xyz, dot(normal,p)=w, region coordinates),
// or none when the plane is too steep to measure on.
std::optional<float> support_height(const std::array<float,4>& plane,float x,float y);
// Lower `lowest` to the lowest Second Life height (Prism y) of the faces of a mesh that `hidden`
// (one per face, missing ones shown) does not hide: a rigid prim placed by `placement` (Prism mesh
// space to Prism avatar-root space), or a rigged mesh by its palette. False on a nonfinite vertex.
bool lowest_rigid(const MeshData&,std::span<const unsigned char> hidden,const DirectX::XMFLOAT4X4& placement,float& lowest);
bool lowest_skinned(const MeshData&,std::span<const mesh::Influence>,std::span<const unsigned char> hidden,
                    std::span<const DirectX::XMFLOAT4X4> palette,float& lowest);
}
