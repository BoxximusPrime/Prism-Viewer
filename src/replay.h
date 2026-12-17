#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace prism {

struct TerrainPatch {
    std::uint16_t id;
    std::array<float, 256> heights;
};

struct LayerPacket {
    std::uint32_t sequence;
    bool reliable;
    std::vector<std::uint32_t> acknowledgements;
    std::vector<TerrainPatch> patches;
};

std::optional<std::vector<TerrainPatch>> decode_terrain(std::span<const std::uint8_t> data);
std::optional<LayerPacket> decode_layer_packet(std::span<const std::uint8_t> data);

}
