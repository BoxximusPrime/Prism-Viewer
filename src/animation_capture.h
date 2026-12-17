#pragma once
#include "animation_decode.h"
#include <optional>

namespace prism::animation {
// Local typed capture retains decoded float keys exactly; source asset headers are omitted.
std::vector<std::uint8_t> capture_clip(const Clip& clip);
std::optional<Clip> read_captured_clip(std::span<const std::uint8_t> bytes);
}
