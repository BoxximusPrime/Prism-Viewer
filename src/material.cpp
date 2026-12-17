#include "material.h"

namespace prism::material {
Pbr apply(const Pbr& base,const Override& changes) {
    auto result=base;
    for (std::size_t i=0;i<slot_count;++i) {
        if (changes.textures[i]) result.textures[i].image=*changes.textures[i];
        if (changes.transforms[i].offset) result.textures[i].transform.offset=*changes.transforms[i].offset;
        if (changes.transforms[i].scale) result.textures[i].transform.scale=*changes.transforms[i].scale;
        if (changes.transforms[i].rotation) result.textures[i].transform.rotation=*changes.transforms[i].rotation;
    }
    if (changes.base_color) result.base_color=*changes.base_color;
    if (changes.emissive) result.emissive=*changes.emissive;
    if (changes.metallic) result.metallic=*changes.metallic;
    if (changes.roughness) result.roughness=*changes.roughness;
    if (changes.alpha_cutoff) result.alpha_cutoff=*changes.alpha_cutoff;
    if (changes.normal_scale) result.normal_scale=*changes.normal_scale;
    if (changes.occlusion_strength) result.occlusion_strength=*changes.occlusion_strength;
    if (changes.emissive_strength) result.emissive_strength=*changes.emissive_strength;
    if (changes.alpha) result.alpha=*changes.alpha;
    if (changes.double_sided) result.double_sided=*changes.double_sided;
    return result;
}
}
