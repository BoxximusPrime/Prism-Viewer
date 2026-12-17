#pragma once
// Uploading an image as a Second Life texture, as the reference viewer does: the image is scaled to power-of-two sides
// (each side to the nearer power of two, leaning up; 2048 at most), then encoded as a JPEG 2000 codestream (J2C).
// The upload itself is NewFileAgentInventory (session.h): ask, then send the bytes to the uploader it names.
#include "texture_decode.h"
#include "session_messages.h"
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace prism::texture_upload {

inline constexpr std::uint32_t max_side=2048,min_side=4;
// The side a texture gets for an image side of `side` pixels.
std::uint32_t upload_side(std::uint32_t side);
// The image scaled to its upload size (area-averaged when shrinking). Empty image for an empty source.
texture::Image prepare(const texture::Image& source);
bool has_alpha(const texture::Image&);
// A J2C codestream for the image: RGB, or RGBA when it has alpha. Lossless only for small images, as the reference viewer
// offers it. None when the encoder fails.
std::optional<std::vector<std::uint8_t>> encode_j2c(const texture::Image&,bool lossless=false);
// NewFileAgentInventory's request body for a texture going into `folder`.
std::string new_file_body(const session::Uuid& folder,const std::string& name,const std::string& description,std::int32_t expected_cost);

}
