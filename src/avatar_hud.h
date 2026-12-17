#pragma once
#include "avatar_definition.h"
#include "scene.h"
#include <functional>
#include <optional>

namespace prism::avatar::hud {
struct View {
    unsigned width=1,height=1;
    float zoom=1,near_depth=-1,far_depth=1;
    float aspect() const;
    // Geometry uses Prism coordinates: X is HUD depth, Y is up, Z is right.
    DirectX::XMFLOAT4X4 projection() const;
};
DirectX::XMFLOAT4X4 anchor(const AttachmentDefinition&,float aspect);
DirectX::XMFLOAT4X4 transform(DirectX::XMFLOAT3 position,DirectX::XMFLOAT4 rotation,DirectX::XMFLOAT3 scale);
struct Hit {
    unsigned face=0;
    float depth=0;
    DirectX::XMFLOAT2 uv{};
    DirectX::XMFLOAT2 st{};
    // Simulator coordinates, suitable for SurfaceInfo in an explicit HUD touch.
    DirectX::XMFLOAT3 position{},normal{},binormal{};
};
// Exact CPU triangles are visited only for pointer picking, never during animation.
// The optional predicate rejects hidden/transparent pixels using the resolved face.
std::optional<Hit> pick(const MeshData&,const DirectX::XMFLOAT4X4& transform,const View&,float x,float y,
                       const std::function<bool(const Hit&)>& visible = {},std::optional<DirectX::XMFLOAT3> planar_scale = {});
}
