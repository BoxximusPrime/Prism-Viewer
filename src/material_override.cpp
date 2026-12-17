#include "material.h"
#include "llsd_binary.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace prism::material {
namespace {
using V=llsd::Value;
const V* field(const V::Map& map,const char* key) {
    const auto found=map.find(key); return found==map.end() ? nullptr : &found->second;
}
bool number(const V& value,float& out,double lo,double hi) {
    double v;
    if (const auto x=std::get_if<double>(&value.data)) v=*x;
    else if (const auto x=std::get_if<std::int32_t>(&value.data)) v=*x;
    else return false;
    if (!std::isfinite(v) || v<lo || v>hi) return false; out=float(v); return std::isfinite(out);
}
template<std::size_t N> bool vector(const V& value,std::array<float,N>& out,double lo,double hi) {
    const auto array=std::get_if<V::Array>(&value.data); if (!array || array->size()!=N) return false;
    for (std::size_t i=0;i<N;++i) if (!number((*array)[i],out[i],lo,hi)) return false;
    return true;
}
template<class T,class F> bool optional_field(const V::Map& map,const char* key,std::optional<T>& out,F parse) {
    const auto value=field(map,key); if (!value) return true;
    T parsed{}; if (!parse(*value,parsed)) return false; out=parsed; return true;
}
bool decode(const V& input,Override& out) {
    const auto map=std::get_if<V::Map>(&input.data); if (!map) return false;
    const auto unit=[](const V& v,float& x){return number(v,x,0,1);};
    if (!optional_field(*map,"bc",out.base_color,[](const V& v,auto& x){return vector(v,x,0,1);}) ||
        !optional_field(*map,"ec",out.emissive,[](const V& v,auto& x){return vector(v,x,0,1);}) ||
        !optional_field(*map,"mf",out.metallic,unit) || !optional_field(*map,"rf",out.roughness,unit) ||
        !optional_field(*map,"ac",out.alpha_cutoff,unit)) return false;
    if (const auto item=field(*map,"am")) {
        const auto mode=std::get_if<std::int32_t>(&item->data); if (!mode || *mode<0 || *mode>2) return false;
        out.alpha=*mode==0 ? Alpha::opaque : *mode==1 ? Alpha::blend : Alpha::mask;
    }
    if (const auto item=field(*map,"ds")) {
        const auto value=std::get_if<bool>(&item->data); if (!value) return false; out.double_sided=*value;
    }
    if (const auto item=field(*map,"tex")) {
        const auto textures=std::get_if<V::Array>(&item->data); if (!textures || textures->size()>4) return false;
        for (std::size_t i=0;i<textures->size();++i) {
            if (std::holds_alternative<std::monostate>((*textures)[i].data)) continue;
            const auto id=std::get_if<session::Uuid>(&(*textures)[i].data); if (!id) return false;
            if (std::none_of(id->begin(),id->end(),[](auto b){return b!=0;})) continue;
            if (std::all_of(id->begin(),id->end(),[](auto b){return b==255;})) out.textures[i].emplace(std::nullopt);
            else out.textures[i].emplace(*id);
        }
    }
    if (const auto item=field(*map,"ti")) {
        const auto transforms=std::get_if<V::Array>(&item->data); if (!transforms || transforms->size()>4) return false;
        for (std::size_t i=0;i<transforms->size();++i) {
            if (std::holds_alternative<std::monostate>((*transforms)[i].data)) continue;
            const auto t=std::get_if<V::Map>(&(*transforms)[i].data); if (!t) return false;
            auto& result=out.transforms[i];
            if (!optional_field(*t,"o",result.offset,[](const V& v,auto& x){return vector(v,x,-1.e6,1.e6);}) ||
                !optional_field(*t,"s",result.scale,[](const V& v,auto& x){return vector(v,x,-1.e6,1.e6);}) ||
                !optional_field(*t,"r",result.rotation,[](const V& v,float& x){return number(v,x,-1.e6,1.e6);})) return false;
        }
    }
    // Second Life's streaming slot 2 is the combined occlusion/roughness/
    // metallic map. Keep glTF's separate slots in the base material, but
    // apply this wire override to both interpretations.
    out.textures[unsigned(Slot::occlusion)]=out.textures[unsigned(Slot::metallic_roughness)];
    out.transforms[unsigned(Slot::occlusion)]=out.transforms[unsigned(Slot::metallic_roughness)];
    return true;
}
}
std::optional<Override> decode_override(const llsd::Value& value) {
    Override result; if (!decode(value,result)) return {}; return result;
}
bool valid_terrain_overrides(const TerrainOverrides& value) {
    OverrideUpdate update; update.local_id=1;
    for (unsigned i=0;i<4;++i) update.faces.push_back({std::uint8_t(i),value.layers[i]});
    return valid_override(update);
}
std::optional<OverrideUpdate> parse_override(std::string_view notation) {
    if (notation.size()>65535) return std::nullopt;
    // GenericStreamingMessage uses addString, which includes one wire terminator.
    if (!notation.empty() && notation.back()=='\0') notation.remove_suffix(1);
    const auto root=llsd::parse_notation(notation); if (!root) return std::nullopt;
    const auto map=std::get_if<V::Map>(&root->data); if (!map) return std::nullopt;
    const auto id_value=field(*map,"id"), faces_value=field(*map,"te"), values_value=field(*map,"od");
    const auto id=id_value ? std::get_if<std::int32_t>(&id_value->data) : nullptr;
    const auto faces=faces_value ? std::get_if<V::Array>(&faces_value->data) : nullptr;
    const auto values=values_value ? std::get_if<V::Array>(&values_value->data) : nullptr;
    if (!id || !*id || !faces || !values || faces->size()!=values->size() || faces->size()>45) return std::nullopt;
    OverrideUpdate result; result.local_id=std::bit_cast<std::uint32_t>(*id);
    std::array<bool,45> seen{};
    for (std::size_t i=0;i<faces->size();++i) {
        const auto face=std::get_if<std::int32_t>(&(*faces)[i].data);
        if (!face || *face<0 || *face>=45 || seen[*face]) return std::nullopt;
        seen[*face]=true; FaceOverride item; item.face=std::uint8_t(*face);
        if (!decode((*values)[i],item.value)) return std::nullopt;
        result.faces.push_back(std::move(item));
    }
    std::sort(result.faces.begin(),result.faces.end(),[](const auto& a,const auto& b){return a.face<b.face;});
    return result;
}
bool valid_override(const OverrideUpdate& update) {
    if (!update.local_id || update.faces.size()>45) return false;
    const auto scalar=[](const std::optional<float>& value,float lo,float hi) {
        return !value || (std::isfinite(*value) && *value>=lo && *value<=hi);
    };
    for (std::size_t i=0;i<update.faces.size();++i) {
        const auto& face=update.faces[i]; const auto& value=face.value;
        if (face.face>=45 || (i && update.faces[i-1].face>=face.face) ||
            !scalar(value.metallic,0,1) || !scalar(value.roughness,0,1) || !scalar(value.alpha_cutoff,0,1) ||
            !scalar(value.normal_scale,-1.e6f,1.e6f) || !scalar(value.occlusion_strength,0,1) ||
            !scalar(value.emissive_strength,0,1.e6f) || (value.alpha && unsigned(*value.alpha)>unsigned(Alpha::blend))) return false;
        if (value.base_color && !std::all_of(value.base_color->begin(),value.base_color->end(),[](float x){return std::isfinite(x) && x>=0 && x<=1;})) return false;
        if (value.emissive && !std::all_of(value.emissive->begin(),value.emissive->end(),[](float x){return std::isfinite(x) && x>=0 && x<=1;})) return false;
        for (const auto& texture:value.textures) if (texture && *texture &&
            std::none_of((**texture).begin(),(**texture).end(),[](auto byte){return byte!=0;})) return false;
        for (const auto& transform:value.transforms) {
            const auto finite=[](const auto& values) { return !values || std::all_of(values->begin(),values->end(),[](float x){return std::isfinite(x) && std::abs(x)<=1.e6f;}); };
            if (!finite(transform.offset) || !finite(transform.scale) || !scalar(transform.rotation,-1.e6f,1.e6f)) return false;
        }
    }
    return true;
}
}
