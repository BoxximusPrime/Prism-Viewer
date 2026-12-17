#include "legacy_material.h"
#include "session_xml.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <zlib.h>

namespace prism::legacy {
namespace {
constexpr std::size_t request_limit=64, compressed_limit=1024*1024, expanded_limit=4*1024*1024;
using V=llsd::Value;
const V* field(const V::Map& map,std::string_view key) {
    const auto found=map.find(key); return found==map.end() ? nullptr : &found->second;
}
const std::int32_t* integer(const V::Map& map,std::string_view key) {
    const auto value=field(map,key); return value ? std::get_if<std::int32_t>(&value->data) : nullptr;
}
bool map_texture(const V::Map& map,const char* key,material::Texture& texture) {
    const auto value=field(map,key); const auto id=value ? std::get_if<session::Uuid>(&value->data) : nullptr;
    if (!id) return false;
    if (std::any_of(id->begin(),id->end(),[](auto b){return b!=0;})) texture.image=*id;
    return true;
}
bool transform(const V::Map& map,const char* ox,const char* oy,const char* sx,const char* sy,const char* rotation,material::Texture& texture) {
    const auto a=integer(map,ox), b=integer(map,oy), c=integer(map,sx), d=integer(map,sy), r=integer(map,rotation);
    if (!a || !b || !c || !d || !r) return false;
    texture.transform.offset={float(*a)/10000.f,float(*b)/10000.f};
    texture.transform.scale={float(*c)/10000.f,float(*d)/10000.f}; texture.transform.rotation=float(*r)/10000.f; return true;
}
std::string base64(std::span<const std::uint8_t> input) {
    constexpr char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out; out.reserve((input.size()+2)/3*4);
    for (std::size_t i=0;i<input.size();i+=3) {
        const auto value=(std::uint32_t(input[i])<<16) | (i+1<input.size() ? std::uint32_t(input[i+1])<<8 : 0) |
                         (i+2<input.size() ? input[i+2] : 0);
        out.push_back(digits[(value>>18)&63]); out.push_back(digits[(value>>12)&63]);
        out.push_back(i+1<input.size() ? digits[(value>>6)&63] : '='); out.push_back(i+2<input.size() ? digits[value&63] : '=');
    }
    return out;
}
std::optional<std::vector<std::uint8_t>> inflate_bounded(std::span<const std::uint8_t> bytes) {
    if (bytes.empty() || bytes.size()>compressed_limit) return std::nullopt;
    z_stream stream{}; stream.next_in=const_cast<Bytef*>(bytes.data()); stream.avail_in=uInt(bytes.size());
    if (inflateInit(&stream)!=Z_OK) return std::nullopt;
    std::vector<std::uint8_t> out; std::array<std::uint8_t,16384> chunk{}; int status=Z_OK;
    do {
        stream.next_out=chunk.data(); stream.avail_out=uInt(chunk.size()); status=inflate(&stream,Z_NO_FLUSH);
        const auto written=chunk.size()-stream.avail_out;
        if (written>expanded_limit-out.size()) { inflateEnd(&stream); return std::nullopt; }
        out.insert(out.end(),chunk.begin(),chunk.begin()+written);
    } while (status==Z_OK && (stream.avail_in || !stream.avail_out));
    const bool valid=status==Z_STREAM_END && stream.avail_in==0; inflateEnd(&stream);
    return valid ? std::optional(std::move(out)) : std::nullopt;
}
}
bool valid_material(const Material& value) {
    const auto good=[](const material::Texture& texture) {
        if (texture.image && std::none_of(texture.image->begin(),texture.image->end(),[](auto x){return x!=0;})) return false;
        const auto finite=[](float x){return std::isfinite(x) && std::abs(x)<=214749.f;};
        return std::all_of(texture.transform.offset.begin(),texture.transform.offset.end(),finite) &&
               std::all_of(texture.transform.scale.begin(),texture.transform.scale.end(),finite) && finite(texture.transform.rotation);
    };
    return good(value.normal) && good(value.specular) && value.alpha_mode<=3;
}
std::optional<Material> parse_material(const llsd::Value& value) {
    const auto map=std::get_if<V::Map>(&value.data); if (!map) return std::nullopt;
    Material result;
    if (!map_texture(*map,"NormMap",result.normal) || !map_texture(*map,"SpecMap",result.specular) ||
        !transform(*map,"NormOffsetX","NormOffsetY","NormRepeatX","NormRepeatY","NormRotation",result.normal) ||
        !transform(*map,"SpecOffsetX","SpecOffsetY","SpecRepeatX","SpecRepeatY","SpecRotation",result.specular)) return std::nullopt;
    const auto color_value=field(*map,"SpecColor"); const auto color=color_value ? std::get_if<V::Array>(&color_value->data) : nullptr;
    if (!color || color->size()!=4) return std::nullopt;
    for (std::size_t i=0;i<4;++i) {
        const auto component=std::get_if<std::int32_t>(&(*color)[i].data);
        if (!component || *component<0 || *component>255) return std::nullopt;
        result.specular_color[i]=std::uint8_t(*component);
    }
    const auto exponent=integer(*map,"SpecExp"), environment=integer(*map,"EnvIntensity"), alpha=integer(*map,"DiffuseAlphaMode"), cutoff=integer(*map,"AlphaMaskCutoff");
    if (!exponent || !environment || !alpha || !cutoff || *exponent<0 || *exponent>255 || *environment<0 || *environment>255 ||
        *alpha<0 || *alpha>3 || *cutoff<0 || *cutoff>255) return std::nullopt;
    result.exponent=std::uint8_t(*exponent); result.environment=std::uint8_t(*environment);
    result.alpha_mode=std::uint8_t(*alpha); result.alpha_cutoff=std::uint8_t(*cutoff);
    return valid_material(result) ? std::optional(result) : std::nullopt;
}
std::optional<std::string> make_request(std::span<const session::Uuid> ids) {
    if (ids.empty() || ids.size()>request_limit) return std::nullopt;
    std::set<session::Uuid> unique; std::vector<std::uint8_t> input{'[',0,0,0,std::uint8_t(ids.size())};
    for (const auto& id:ids) {
        if (std::none_of(id.begin(),id.end(),[](auto b){return b!=0;}) || !unique.insert(id).second) return std::nullopt;
        input.insert(input.end(),{'b',0,0,0,16}); input.insert(input.end(),id.begin(),id.end());
    }
    input.push_back(']'); uLongf size=compressBound(uLong(input.size())); std::vector<std::uint8_t> compressed(size);
    if (compress2(compressed.data(),&size,input.data(),uLong(input.size()),Z_DEFAULT_COMPRESSION)!=Z_OK) return std::nullopt;
    compressed.resize(size);
    return "<llsd><map><key>Zipped</key><binary encoding=\"base64\">"+base64(compressed)+"</binary></map></llsd>";
}
namespace {
// Binary LLSD, written as the reference viewer's toBinary writes it (no header).
struct Writer {
    std::vector<std::uint8_t> out;
    void u32(std::uint32_t v) {for (int shift=24;shift>=0;shift-=8) out.push_back(std::uint8_t(v>>shift));}
    void key(std::string_view k) {out.push_back('k'); u32(std::uint32_t(k.size())); out.insert(out.end(),k.begin(),k.end());}
    void integer(std::int32_t v) {out.push_back('i'); u32(std::uint32_t(v));}
    void uuid(const session::Uuid& id) {out.push_back('u'); out.insert(out.end(),id.begin(),id.end());}
    void open_map(std::uint32_t count) {out.push_back('{'); u32(count);}
    void close_map() {out.push_back('}');}
};
std::int32_t scaled(float v) {return std::int32_t(std::lround(std::clamp(v,-214748.f,214748.f)*10000.f));}
void write_material(Writer& w,const Material& m) {
    const auto map=[&](const char* name,const material::Texture& t,const char* ox,const char* oy,const char* rx,const char* ry,const char* rotation) {
        w.key(name); w.uuid(t.image.value_or(session::Uuid{}));
        w.key(ox); w.integer(scaled(t.transform.offset[0])); w.key(oy); w.integer(scaled(t.transform.offset[1]));
        w.key(rx); w.integer(scaled(t.transform.scale[0])); w.key(ry); w.integer(scaled(t.transform.scale[1]));
        w.key(rotation); w.integer(scaled(t.transform.rotation));
    };
    w.open_map(17);
    map("NormMap",m.normal,"NormOffsetX","NormOffsetY","NormRepeatX","NormRepeatY","NormRotation");
    map("SpecMap",m.specular,"SpecOffsetX","SpecOffsetY","SpecRepeatX","SpecRepeatY","SpecRotation");
    w.key("SpecColor"); w.out.push_back('['); w.u32(4); for (const auto c:m.specular_color) w.integer(c); w.out.push_back(']');
    w.key("SpecExp"); w.integer(m.exponent); w.key("EnvIntensity"); w.integer(m.environment);
    w.key("DiffuseAlphaMode"); w.integer(m.alpha_mode); w.key("AlphaMaskCutoff"); w.integer(m.alpha_cutoff);
    w.close_map();
}
}
std::optional<std::string> make_put(std::span<const FaceMaterial> faces) {
    if (faces.empty() || faces.size()>put_limit) return std::nullopt;
    // As the reference viewer's LLMaterialMgr::processPutQueue: the prim's local id as "ID", and no "Material" to remove it.
    Writer w; w.open_map(1); w.key("FullMaterialsPerFace"); w.out.push_back('['); w.u32(std::uint32_t(faces.size()));
    for (const auto& face:faces) {
        if (!face.local || (face.material && !valid_material(*face.material))) return std::nullopt;
        w.open_map(face.material ? 3 : 2);
        w.key("ID"); w.integer(std::int32_t(face.local)); w.key("Face"); w.integer(face.face);
        if (face.material) {w.key("Material"); write_material(w,*face.material);}
        w.close_map();
    }
    w.out.push_back(']'); w.close_map();
    uLongf size=compressBound(uLong(w.out.size())); std::vector<std::uint8_t> compressed(size);
    if (compress2(compressed.data(),&size,w.out.data(),uLong(w.out.size()),Z_BEST_COMPRESSION)!=Z_OK) return std::nullopt;
    compressed.resize(size);
    return "<llsd><map><key>Zipped</key><binary encoding=\"base64\">"+base64(compressed)+"</binary></map></llsd>";
}
std::optional<std::map<session::Uuid,Material>> parse_response(std::string_view xml,std::span<const session::Uuid> requested) {
    if (requested.empty() || requested.size()>request_limit) return std::nullopt;
    const std::set<session::Uuid> allowed(requested.begin(),requested.end()); if (allowed.size()!=requested.size()) return std::nullopt;
    const auto parsed=session::parse_llsd(xml); const auto map=parsed ? std::get_if<session::Value::Object>(&parsed->data) : nullptr;
    if (!map || map->size()!=1) return std::nullopt;
    const auto item=map->find("Zipped"); const auto data=item==map->end() ? nullptr : std::get_if<std::string>(&item->second.data);
    if (!data) return std::nullopt;
    const auto compressed=session::decode_base64(*data,compressed_limit); if (!compressed) return std::nullopt;
    const auto expanded=inflate_bounded(*compressed); if (!expanded) return std::nullopt;
    const auto root=llsd::parse_binary(*expanded); const auto array=root ? std::get_if<V::Array>(&root->data) : nullptr;
    if (!array || array->size()>requested.size()) return std::nullopt;
    std::map<session::Uuid,Material> result;
    for (const auto& entry:*array) {
        const auto object=std::get_if<V::Map>(&entry.data); if (!object) return std::nullopt;
        const auto raw=field(*object,"ID"), material_value=field(*object,"Material");
        const auto binary=raw ? std::get_if<V::Binary>(&raw->data) : nullptr;
        if (!binary || binary->size()!=16 || !material_value) return std::nullopt;
        session::Uuid id{}; std::copy(binary->begin(),binary->end(),id.begin());
        auto material=parse_material(*material_value);
        if (!material || !allowed.contains(id) || !result.emplace(id,std::move(*material)).second) return std::nullopt;
    }
    return result;
}
}
