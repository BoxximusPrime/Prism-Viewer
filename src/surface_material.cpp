#include "surface_material.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace prism::material {
Surface resolve_surface(const world::TextureFace& face,bool pbr_requested,const Pbr* pbr,
                        const Override* changes,const legacy::Material* legacy_value) {
    Surface result;
    const auto texgen=face.media&6u;
    result.planar=texgen==2u; result.unsupported_texgen=texgen==4u || texgen==6u;
    result.fullbright=(face.bump&0x20u)!=0; result.glow=float(face.glow)/255.f;
    result.pbr_unresolved=pbr_requested && !pbr;
    if (pbr_requested && pbr) {
        const auto resolved=changes ? apply(*pbr,*changes) : *pbr;
        result.model=SurfaceModel::pbr;
        result.fullbright=false;
        for (std::size_t i=0;i<slot_count;++i) result.textures[i]=resolved.textures[i];
        result.base_color=resolved.base_color; result.emissive=resolved.emissive;
        result.metallic=resolved.metallic; result.roughness=resolved.roughness; result.alpha_cutoff=resolved.alpha_cutoff;
        result.normal_scale=resolved.normal_scale; result.occlusion_strength=resolved.occlusion_strength;
        result.emissive_strength=resolved.emissive_strength; result.double_sided=resolved.double_sided;
        result.alpha=resolved.alpha==Alpha::opaque ? SurfaceAlpha::opaque :
                     resolved.alpha==Alpha::mask ? SurfaceAlpha::mask : SurfaceAlpha::blend;
        return result;
    }
    auto& base=result.textures[unsigned(SurfaceSlot::base_color)];
    if (std::any_of(face.texture.begin(),face.texture.end(),[](auto x){return x!=0;})) base.image=face.texture;
    base.transform.scale={face.scale_s,face.scale_t};
    base.transform.offset={float(face.offset_s)/32767.f,float(face.offset_t)/32767.f};
    base.transform.rotation=float(face.rotation)*(2.f*std::numbers::pi_v<float>/32768.f);
    for (unsigned i=0;i<4;++i) result.base_color[i]=float(face.color[i])/255.f;
    const float shiny=.25f*((face.bump>>6)&3u);
    const auto shiny_color=std::uint8_t(std::lround(255*shiny));
    result.legacy_specular_color={shiny_color,shiny_color,shiny_color,255};
    result.legacy_exponent=result.legacy_environment=shiny;
    if (legacy_value) {
        result.textures[unsigned(SurfaceSlot::normal)]=legacy_value->normal;
        result.textures[unsigned(SurfaceSlot::legacy_specular)]=legacy_value->specular;
        // SL only enables the material's specular controls when a specular map is authored.
        if (legacy_value->specular.image) {
            result.legacy_specular_color=legacy_value->specular_color;
            result.legacy_exponent=float(legacy_value->exponent)/255.f;
            result.legacy_environment=float(legacy_value->environment)/255.f;
        }
        result.alpha_cutoff=float(legacy_value->alpha_cutoff)/255.f;
        result.alpha=legacy_value->alpha_mode==0 ? SurfaceAlpha::opaque :
                     legacy_value->alpha_mode==1 ? SurfaceAlpha::blend :
                     legacy_value->alpha_mode==2 ? SurfaceAlpha::mask : SurfaceAlpha::emissive;
        if (face.color[3]!=255) result.alpha=SurfaceAlpha::blend;
    }
    return result;
}
UvTransform uv_transform(SurfaceModel model,const Transform& transform) {
    const auto c=std::cos(transform.rotation),s=std::sin(transform.rotation);
    const auto sx=transform.scale[0],sy=transform.scale[1];
    const auto ox=transform.offset[0],oy=transform.offset[1];
    if (model==SurfaceModel::pbr) {
        // PBR transforms operate on a V-flipped input and scale before rotation.
        return {{c*sx,-s*sy,ox+s*sy,0}, {-s*sx,-c*sy,oy+c*sy,0}};
    }
    // Legacy transforms rotate about the face center before scaling. Images
    // are decoded top-down, so fold the final image V conversion into the rows.
    return {{sx*c,sx*s,.5f+ox-.5f*sx*(c+s),0}, {sy*s,-sy*c,.5f-oy+.5f*sy*(c-s),0}};
}
BoundSurface bind_surface(const Surface& surface,const std::array<std::uint64_t,unsigned(SurfaceSlot::count)>& handles) {
    BoundSurface result; result.model=surface.model; result.alpha=surface.alpha;
    for (std::size_t i=0;i<result.textures.size();++i) {
        auto& bound=result.textures[i]; const auto& source=surface.textures[i];
        bound.present=source.image.has_value(); bound.handle=bound.present ? handles[i] : unbound_texture;
        bound.uv=uv_transform(surface.model,source.transform);
        bound.sampling=i==unsigned(SurfaceSlot::base_color) || i==unsigned(SurfaceSlot::emissive) ||
                       i==unsigned(SurfaceSlot::legacy_specular) ? SamplingClass::color : SamplingClass::data;
    }
    if (surface.model==SurfaceModel::pbr) {
        const auto& transform=surface.textures[unsigned(SurfaceSlot::normal)].transform;
        const auto direction=[](float value) { return value>0 ? 1.f : value<0 ? -1.f : 0.f; };
        result.normal_frame={std::cos(transform.rotation),std::sin(transform.rotation),
                             direction(transform.scale[0]),direction(transform.scale[1])};
    }
    result.base_color=surface.base_color; result.emissive=surface.emissive; result.legacy_specular_color=surface.legacy_specular_color;
    result.metallic=surface.metallic; result.roughness=surface.roughness; result.alpha_cutoff=surface.alpha_cutoff;
    result.normal_scale=surface.normal_scale; result.occlusion_strength=surface.occlusion_strength; result.emissive_strength=surface.emissive_strength;
    result.legacy_exponent=surface.legacy_exponent; result.legacy_environment=surface.legacy_environment; result.glow=surface.glow;
    result.fullbright=surface.fullbright; result.double_sided=surface.double_sided; result.planar=surface.planar;
    result.unsupported_texgen=surface.unsupported_texgen; result.pbr_unresolved=surface.pbr_unresolved; return result;
}
void apply_texture_alpha(BoundSurface& surface,bool texture_alpha,bool cutout) {
    if (surface.model!=SurfaceModel::legacy || surface.base_color[3]<.999f) return;
    if (surface.alpha==SurfaceAlpha::blend && !texture_alpha) surface.alpha=SurfaceAlpha::opaque;
    else if (surface.alpha==SurfaceAlpha::automatic && texture_alpha && cutout && surface.glow==0) {
        surface.alpha=SurfaceAlpha::mask; surface.alpha_cutoff=.5f;
    }
}
}
