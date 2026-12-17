// Prism's protocol implementation is checked against the reference in third_party/sl/.
#include "replay.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>

namespace prism {
namespace {

class Bits {
public:
    explicit Bits(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

    bool read(unsigned count, std::uint32_t& result)
    {
        if (count > 32 || count > bytes_.size() * 8 - position_) return false;
        result = 0;
        unsigned shift = 0;
        while (count) {
            const unsigned chunk = std::min(count, 8u);
            std::uint32_t value = 0;
            for (unsigned i = 0; i < chunk; ++i, ++position_)
                value = (value << 1) | ((bytes_[position_ / 8] >> (7 - position_ % 8)) & 1);
            result |= value << shift;
            shift += chunk;
            count -= chunk;
        }
        return true;
    }

private:
    std::span<const std::uint8_t> bytes_;
    std::size_t position_ = 0;
};

struct Tables {
    std::array<int, 256> order{};
    std::array<float, 256> cosine{};

    Tables()
    {
        int index = 0;
        for (int diagonal = 0; diagonal <= 30; ++diagonal) {
            const int low = std::max(0, diagonal - 15);
            const int high = std::min(15, diagonal);
            for (int step = 0; step <= high - low; ++step) {
                const int x = diagonal % 2 ? high - step : low + step;
                const int y = diagonal - x;
                order[y * 16 + x] = index++;
            }
        }
        constexpr float pi = 3.1415926535897932384626433832795f;
        for (int u = 0; u < 16; ++u) {
            const float scale = std::sqrt((u == 0 ? 1.f : 2.f) / 16.f);
            for (int n = 0; n < 16; ++n)
                cosine[u * 16 + n] = scale * std::cos(pi * (float(n) + .5f) * float(u) / 16.f);
        }
    }
};

void inverse_transform(const std::array<int, 256>& coefficients, float offset, unsigned range,
                       unsigned quant, std::array<float, 256>& heights)
{
    static const Tables tables;
    std::array<float, 256> block{}, columns{};
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
            block[y * 16 + x] = float(coefficients[tables.order[y * 16 + x]]) * (1.f + 2.f * (x + y));
    for (int x = 0; x < 16; ++x)
        for (int n = 0; n < 16; ++n) {
            float sum = 0.f;
            for (int u = 0; u < 16; ++u) sum += block[u * 16 + x] * tables.cosine[u * 16 + n];
            columns[n * 16 + x] = sum;
        }
    const float mult = float(range) / float(1u << quant);
    const float add = mult * float(1u << (quant - 1)) + offset;
    for (int y = 0; y < 16; ++y)
        for (int n = 0; n < 16; ++n) {
            float sum = 0.f;
            for (int u = 0; u < 16; ++u) sum += columns[y * 16 + u] * tables.cosine[u * 16 + n];
            heights[y * 16 + n] = sum * mult + add;
        }
}

std::uint32_t big_endian(std::span<const std::uint8_t> data)
{
    return (std::uint32_t(data[0]) << 24) | (std::uint32_t(data[1]) << 16) |
           (std::uint32_t(data[2]) << 8) | data[3];
}

}

std::optional<std::vector<TerrainPatch>> decode_terrain(std::span<const std::uint8_t> data)
{
    if (data.size() > 65535) return std::nullopt;
    Bits bits(data);
    std::uint32_t stride, size, layer;
    // shortcut: only 16x16 land patches, add reference fixtures before supporting other layers or sizes.
    if (!bits.read(16, stride) || !bits.read(8, size) || !bits.read(8, layer) ||
        size != 16 || layer != 'L') return std::nullopt;
    // The viewer replaces the transmitted stride with its destination stride.
    (void)stride;
    std::vector<TerrainPatch> patches;
    for (;;) {
        std::uint32_t packed;
        if (!bits.read(8, packed)) return std::nullopt;
        if (packed == 97) return patches;
        if (patches.size() == 1024) return std::nullopt;
        std::uint32_t offset_bits, range, id;
        if (!bits.read(32, offset_bits) || !bits.read(16, range) || !bits.read(10, id)) return std::nullopt;
        const float offset = std::bit_cast<float>(offset_bits);
        if (!std::isfinite(offset)) return std::nullopt;
        const unsigned word_bits = (packed & 15) + 2;
        const unsigned quant = (packed >> 4) + 2;
        std::array<int, 256> coefficients{};
        for (int& coefficient : coefficients) {
            std::uint32_t flag;
            if (!bits.read(1, flag)) return std::nullopt;
            if (!flag) continue;
            if (!bits.read(1, flag)) return std::nullopt;
            if (!flag) break;
            std::uint32_t negative, magnitude;
            if (!bits.read(1, negative) || !bits.read(word_bits, magnitude)) return std::nullopt;
            coefficient = negative ? -int(magnitude) : int(magnitude);
        }
        TerrainPatch patch{static_cast<std::uint16_t>(id), {}};
        inverse_transform(coefficients, offset, range, quant, patch.heights);
        for (float h : patch.heights) if (!std::isfinite(h)) return std::nullopt;
        patches.push_back(patch);
    }
}

std::optional<LayerPacket> decode_layer_packet(std::span<const std::uint8_t> data)
{
    constexpr std::size_t header = 6, max_packet = 65535;
    if (data.size() < header + 1 || data.size() > max_packet) return std::nullopt;
    LayerPacket packet{big_endian(data.subspan(1, 4)), bool(data[0] & 0x40), {}, {}};
    std::size_t body_end = data.size();
    if (data[0] & 0x10) {
        const std::size_t count = data.back();
        if (count * 4 + 1 > body_end - (header + 1)) return std::nullopt;
        body_end -= count * 4 + 1;
        for (std::size_t i = 0; i < count; ++i)
            packet.acknowledgements.push_back(big_endian(data.subspan(body_end + i * 4, 4)));
    }
    std::vector<std::uint8_t> decoded(data.begin(), data.begin() + header);
    if (data[0] & 0x80) {
        for (std::size_t i = header; i < body_end;) {
            const auto value = data[i++];
            if (value) {
                if (decoded.size() == max_packet) return std::nullopt;
                decoded.push_back(value);
                continue;
            }
            std::size_t count = 0;
            while (i < body_end && data[i] == 0) {
                if (count > max_packet - 256) return std::nullopt;
                count += 256;
                ++i;
            }
            if (i == body_end) return std::nullopt;
            count += data[i++];
            if (count > max_packet - decoded.size()) return std::nullopt;
            decoded.insert(decoded.end(), count, 0);
        }
    } else {
        decoded.insert(decoded.end(), data.begin() + header, data.begin() + body_end);
    }
    if (decoded.size() < header + 1 || decoded[header] != 11) return std::nullopt;
    const std::size_t payload = header + 1 + decoded[5];
    if (payload > decoded.size() || decoded.size() - payload < 3 || decoded[payload] != 'L') return std::nullopt;
    const std::size_t size = decoded[payload + 1] | (std::size_t(decoded[payload + 2]) << 8);
    if (size != decoded.size() - payload - 3) return std::nullopt;
    auto patches = decode_terrain(std::span(decoded).subspan(payload + 3));
    if (!patches) return std::nullopt;
    packet.patches = std::move(*patches);
    return packet;
}

}
