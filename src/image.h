#pragma once
#include <cstdint>
#include <filesystem>
#include <span>

namespace prism {
void save_bmp(const std::filesystem::path& path, unsigned width, unsigned height, std::span<const std::uint8_t> rgba);
}
