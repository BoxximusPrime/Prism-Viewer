#pragma once
// Avatar texture layers composited on the CPU: what the baking service makes of the worn wearables for one
// bake slot (head, upper, lower, eyes, skirt, hair, left arm, left leg, aux 1-3), built here from the layer
// sets of avatar_lad.xml so a change of clothes shows before the server's bake comes back.
//
// Pure functions of their inputs: no threads, no I/O, no asset requests. The caller supplies the worn
// wearables (their parameters and texture ids, as in their assets), the decoded wearable textures and the
// static mask and colour images the layer sets name. A texture that is not supplied is left out of the
// picture and counted in `missing`, so the caller can show what it has and composite again later.
//
// Behaviour follows the reference viewer's LLTexLayerSet/LLTexLayer/LLTexLayerParam rendering: colour layers
// in definition order, one pass per worn wearable for a layer that draws a wearable's texture (innermost
// first), colours from colour parameters and global colours, alpha parameters accumulated into a mask the
// layer is blended through, then the set's alpha cleared and multiplied by its visibility-mask layers (alpha
// wearables). Bump layers and morph masks are not composited.
#include "avatar_definition.h"
#include "avatar_textures.h"
#include "texture_decode.h"
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace prism::avatar {
// A static layer image: 1 channel (a mask or grey) or 4 (RGBA), rows from the top.
struct LayerImage {
    std::uint32_t width=0,height=0,channels=0;
    std::vector<std::uint8_t> pixels;
};
// The TGA files the reference viewer ships for its layers: uncompressed or run-length encoded, 8-bit grey or
// 24/32-bit colour, either row order. Null for anything else or a truncated file.
std::optional<LayerImage> decode_tga(std::span<const std::uint8_t>);

// One worn wearable, as its asset states it (session::WearableAsset): its type (0 shape ... 16 universal), its
// visual parameters by id and its textures by TextureEntry index.
struct WornWearable {
    unsigned type=0;
    std::map<unsigned,float> parameters;
    std::map<unsigned,session::Uuid> textures;
};
struct CompositeSources {
    // A static image by file name ("head_color.tga"); null when it is missing.
    std::function<const LayerImage*(std::string_view)> file;
    // A wearable texture's decoded image; null while it is not loaded.
    std::function<std::shared_ptr<const texture::Image>(const session::Uuid&)> image;
};
struct CompositeNeeds {
    std::vector<session::Uuid> images; // wearable textures, each once
    std::vector<std::string> files;    // static images, each once
};
struct CompositeResult {
    std::shared_ptr<texture::Image> image; // size x size RGBA, rows from the top, no mips
    unsigned missing=0;                    // wearable textures that were needed and not supplied
    bool invisible=false;                  // an alpha wearable hides the whole region
};
// What compositing `slot` reads. `worn` lists every worn wearable, innermost first within a type.
CompositeNeeds composite_needs(const AvatarDefinition&,std::span<const WornWearable> worn,BakeSlot slot);
// Composites `slot` at size x size (a power of two, 16 to 2048). Null image when the definition has no layer set for it.
CompositeResult composite(const AvatarDefinition&,std::span<const WornWearable> worn,BakeSlot slot,unsigned size,const CompositeSources&);
// The wearable types whose change can change `slot`'s composite, as a bit per type.
std::uint32_t composite_wearables(const AvatarDefinition&,BakeSlot slot);
}
