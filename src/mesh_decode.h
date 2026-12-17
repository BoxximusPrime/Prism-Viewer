#pragma once

#include "scene.h"
#include "skin_data.h"
#include <optional>
#include <span>
#include <stop_token>
#include <array>

namespace prism::mesh {

enum class DecodeError { none, invalid, unsupported_version, rigged, too_large, cancelled };
struct BlockRange { std::size_t offset=0, size=0; };
// Matrices retain the asset's SL-space, row-vector convention. Conversion to
// renderer coordinates happens once when resolving the binding.
using SkinMatrix = std::array<float,16>;
struct Skin {
    std::vector<std::string> joints;
    SkinMatrix bind_shape{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    std::vector<SkinMatrix> inverse_bind, alternate_bind;
    float pelvis_offset=0;
    bool lock_scale=false;
    // Slots whose inverse bind matrix was unusable (non-finite, out of range, singular or not affine), each now
    // holding a usable slot's matrix. Old exporters wrote uninitialized memory for joints no vertex is weighted
    // to, which the reference viewer reads without complaint (DEMO signs on 2014 clothing). Empty when none were;
    // a mesh whose weights use a repaired slot is rejected (mesh_assets.cpp).
    std::vector<std::uint8_t> repaired;
};
struct SkinResult { DecodeError error=DecodeError::invalid; Skin skin; };
struct Header {
    std::size_t header_bytes = 0, offset = 0, size = 0;
    unsigned lod = 0; // 0 lowest through 3 highest
    std::optional<BlockRange> skin;
};
struct HeaderResult { DecodeError error = DecodeError::invalid; Header header; };
struct MeshResult { DecodeError error = DecodeError::invalid; MeshData mesh; std::vector<Influence> influences; };
// Opt-in capture only: the compressed LOD may contain content metadata and
// must remain local. Header fields are numeric; the original header is omitted.
struct DecodeFailure {
    unsigned stage = 0, lod = 0, header_bytes = 0, lod_offset = 0, lod_size = 0, received_prefix_bytes = 0;
    DecodeError error = DecodeError::invalid;
    std::vector<std::uint8_t> lod_data;
};

// Header offsets are relative to the end of the parsed binary-LLSD header.
HeaderResult decode_header(std::span<const std::uint8_t> bytes,unsigned max_lod=3,bool allow_skin=false);
MeshResult decode_lod(std::span<const std::uint8_t> compressed, std::stop_token stop = {}, unsigned skin_joints=0);
SkinResult decode_skin(std::span<const std::uint8_t> compressed,std::stop_token stop = {});
bool valid_skin(const Skin& skin);
bool valid_influences(std::span<const Influence> influences,unsigned joints);

}
