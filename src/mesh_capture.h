#pragma once
#include "mesh_decode.h"

namespace prism::mesh {
struct CapturedSkin {Skin skin; std::vector<Influence> influences;};
std::vector<std::uint8_t> capture_skin(const Skin&,std::span<const Influence>);
std::optional<CapturedSkin> read_captured_skin(std::span<const std::uint8_t>,std::size_t vertices);
}
