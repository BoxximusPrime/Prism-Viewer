#pragma once

#include "legacy_material.h"
#include "texture_entry.h"
#include <limits>

namespace prism::material {
// CPU reference for the direct renderer. IDs stay as asset identities until
// the scene bridge resolves them to generation-checked GPU texture handles.
enum class SurfaceModel { legacy, pbr, terrain };
enum class SurfaceAlpha { automatic, opaque, mask, blend, emissive };
// A face whose own alpha is under this shows nothing, whatever its map: Second Life discards every blended fragment
// fainter than it before the lighting (lldrawpoolalpha.cpp, MINIMUM_ALPHA, about 1/255), so a face set to an alpha
// byte of 1, as glowing sheets of snow and light are to hide all but their glow, is not drawn (WorldScene::bind_surfaces).
inline constexpr float clear_alpha=.004f;
enum class SurfaceSlot : unsigned { base_color, normal, metallic_roughness, emissive, occlusion, legacy_specular, count };
struct Surface {
    SurfaceModel model=SurfaceModel::legacy;
    SurfaceAlpha alpha=SurfaceAlpha::automatic;
    std::array<Texture,unsigned(SurfaceSlot::count)> textures;
    std::array<float,4> base_color{1,1,1,1};
    std::array<float,3> emissive{0,0,0};
    std::array<std::uint8_t,4> legacy_specular_color{255,255,255,255};
    float metallic=1,roughness=1,alpha_cutoff=.5f,normal_scale=1,occlusion_strength=1,emissive_strength=1;
    float legacy_exponent=0,legacy_environment=0,glow=0;
    bool fullbright=false,double_sided=false,planar=false,unsupported_texgen=false,pbr_unresolved=false;
};

enum class SamplingClass { color, data };
inline constexpr std::uint64_t unbound_texture=std::numeric_limits<std::uint64_t>::max();
// Two float4 rows map SL UVs to top-down image coordinates. Padding matches
// constant-buffer packing and leaves the source UV available for planar mapping.
struct UvTransform {
    std::array<float,4> u{1,0,0,0},v{0,-1,1,0};
    bool operator==(const UvTransform&) const = default;
};
static_assert(sizeof(UvTransform)==32);
struct BoundTexture {
    std::uint64_t handle=unbound_texture;
    UvTransform uv;
    SamplingClass sampling=SamplingClass::data;
    bool present=false;
    bool operator==(const BoundTexture&) const = default;
};
// Renderer-facing state contains generation-checked handles, never asset IDs.
struct BoundSurface {
    SurfaceModel model=SurfaceModel::legacy;
    SurfaceAlpha alpha=SurfaceAlpha::automatic;
    std::array<BoundTexture,unsigned(SurfaceSlot::count)> textures;
    std::array<float,4> base_color{1,1,1,1};
    // Rotation and scale signs for the PBR normal-map tangent frame. Repeat
    // magnitudes affect sampling, but must not distort the tangent directions.
    std::array<float,4> normal_frame{1,0,1,1};
    std::array<float,3> emissive{0,0,0};
    std::array<std::uint8_t,4> legacy_specular_color{255,255,255,255};
    float metallic=1,roughness=1,alpha_cutoff=.5f,normal_scale=1,occlusion_strength=1,emissive_strength=1;
    float legacy_exponent=0,legacy_environment=0,glow=0;
    bool fullbright=false,double_sided=false,planar=false,unsupported_texgen=false,pbr_unresolved=false;
    // An avatar's skin: its base colour is one of the bakes painted on the body (avatar::skin_bake).
    // Light scatters inside it (shaders/scene.hlsl, SkinSurface).
    bool skin=false;
    // Skin because it lies over the head's skin (avatar::OutfitDepth::layers), or because another
    // face of its mesh shows a bake painted on the body, and not by its own bake.
    bool skin_layer=false,skin_mesh=false;
    // Hair: strands that reflect and pass light along their length (shaders/scene.hlsl, hair_*), and whose
    // strands run across the base map (along u) rather than down it (texture::strands_across).
    bool hair=false,hair_across=false;
    // A reflection probe's volume: never seen but under Build > Show Transparent, in its own colour (show_transparent).
    bool probe_volume=false;
    bool operator==(const BoundSurface&) const = default;
};

using BoundTerrain=std::array<BoundSurface,4>;

// The PBR material's own factor and map transforms replace the TE tint and
// transform. A missing requested asset remains explicitly pending.
Surface resolve_surface(const world::TextureFace& face,bool pbr_requested,const Pbr* pbr,
                        const Override* changes,const legacy::Material* legacy_value);
UvTransform uv_transform(SurfaceModel model,const Transform& transform);
BoundSurface bind_surface(const Surface& surface,const std::array<std::uint64_t,unsigned(SurfaceSlot::count)>& handles);
// Settles a legacy surface's alpha mode once its base-color image is known. `texture_alpha`:
// the image has alpha below 255; `cutout`: that alpha is near on/off (texture::alpha_is_mask).
// - Blend (the default mode of every legacy material) with no alpha in the image or the
//   face color has nothing to blend and becomes opaque.
// - No authored mode with cutout alpha becomes a mask at 0.5: no sorting, and it casts shadows.
// Face-color alpha, glow, authored modes other than these, and PBR surfaces are left alone.
void apply_texture_alpha(BoundSurface& surface,bool texture_alpha,bool cutout);
}
