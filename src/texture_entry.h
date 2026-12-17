#pragma once

#include "session_messages.h"
#include <array>
#include <optional>
#include <span>
#include <vector>

namespace prism::world {

// Wire values are retained without losing per-face material/texture identity.
struct TextureFace {
    session::Uuid texture{}, material{};
    std::array<std::uint8_t,4> color{255,255,255,255};
    float scale_s = 1.f, scale_t = 1.f;
    std::int16_t offset_s = 0, offset_t = 0, rotation = 0;
    std::uint8_t bump = 0, media = 0, glow = 0;
    bool operator==(const TextureFace&) const = default;
};
struct TextureEntry {
    TextureFace base;
    std::vector<TextureFace> faces;
    const TextureFace& face(std::size_t index) const { return index < faces.size() ? faces[index] : base; }
    bool operator==(const TextureEntry&) const = default;
};

// A missing entry is distinct from an invalid one. Maximum 45 faces / 4096 bytes.
std::optional<TextureEntry> decode_texture_entry(std::span<const std::uint8_t> bytes);
// The wire form decode_texture_entry reads: each field's base value, then the faces that differ from it.
std::vector<std::uint8_t> encode_texture_entry(const TextureEntry&);
// The entry with every face showing `texture` (or only the faces listed); the rest of each face is kept.
TextureEntry with_texture(TextureEntry,const session::Uuid& texture,std::span<const std::uint32_t> only={});
// The face at `index`, made its own (copied from the base) when the entry lists fewer faces.
TextureFace& own_face(TextureEntry&,std::uint32_t index);
// A face with media on it (the media flag of its media byte).
bool has_media(const TextureEntry&);
}
