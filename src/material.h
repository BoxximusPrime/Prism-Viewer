#pragma once

#include "session_messages.h"
#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace prism::llsd {struct Value;}

namespace prism::material {
enum class Alpha { opaque, mask, blend };
enum class Slot : unsigned { base_color, normal, metallic_roughness, emissive, occlusion, count };
inline constexpr std::size_t slot_count=unsigned(Slot::count);

struct Transform {
    std::array<float,2> offset{0,0}, scale{1,1};
    float rotation=0;
    bool operator==(const Transform&) const = default;
};
struct Texture {
    std::optional<session::Uuid> image;
    Transform transform;
    bool operator==(const Texture&) const = default;
};
struct Pbr {
    std::array<Texture,slot_count> textures;
    std::array<float,4> base_color{1,1,1,1};
    std::array<float,3> emissive{0,0,0};
    float metallic=1, roughness=1, alpha_cutoff=.5f, normal_scale=1, occlusion_strength=1, emissive_strength=1;
    Alpha alpha=Alpha::opaque;
    bool double_sided=false;
    bool operator==(const Pbr&) const = default;
};
struct TransformOverride {
    std::optional<std::array<float,2>> offset, scale;
    std::optional<float> rotation;
    bool operator==(const TransformOverride&) const = default;
};
struct Override {
    // Outer optional means supplied; an empty inner optional removes a map.
    std::array<std::optional<std::optional<session::Uuid>>,slot_count> textures;
    std::array<TransformOverride,slot_count> transforms;
    std::optional<std::array<float,4>> base_color;
    std::optional<std::array<float,3>> emissive;
    std::optional<float> metallic, roughness, alpha_cutoff, normal_scale, occlusion_strength, emissive_strength;
    std::optional<Alpha> alpha;
    std::optional<bool> double_sided;
    bool operator==(const Override&) const = default;
};
struct TerrainOverrides {std::array<Override,4> layers; bool operator==(const TerrainOverrides&) const = default;};
struct FaceOverride { std::uint8_t face=0; Override value; bool operator==(const FaceOverride&) const = default; };
struct OverrideUpdate {
    std::uint64_t region=0; std::uint32_t local_id=0;
    // EventQueue updates have arrival order, not a UDP packet sequence.
    std::optional<std::uint32_t> sequence;
    std::vector<FaceOverride> faces;
    bool operator==(const OverrideUpdate&) const = default;
};
enum class AssetEncoding : unsigned { unknown, binary, binary_header, xml, notation, gzip, zlib, count };
enum class AssetFailure : unsigned { none, size, unsupported_encoding, binary_decode, root_type, type_missing, type_invalid,
                                      version_missing, version_invalid, data_missing, data_invalid, gltf, count };
enum class GltfFailure : unsigned { none, size, json, root, required_extension, material_fields, pbr_fields,
                                   base_texture, orm_texture, normal_texture, occlusion_texture, emissive_texture,
                                   texture_factors, material_extensions, exception, count };
enum class TextureFailure : unsigned { none, info, coordinates, arrays, texture_index, image_index, uri_missing,
                                      uri_invalid, transform, unsupported_coordinates, count };
enum class UriShape : unsigned { none, non_string, empty, uuid_shape, http, data, relative, other, count };
// Whitelisted numeric information only. No remote strings or identities.
struct ParseDiagnostics {
    AssetEncoding encoding=AssetEncoding::unknown; AssetFailure asset=AssetFailure::none;
    GltfFailure gltf=GltfFailure::none; TextureFailure texture=TextureFailure::none; UriShape uri=UriShape::none;
    std::uint32_t body_bytes=0, json_bytes=0;
};
Pbr apply(const Pbr& base,const Override& changes);
// Parses a bounded SL glTF material. Referenced images must be UUIDs; this
// function never reads paths or follows URLs.
std::optional<Pbr> parse_gltf(std::string_view document,ParseDiagnostics* diagnostics=nullptr);
std::optional<Pbr> parse_asset(std::span<const std::uint8_t> bytes,ParseDiagnostics* diagnostics=nullptr);
std::optional<OverrideUpdate> parse_override(std::string_view notation);
bool valid_override(const OverrideUpdate& update);
std::optional<Override> decode_override(const llsd::Value& value);
bool valid_terrain_overrides(const TerrainOverrides& value);
}
