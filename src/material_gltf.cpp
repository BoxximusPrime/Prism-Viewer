#include "material.h"
#include "llsd_binary.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <string>
#include <vector>

namespace prism::material {
namespace {
using Json=nlohmann::json;

// Validate resource limits and duplicate keys before constructing the DOM.
struct Limits : nlohmann::json_sax<Json> {
    std::size_t nodes=0;
    std::vector<std::optional<std::set<std::string>>> stack;
    bool value() { return ++nodes<=32768; }
    bool null() override { return value(); }
    bool boolean(bool) override { return value(); }
    bool number_integer(number_integer_t) override { return value(); }
    bool number_unsigned(number_unsigned_t) override { return value(); }
    bool number_float(number_float_t v,const string_t&) override { return std::isfinite(v) && value(); }
    bool string(string_t& v) override { return v.size()<=4096 && value(); }
    bool binary(binary_t&) override { return false; }
    bool start_object(std::size_t) override { if (!value() || stack.size()>=32) return false; stack.emplace_back(std::in_place); return true; }
    bool key(string_t& v) override { return !stack.empty() && stack.back() && v.size()<=256 && stack.back()->insert(v).second; }
    bool end_object() override { if (stack.empty() || !stack.back()) return false; stack.pop_back(); return true; }
    bool start_array(std::size_t) override { if (!value() || stack.size()>=32) return false; stack.emplace_back(std::nullopt); return true; }
    bool end_array() override { if (stack.empty() || stack.back()) return false; stack.pop_back(); return true; }
    bool parse_error(std::size_t,const std::string&,const nlohmann::detail::exception&) override { return false; }
};
const Json* field(const Json& object,const char* name) {
    if (!object.is_object()) return nullptr;
    const auto found=object.find(name); return found==object.end() ? nullptr : &*found;
}
bool scalar(const Json& value,float& result,double lo,double hi) {
    if (!value.is_number()) return false;
    const auto v=value.get<double>(); if (!std::isfinite(v) || v<lo || v>hi) return false;
    result=float(v); return std::isfinite(result);
}
bool number(const Json& object,const char* key,float& result,double lo,double hi) {
    const auto item=field(object,key); return !item || scalar(*item,result,lo,hi);
}
template<std::size_t N> bool vector(const Json& value,std::array<float,N>& result,double lo,double hi) {
    if (!value.is_array() || value.size()!=N) return false;
    for (std::size_t i=0;i<N;++i) if (!scalar(value[i],result[i],lo,hi)) return false;
    return true;
}
template<std::size_t N> bool vector_field(const Json& object,const char* key,std::array<float,N>& result,double lo,double hi) {
    const auto item=field(object,key); return !item || vector(*item,result,lo,hi);
}
std::optional<std::size_t> index(const Json* item,std::size_t count) {
    if (!item || !item->is_number_integer()) return std::nullopt;
    const auto value=item->get<std::int64_t>();
    if (value<0 || std::uint64_t(value)>=count) return std::nullopt;
    return std::size_t(value);
}
std::optional<session::Uuid> uuid(const Json& item) {
    if (!item.is_string()) return std::nullopt;
    const auto& text=item.get_ref<const std::string&>(); if (text.size()!=36) return std::nullopt;
    const auto hex=[](char c) -> int {
        if (c>='0' && c<='9') return c-'0'; if (c>='a' && c<='f') return c-'a'+10;
        if (c>='A' && c<='F') return c-'A'+10; return -1;
    };
    session::Uuid id{}; std::size_t at=0;
    for (std::size_t i=0;i<text.size();) {
        if (i==8 || i==13 || i==18 || i==23) { if (text[i++]!='-') return std::nullopt; continue; }
        if (i+1>=text.size() || at>=id.size()) return std::nullopt;
        const int a=hex(text[i]), b=hex(text[i+1]); if (a<0 || b<0) return std::nullopt;
        id[at++]=std::uint8_t((a<<4)|b); i+=2;
    }
    return at==id.size() ? std::optional(id) : std::nullopt;
}
bool texture(const Json& root,const Json& material,const char* key,Texture& out,ParseDiagnostics* diagnostics) {
    const auto fail=[&](TextureFailure reason) { if (diagnostics) diagnostics->texture=reason; return false; };
    const auto info=field(material,key); if (!info) return true;
    if (!info->is_object()) return fail(TextureFailure::info);
    std::int64_t coordinates=0;
    const auto read_coordinates=[&](const Json& source) {
        const auto item=field(source,"texCoord"); if (!item) return true;
        if (!item->is_number_integer()) return false;
        coordinates=item->get<std::int64_t>(); return coordinates>=0;
    };
    if (!read_coordinates(*info)) return fail(TextureFailure::coordinates);
    const auto textures=field(root,"textures"), images=field(root,"images");
    if (!textures || !textures->is_array() || textures->size()>64 || !images || !images->is_array() || images->size()>64) return fail(TextureFailure::arrays);
    const auto ti=index(field(*info,"index"),textures->size()); if (!ti || !(*textures)[*ti].is_object()) return fail(TextureFailure::texture_index);
    const auto ii=index(field((*textures)[*ti],"source"),images->size()); if (!ii || !(*images)[*ii].is_object()) return fail(TextureFailure::image_index);
    const auto uri=field((*images)[*ii],"uri"); if (!uri) return fail(TextureFailure::uri_missing);
    const auto id=uuid(*uri);
    if (!id) {
        if (diagnostics) {
            if (!uri->is_string()) diagnostics->uri=UriShape::non_string;
            else {
                const auto& value=uri->get_ref<const std::string&>();
                diagnostics->uri=value.empty() ? UriShape::empty : value.size()==36 ? UriShape::uuid_shape :
                    value.starts_with("http://") || value.starts_with("https://") ? UriShape::http :
                    value.starts_with("data:") ? UriShape::data : value.find(':')==std::string::npos ? UriShape::relative : UriShape::other;
            }
        }
        return fail(TextureFailure::uri_invalid);
    }
    if (std::any_of(id->begin(),id->end(),[](auto b) { return b!=0; })) out.image=*id;
    if (const auto extensions=field(*info,"extensions")) {
        if (!extensions->is_object()) return fail(TextureFailure::transform);
        if (const auto transform=field(*extensions,"KHR_texture_transform")) {
            if (!transform->is_object() || !vector_field(*transform,"offset",out.transform.offset,-1.e6,1.e6) ||
                !vector_field(*transform,"scale",out.transform.scale,-1.e6,1.e6) ||
                !number(*transform,"rotation",out.transform.rotation,-1.e6,1.e6)) return fail(TextureFailure::transform);
            if (!read_coordinates(*transform)) return fail(TextureFailure::coordinates);
        }
    }
    return coordinates==0 ? true : fail(TextureFailure::unsupported_coordinates);
}
}

std::optional<Pbr> parse_gltf(std::string_view document,ParseDiagnostics* diagnostics) {
    const auto fail=[&](GltfFailure reason) -> std::optional<Pbr> { if (diagnostics) diagnostics->gltf=reason; return std::nullopt; };
    if (diagnostics) { diagnostics->gltf=GltfFailure::none; diagnostics->texture=TextureFailure::none; diagnostics->uri=UriShape::none;
                       diagnostics->json_bytes=std::uint32_t(std::min<std::size_t>(document.size(),UINT32_MAX)); }
    if (document.empty() || document.size()>1024*1024) return fail(GltfFailure::size);
    try {
        Limits limits;
        if (!Json::sax_parse(document.begin(),document.end(),&limits)) return fail(GltfFailure::json);
        const auto root=Json::parse(document.begin(),document.end());
        const auto asset=field(root,"asset"), materials=field(root,"materials");
        if (!asset || !asset->is_object() || !field(*asset,"version") || *field(*asset,"version")!="2.0" ||
            !materials || !materials->is_array() || materials->empty() || materials->size()>64 || !(*materials)[0].is_object()) return fail(GltfFailure::root);
        if (const auto required=field(root,"extensionsRequired")) {
            if (!required->is_array() || required->size()>32) return fail(GltfFailure::required_extension);
            for (const auto& item:*required) if (!item.is_string() ||
                (item!="KHR_texture_transform" && item!="KHR_materials_emissive_strength")) return fail(GltfFailure::required_extension);
        }
        const auto& value=(*materials)[0]; Pbr out;
        if (!vector_field(value,"emissiveFactor",out.emissive,0,1) || !number(value,"alphaCutoff",out.alpha_cutoff,0,1)) return fail(GltfFailure::material_fields);
        if (const auto mode=field(value,"alphaMode")) {
            if (*mode=="OPAQUE") out.alpha=Alpha::opaque; else if (*mode=="MASK") out.alpha=Alpha::mask;
            else if (*mode=="BLEND") out.alpha=Alpha::blend; else return fail(GltfFailure::material_fields);
        }
        if (const auto sided=field(value,"doubleSided")) { if (!sided->is_boolean()) return fail(GltfFailure::material_fields); out.double_sided=sided->get<bool>(); }
        if (const auto pbr=field(value,"pbrMetallicRoughness")) {
            if (!pbr->is_object() || !vector_field(*pbr,"baseColorFactor",out.base_color,0,1) ||
                !number(*pbr,"metallicFactor",out.metallic,0,1) || !number(*pbr,"roughnessFactor",out.roughness,0,1)) return fail(GltfFailure::pbr_fields);
            if (!texture(root,*pbr,"baseColorTexture",out.textures[unsigned(Slot::base_color)],diagnostics)) return fail(GltfFailure::base_texture);
            if (!texture(root,*pbr,"metallicRoughnessTexture",out.textures[unsigned(Slot::metallic_roughness)],diagnostics)) return fail(GltfFailure::orm_texture);
        }
        if (!texture(root,value,"normalTexture",out.textures[unsigned(Slot::normal)],diagnostics)) return fail(GltfFailure::normal_texture);
        if (!texture(root,value,"occlusionTexture",out.textures[unsigned(Slot::occlusion)],diagnostics)) return fail(GltfFailure::occlusion_texture);
        if (!texture(root,value,"emissiveTexture",out.textures[unsigned(Slot::emissive)],diagnostics)) return fail(GltfFailure::emissive_texture);
        if (const auto normal=field(value,"normalTexture"); normal && !number(*normal,"scale",out.normal_scale,-1.e6,1.e6)) return fail(GltfFailure::texture_factors);
        if (const auto occlusion=field(value,"occlusionTexture"); occlusion && !number(*occlusion,"strength",out.occlusion_strength,0,1)) return fail(GltfFailure::texture_factors);
        if (const auto extensions=field(value,"extensions")) {
            if (!extensions->is_object()) return fail(GltfFailure::material_extensions);
            if (const auto emissive=field(*extensions,"KHR_materials_emissive_strength")) {
                if (!emissive->is_object() || !number(*emissive,"emissiveStrength",out.emissive_strength,0,1.e6)) return fail(GltfFailure::material_extensions);
            }
        }
        return out;
    } catch (const std::exception&) { return fail(GltfFailure::exception); }
}

std::optional<Pbr> parse_asset(std::span<const std::uint8_t> bytes,ParseDiagnostics* diagnostics) {
    ParseDiagnostics local; auto& info=diagnostics ? *diagnostics : local; info={};
    info.body_bytes=std::uint32_t(std::min<std::size_t>(bytes.size(),UINT32_MAX));
    const auto fail=[&](AssetFailure reason) -> std::optional<Pbr> { info.asset=reason; return std::nullopt; };
    if (bytes.empty() || bytes.size()>2*1024*1024) return fail(AssetFailure::size);
    const std::string_view body(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    if (body.starts_with("<? LLSD/Binary ?>")) info.encoding=AssetEncoding::binary_header;
    else if (bytes.size()>=5 && bytes[0]=='{' && bytes[1]==0) info.encoding=AssetEncoding::binary;
    else if (bytes.size()>=2 && bytes[0]==0x1f && bytes[1]==0x8b) info.encoding=AssetEncoding::gzip;
    else if (bytes.size()>=2 && (bytes[0]&15u)==8 && ((unsigned(bytes[0])<<8)|bytes[1])%31u==0) info.encoding=AssetEncoding::zlib;
    else if (body.starts_with("<?llsd/notation?>") || body.starts_with("<? LLSD/Notation ?>") || bytes[0]=='{') info.encoding=AssetEncoding::notation;
    else if (bytes[0]=='<') info.encoding=AssetEncoding::xml;
    if (info.encoding!=AssetEncoding::binary && info.encoding!=AssetEncoding::binary_header) return fail(AssetFailure::unsupported_encoding);
    // Material assets observed from the simulator may carry one terminating
    // NUL after the complete binary LLSD value. Keep the shared LLSD reader
    // strict and normalize only this asset boundary.
    const auto encoded=bytes.back()==0 ? bytes.first(bytes.size()-1) : bytes;
    const auto parsed=llsd::parse_binary(encoded); if (!parsed) return fail(AssetFailure::binary_decode);
    const auto map=std::get_if<llsd::Value::Map>(&parsed->data); if (!map) return fail(AssetFailure::root_type);
    const auto text=[&](std::string_view key) -> const std::string* {
        const auto found=map->find(key); return found==map->end() ? nullptr : std::get_if<std::string>(&found->second.data);
    };
    const auto type=text("type"), version=text("version"), data=text("data");
    if (!map->contains("type")) return fail(AssetFailure::type_missing);
    if (!type || *type!="GLTF 2.0") return fail(AssetFailure::type_invalid);
    if (!map->contains("version")) return fail(AssetFailure::version_missing);
    if (!version || (*version!="1.0" && *version!="1.1")) return fail(AssetFailure::version_invalid);
    if (!map->contains("data")) return fail(AssetFailure::data_missing);
    if (!data) return fail(AssetFailure::data_invalid);
    auto value=parse_gltf(*data,&info); if (!value) return fail(AssetFailure::gltf); return value;
}
}
