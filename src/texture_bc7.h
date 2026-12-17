#pragma once
#include <cstdint>
#include <span>
#include <stop_token>
#include <vector>

namespace prism::texture {
// BC7 block encoder for streamed textures: mode 6 (one subset, RGBA endpoints with a p-bit, 4-bit indices), and
// for blocks that are not solid, mode 5 (colour and alpha on separate lines) when it shows less error. 16 bytes
// per 4x4 block; partial edge blocks repeat their last row/column. Fast enough for decode workers (two modes at
// most); quality is close to the source for photographic and painted textures, mode 6 keeps alpha gradients that
// BC1/BC3 would band, and mode 5 keeps clear texels clear beside solid ones.
inline constexpr std::size_t bc7_block_bytes=16;
inline std::size_t bc7_level_bytes(std::uint32_t width,std::uint32_t height) {
    return std::size_t((width+3)/4)*((height+3)/4)*bc7_block_bytes;
}
// Encodes one RGBA8 level into `out` (resized). False when stopped.
bool encode_bc7(std::span<const std::uint8_t> rgba,std::uint32_t width,std::uint32_t height,
                std::vector<std::uint8_t>& out,std::stop_token stop={});
// Reference decoder for one block (modes 5 and 6, which the encoder writes; other modes decode to zero).
// Used by tests and validation; the GPU decodes at sampling time.
void decode_bc7_block(const std::uint8_t* block,std::uint8_t rgba[64]);
}
