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
bool has_alpha(const texture::Image&);
// Alpha that hides nothing: at most one pixel in a thousand below 254 (Firestorm's rule, its image upload).
bool empty_alpha(const texture::Image&);
// Quarter turns, and mirrored left to right or top to bottom.
enum class Turn : std::uint8_t { left, right, mirror, flip };
texture::Image turned(const texture::Image&,Turn);
// The part of an image to upload, in its pixels.
struct Crop { double x=0,y=0,width=0,height=0; bool operator==(const Crop&) const=default; };
// The largest crop of this width over height about the middle of `within`; 0: any shape.
Crop shaped_crop(const Crop& within,std::uint32_t width,std::uint32_t height,double aspect);
// `from` with the side or corner (hx, hy: -1, 0 or 1) pulled by dx, dy, or moved whole for 0, 0, kept in the image.
Crop drag_crop(const Crop& from,int hx,int hy,double dx,double dy,std::uint32_t width,std::uint32_t height,double aspect);
struct Size { std::uint32_t width=0,height=0; bool operator==(const Size&) const=default; };
// The sizes a crop can be uploaded at, largest first, none longer than `longest`.
std::vector<Size> sizes(const Crop&,std::uint32_t longest=max_side);
inline constexpr std::uint32_t large_area=1024*1024;  // more pixels than this cost the large texture price
inline constexpr std::uint32_t lossless_area=128*128; // no more than this may be lossless, as in the reference viewer
// The crop scaled to its upload size, area-averaged when shrinking. Empty image for an empty source.
texture::Image prepare(const texture::Image& source,const Crop&,const Size&,bool drop_alpha=false);
// A J2C codestream for the image: RGB, or RGBA when it has alpha. Lossless only for small images, as the reference viewer
// offers it. None when the encoder fails.
std::optional<std::vector<std::uint8_t>> encode_j2c(const texture::Image&,bool lossless=false);
// NewFileAgentInventory's request body for a new asset going into `folder`: a texture, or what the two types name.
std::string new_file_body(const session::Uuid& folder,const std::string& name,const std::string& description,std::int32_t expected_cost,
                          const std::string& asset_type="texture",const std::string& inventory_type="texture");

}
