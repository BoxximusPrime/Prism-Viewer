#pragma once
#include <cstdint>
#include <mutex>
#include <span>
#include <stop_token>
#include <thread>
#include <string>
#include <vector>

namespace prism::texture {
enum class DecodeError { none, invalid, unsupported, too_large, unavailable, cancelled, memory_pressure };
enum class Sampling : unsigned { exact=0, linear_mips=1, srgb_mips=2 };
struct Mip { std::uint32_t width=0,height=0; std::vector<std::uint8_t> rgba; };
// GPU block storage of a compressed image: BC1 (8 bytes a 4x4 block, no alpha) for opaque colour, BC7 (16) for
// the rest. Data maps (normals, roughness and metal) stay BC7, as BC1's 565 endpoints band their lighting.
enum class Blocks : std::uint8_t { none, bc7, bc1 };
inline std::size_t block_bytes(Blocks format) {return format==Blocks::bc1 ? 8 : format==Blocks::bc7 ? 16 : 0;}
inline std::size_t level_bytes(Blocks format,std::uint32_t width,std::uint32_t height) {
    return std::size_t((width+3)/4)*((height+3)/4)*block_bytes(format);
}
struct Image {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> rgba;
    bool opaque = true;
    std::vector<Mip> mips;
    // Server-baked J2C component 4, separate from opacity and color sampling.
    std::vector<std::uint8_t> morph_mask;
    // Blocks for every level (base, then each mip) once compress_image ran, in `block_format`.
    // The base RGBA stays for CPU users (opacity, captures); mip RGBA is dropped
    // because only the GPU upload read it.
    std::vector<std::uint8_t> blocks;
    Blocks block_format = Blocks::none;
    // Not opaque, but its alpha is close enough to on/off to draw as a cutout (alpha_is_mask).
    bool alpha_mask = false;
    // The size of the encoded image this was decoded from, which a reduced decode is smaller than;
    // 0 where it is not known (a local file, a replayed or injected image).
    std::uint32_t source_width = 0, source_height = 0;
};
// True when partial alpha can be drawn as a one-bit cutout instead of blended: almost all
// coverage, per pixel and averaged over 2x2 blocks, lies near 0 or 255. Alpha held in one
// half of the range without reaching its end is deliberate translucency and stays blended.
bool alpha_is_mask(std::span<const std::uint8_t> rgba,std::uint32_t width,std::uint32_t height);
// True when the image varies more down it than across it: hair's strands run across it (along u), not down.
// Reads a grid of at most 64 x 64 points.
bool strands_across(std::span<const std::uint8_t> rgba,std::uint32_t width,std::uint32_t height);
inline std::size_t image_bytes(const Image& image) {
    auto size=image.rgba.size()+image.morph_mask.size()+image.blocks.size(); for(const auto& mip:image.mips) size+=mip.rgba.size(); return size;
}
// Bytes a GPU upload copies: the block levels, or the RGBA levels.
inline std::size_t upload_bytes(const Image& image) {return image.blocks.empty() ? image_bytes(image) : image.blocks.size();}
bool prepare_image(Image& image,unsigned max_dimension,Sampling sampling,std::stop_token stop={});
// Block compression for mipmapped scene textures. Process-wide switch, off by
// default; the viewer turns it on for live sessions.
void set_block_compression(bool enabled);
bool block_compression();
// True for a prepared, mipmapped image larger than a preview whose base level is
// a whole number of 4x4 blocks (a D3D12 requirement for BC formats).
bool compressible(const Image& image,Sampling sampling);
// Encodes every level and drops the mip RGBA: BC1 for an opaque colour image, else BC7. Unchanged when stopped.
bool compress_image(Image& image,Sampling sampling,std::stop_token stop={});
// JPEG2000 decodes (and the mip/BC7 work that follows) allowed at once: half the
// logical cores, between 2 and 8, leaving the rest for the main, render and
// avatar threads. Short of memory fewer run at once: each is admitted by the size
// of its image against memory::Pool::codec, and one alone whatever its size.
unsigned codec_concurrency();
struct CodecStats {std::uint64_t wait_us=0,work_us=0,completed=0;};
CodecStats codec_stats();
struct DecodeResult { DecodeError error = DecodeError::invalid; Image image; bool recovered=false; std::string diagnostic; };

// A decoder stays on its owning thread; each call owns its native codec.
class Decoder {
public:
    Decoder();
    ~Decoder();
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;
    // Recovery is only for transport-complete server payloads, never partial range responses.
    DecodeResult decode(std::span<const std::uint8_t> bytes, std::stop_token stop = {},unsigned maximum=2048,bool partial=false,bool baked=false,bool recover_incomplete=false);
private:
    DecodeResult decode_impl(std::span<const std::uint8_t>,std::stop_token,unsigned,bool,bool);
    std::thread::id owner_;

};
}
