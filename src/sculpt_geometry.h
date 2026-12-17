#pragma once

#include "scene.h"
#include "texture_decode.h"
#include <optional>

namespace prism::world {
// Decode an SL sculpt map into one local-space material face. Image rows are
// top-down; coordinates, stitching and mirror/invert flags follow the asset.
std::optional<MeshData> make_sculpt(const texture::Image& image, std::uint8_t type);
}
