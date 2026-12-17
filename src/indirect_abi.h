#pragma once
#include "scene.h"
#include <DirectXMath.h>
#include <cstddef>
#include <cstdint>

namespace prism::indirect {
// Mirrors the shared scene shader's structured-buffer ABI. The material table
// is shared by faces; object-specific fields are supplied by Object and Frame.
struct alignas(16) Material {
    DirectX::XMFLOAT4 scale_offset, rotation_flags;
    DirectX::XMFLOAT4X4 world;
    DirectX::XMFLOAT4 camera_position, base_color, emissive_strength, pbr_factors, legacy_factors, legacy_specular, object_scale, normal_frame;
    DirectX::XMFLOAT4 uv_rows[12];
    DirectX::XMUINT4 flags;
    // Texture animation (FaceAnimation): start, length, rate, began; mode, size x, size y, and in w the
    // animation clock, written per draw by the direct renderer and from Frame::clock by the shader otherwise.
    DirectX::XMFLOAT4 animation;
    DirectX::XMUINT4 animation_mode;
    // The base map's arrival for the rez effect (Renderer::texture_arrival), read by the direct renderer only.
    DirectX::XMFLOAT4 rez;
};
struct alignas(16) Object {
    DirectX::XMFLOAT4X4 world;
    DirectX::XMFLOAT4 normal[3], tint, scale, sphere;
    DirectX::XMUINT4 skin; // palette base, morph parameters, reserved
    DirectX::XMUINT4 visibility; // view mask, stable input ordinal, skin center base, reserved
};
struct alignas(16) Draw {
    // info: object slot, material slot, vertex descriptor, weight descriptor (0 static).
    // maps0/maps1: six texture descriptors. Dynamic bounds/pose live on Object.
    // index_data: first index in index_view, section index count, selection flags, section ordinal.
    DirectX::XMUINT4 info, maps0, maps1;
    DirectX::XMFLOAT4 face_tint;
    DirectX::XMUINT4 index_data;
    DirectX::XMUINT4 index_view; // D3D12 IBV: address low/high, byte size, format
    DirectX::XMFLOAT4 center; // local section center; index_data.z/w carry selection flags/section ordinal
};
struct Command {std::uint32_t draw=0,index_count=0;}; // view order and merged range
// ExecuteIndirect arguments are tightly packed: a 16-byte IBV followed by a 20-byte draw.
struct PageArguments {
    DirectX::XMUINT4 index_view;
    std::uint32_t index_count=0,instance_count=1,first_index=0;
    std::int32_t base_vertex=0;
    std::uint32_t first_instance=0;
};
struct alignas(16) Frame {
    DirectX::XMFLOAT4 camera, right_tan, up_tan, forward_range;
    DirectX::XMUINT4 limits; // candidate draw count
    DirectX::XMFLOAT4X4 view_projection;
    DirectX::XMFLOAT4 clock; // x: animation_clock()
};
static_assert(sizeof(Vertex)==32 && offsetof(Vertex,position)==0 && offsetof(Vertex,normal)==12 && offsetof(Vertex,texcoord)==24);
static_assert(sizeof(Material)==480 &&sizeof(Object)==192 && sizeof(Draw)==112 && sizeof(Frame)==160 && sizeof(Command)==8);
static_assert(sizeof(PageArguments)==36 && offsetof(PageArguments,index_count)==16 && offsetof(Draw,index_view)==80);
static_assert(offsetof(Material,uv_rows)==224 && offsetof(Material,flags)==416 && offsetof(Draw,index_data)==64);
static_assert(offsetof(Frame,limits)==64 && offsetof(Frame,clock)==144 && offsetof(Material,animation)==432);
}
