#pragma once

#include "material.h"
#include "llsd_binary.h"
#include <map>

namespace prism::legacy {
struct Material {
    material::Texture normal, specular;
    std::array<std::uint8_t,4> specular_color{255,255,255,255};
    std::uint8_t exponent=51, environment=0, alpha_mode=1, alpha_cutoff=0;
    bool operator==(const Material&) const = default;
};
std::optional<Material> parse_material(const llsd::Value& value);
bool valid_material(const Material& value);
// RenderMaterials uses zlib-compressed binary LLSD inside an XML binary field.
// Only requested IDs are accepted; missing IDs are returned as missing.
std::optional<std::string> make_request(std::span<const session::Uuid> ids);
std::optional<std::map<session::Uuid,Material>> parse_response(std::string_view xml,std::span<const session::Uuid> requested);
// One face's material for a RenderMaterials PUT: the material, or none to take it off the face.
struct FaceMaterial {std::uint32_t local=0;std::uint8_t face=0;std::optional<Material> material;};
// The PUT body that sets them (FullMaterialsPerFace, zipped as the request is), or none for no faces or more than
// put_limit (the simulator's default MaxMaterialsPerTransaction).
inline constexpr std::size_t put_limit=50;
std::optional<std::string> make_put(std::span<const FaceMaterial> faces);
}
