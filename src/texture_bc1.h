#pragma once
#include <cstdint>
#include <span>
#include <stop_token>
#include <vector>

namespace prism::texture {
// BC1 block encoder for opaque colour textures: two RGB565 endpoints and four colours on the line between them,
// 8 bytes per 4x4 block, half of BC7. Always the four-colour mode (first endpoint greater), so no texel decodes
// as clear. Partial edge blocks repeat their last row/column.
inline constexpr std::size_t bc1_block_bytes=8;
// Encodes one RGBA8 level into `out` (resized); alpha is ignored. False when stopped.
bool encode_bc1(std::span<const std::uint8_t> rgba,std::uint32_t width,std::uint32_t height,
                std::vector<std::uint8_t>& out,std::stop_token stop={});
// Decodes one block (either mode) to RGBA, for what reads the image on the CPU.
void decode_bc1_block(const std::uint8_t* block,std::uint8_t rgba[64]);
}
