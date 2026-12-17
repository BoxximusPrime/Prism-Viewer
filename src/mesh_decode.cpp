#include "mesh_decode.h"
#include <zlib.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <string_view>
#include <variant>

namespace prism::mesh {
namespace {
constexpr std::size_t max_inflated = 16*1024*1024, max_compressed = 8*1024*1024;
struct Node {
    using Array = std::vector<Node>;
    using Map = std::map<std::string,Node,std::less<>>;
    using Blob = std::span<const std::uint8_t>;
    std::variant<std::monostate,bool,std::int32_t,double,std::string,Blob,Array,Map> value;
};
class Binary {
public:
    explicit Binary(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    std::optional<Node> parse() {
        constexpr std::string_view prefix = "<? LLSD/Binary ?>";
        if (bytes_.size() >= prefix.size() && std::equal(prefix.begin(),prefix.end(),bytes_.begin())) {
            at_ = prefix.size();
            if (at_ < bytes_.size() && bytes_[at_] == '\r') ++at_;
            if (at_ < bytes_.size() && bytes_[at_] == '\n') ++at_;
        }
        auto result = node(0); if (!valid_) return std::nullopt; return result;
    }
    std::size_t consumed() const { return at_; }
private:
    std::span<const std::uint8_t> take(std::size_t count) {
        if (!valid_ || count > bytes_.size()-at_) { valid_=false; return {}; }
        const auto result=bytes_.subspan(at_,count); at_+=count; return result;
    }
    std::uint8_t byte() { const auto b=take(1); return b.empty()?0:b[0]; }
    std::uint32_t u32() {
        const auto b=take(4); if (b.empty()) return 0;
        return (std::uint32_t(b[0])<<24)|(std::uint32_t(b[1])<<16)|(std::uint32_t(b[2])<<8)|b[3];
    }
    std::string string(std::size_t max) {
        const auto n=u32(); if (n>max) { valid_=false; return {}; }
        const auto data=take(n); if (data.empty()) return {};
        return {reinterpret_cast<const char*>(data.data()),data.size()};
    }
    Node node(unsigned depth) {
        Node result;
        if (depth>32 || ++nodes_>65536) { valid_=false; return result; }
        switch (byte()) {
            case '!': break;
            case '0': result.value=false; break;
            case '1': result.value=true; break;
            case 'i': result.value=std::bit_cast<std::int32_t>(u32()); break;
            // Dates are opaque metadata, not geometry numbers. Historic assets
            // contain undefined dates; still consume exactly their eight bytes.
            case 'd': take(8); break;
            case 'r': {
                const auto high=u32(), low=u32();
                const auto number=std::bit_cast<double>((std::uint64_t(high)<<32)|low);
                // LLSD can carry nonfinite reals. Validate them in the typed
                // field reader so a broken UV domain does not discard geometry.
                result.value=number;
                break;
            }
            case 's': case 'l': result.value=string(4096); break;
            case 'u': result.value=take(16); break;
            case 'b': { const auto size=u32(); if (size>max_inflated) valid_=false; else result.value=take(size); break; }
            case '[': {
                const auto count=u32(); if (count>65536 || count>bytes_.size()-at_) { valid_=false; break; }
                Node::Array values; values.reserve(count);
                for (std::uint32_t i=0;i<count && valid_;++i) values.push_back(node(depth+1));
                if (byte()!=']') valid_=false; result.value=std::move(values); break;
            }
            case '{': {
                const auto count=u32(); if (count>65536 || count>(bytes_.size()-at_)/6) { valid_=false; break; }
                Node::Map values;
                for (std::uint32_t i=0;i<count && valid_;++i) {
                    if (byte()!='k') { valid_=false; break; }
                    auto key=string(4096); auto item=node(depth+1);
                    if (!values.emplace(std::move(key),std::move(item)).second) valid_=false;
                }
                if (byte()!='}') valid_=false; result.value=std::move(values); break;
            }
            default: valid_=false;
        }
        return result;
    }
    std::span<const std::uint8_t> bytes_; std::size_t at_=0, nodes_=0; bool valid_=true;
};
const Node* get(const Node::Map& map, std::string_view key) {
    const auto it=map.find(key); return it==map.end()?nullptr:&it->second;
}
const Node::Map* map(const Node* node) { return node?std::get_if<Node::Map>(&node->value):nullptr; }
const Node::Array* array(const Node* node) { return node?std::get_if<Node::Array>(&node->value):nullptr; }
const Node::Blob* blob(const Node* node) { return node?std::get_if<Node::Blob>(&node->value):nullptr; }
std::optional<std::int32_t> integer(const Node* node) {
    if (node) if (auto v=std::get_if<std::int32_t>(&node->value)) return *v;
    return std::nullopt;
}
std::optional<double> number(const Node& node) {
    if (auto v=std::get_if<double>(&node.value)) return *v;
    if (auto v=std::get_if<std::int32_t>(&node.value)) return double(*v);
    return std::nullopt;
}
bool domain(const Node* node, std::array<float,3>& out) {
    const auto a=array(node); if (!a || a->size()!=3) return false;
    for (unsigned i=0;i<3;++i) { auto v=number((*a)[i]); if (!v || !std::isfinite(*v) || *v < -.501 || *v > .501) return false; out[i]=float(*v); }
    return true;
}
bool uv_domain(const Node* node, std::array<double,2>& out) {
    const auto a=array(node); if (!a || a->size()!=2) return false;
    for (unsigned i=0;i<2;++i) { auto v=number((*a)[i]); if (!v) return false; out[i]=*v; }
    return true;
}
std::uint16_t little(std::span<const std::uint8_t> b,std::size_t at) { return std::uint16_t(b[at] | (std::uint16_t(b[at+1])<<8)); }
DecodeError inflate_block(std::span<const std::uint8_t> compressed,std::size_t limit,std::stop_token stop,std::vector<std::uint8_t>& decoded) {
    z_stream z{}; z.next_in=const_cast<Bytef*>(compressed.data()); z.avail_in=static_cast<uInt>(compressed.size());
    if (inflateInit(&z)!=Z_OK) return DecodeError::invalid;
    int status=Z_OK;
    while (status==Z_OK && decoded.size()<limit && !stop.stop_requested()) {
        const auto before=decoded.size(); decoded.resize(std::min(limit,before+16384));
        z.next_out=decoded.data()+before; z.avail_out=static_cast<uInt>(decoded.size()-before);
        status=inflate(&z,Z_NO_FLUSH); decoded.resize(before+(decoded.size()-before-z.avail_out));
    }
    const bool complete=status==Z_STREAM_END && z.avail_in==0;
    inflateEnd(&z);
    if (stop.stop_requested()) return DecodeError::cancelled;
    if (!complete) return decoded.size()==limit?DecodeError::too_large:DecodeError::invalid;
    return DecodeError::none;
}

}

HeaderResult decode_header(std::span<const std::uint8_t> bytes,unsigned max_lod,bool allow_skin) {
    HeaderResult result; if (bytes.empty() || bytes.size()>65536) return result;
    Binary parser(bytes); const auto root=parser.parse(); const auto header=root?map(&*root):nullptr;
    if (!header) return result;
    if (const auto value=get(*header,"version")) {
        const auto version=integer(value); if (!version) return result;
        if (*version<0 || *version>999) { result.error=DecodeError::unsupported_version; return result; }
    }
    std::optional<BlockRange> skin_range;
    if (const auto value=get(*header,"skin")) {
        const auto skin=map(value); if (!skin) return result;
        const auto size=integer(get(*skin,"size"));
        if (!size || *size<0) return result;
        if (*size>0) {
            if (!allow_skin) { result.error=DecodeError::rigged; return result; }
            const auto offset=integer(get(*skin,"offset"));
            if (!offset || *offset<0) return result;
            if (*size>1024*1024 || *offset>64*1024*1024-*size) { result.error=DecodeError::too_large; return result; }
            skin_range=BlockRange{std::size_t(*offset),std::size_t(*size)};
        }
    }
    constexpr std::array<std::string_view,4> names{"lowest_lod","low_lod","medium_lod","high_lod"};
    max_lod=std::min(max_lod,3u);
    std::array<unsigned,4> order{}; unsigned next=0;
    for(int lod=int(max_lod);lod>=0;--lod) order[next++]=unsigned(lod);
    for(unsigned lod=max_lod+1;lod<4;++lod) order[next++]=lod;
    for (const auto lod:order) {
        const auto value=get(*header,names[lod]); if (!value) continue;
        const auto item=map(value); if (!item) return result;
        const auto off=integer(get(*item,"offset")), size=integer(get(*item,"size"));
        if (!off || !size || *off<0 || *size<0) return result;
        if (!*size) continue;
        if (std::size_t(*size)>max_compressed || std::size_t(*off)>64*1024*1024 ||
            std::size_t(*size)>64*1024*1024-std::size_t(*off)) { result.error=DecodeError::too_large; return result; }
        if (skin_range && std::size_t(*off)<skin_range->offset+skin_range->size && skin_range->offset<std::size_t(*off)+std::size_t(*size)) return result;
        result.header={parser.consumed(),std::size_t(*off),std::size_t(*size),unsigned(lod),skin_range};
        result.error=DecodeError::none; return result;
    }
    return result;
}

static bool valid_skin_matrix(const SkinMatrix& m) {
    if (!std::all_of(m.begin(),m.end(),[](float v){return std::isfinite(v) && std::abs(v)<=65536;}) ||
        std::abs(m[3])>1e-6f || std::abs(m[7])>1e-6f || std::abs(m[11])>1e-6f || std::abs(m[15]-1)>1e-6f) return false;
    const double determinant=relative_skin_determinant(m);
    return std::isfinite(determinant) && std::abs(determinant)>1e-12;
}
bool valid_skin(const Skin& skin) {
    if (skin.joints.empty() || skin.joints.size()>max_skin_joints || skin.inverse_bind.size()!=skin.joints.size() ||
        (!skin.alternate_bind.empty() && skin.alternate_bind.size()!=skin.joints.size()) ||
        !std::isfinite(skin.pelvis_offset) || std::abs(skin.pelvis_offset)>65536) return false;
    for (const auto& name:skin.joints) if (name.empty() || name.size()>64 ||
        !std::all_of(name.begin(),name.end(),[](unsigned char c){return c>=32 && c<127;})) return false;
    return valid_skin_matrix(skin.bind_shape) && std::all_of(skin.inverse_bind.begin(),skin.inverse_bind.end(),valid_skin_matrix) &&
        std::all_of(skin.alternate_bind.begin(),skin.alternate_bind.end(),valid_skin_matrix);
}
bool valid_influences(std::span<const Influence> influences,unsigned joints) {
    if (!joints || joints>max_skin_joints) return false;
    for (const auto& v:influences) {
        float sum=0;
        for (unsigned i=0;i<4;++i) {
            const auto w=v.weights[i]; if (!std::isfinite(w) || w<0 || w>1 || (w>0 && v.joints[i]>=joints)) return false;
            if (w>0) for (unsigned j=0;j<i;++j) if (v.weights[j]>0 && v.joints[j]==v.joints[i]) return false;
            sum+=w;
        }
        if (std::abs(sum-1)>1e-4f) return false;
    }
    return true;
}
SkinResult decode_skin(std::span<const std::uint8_t> compressed,std::stop_token stop) {
    SkinResult result;
    if (compressed.empty() || compressed.size()>1024*1024) return result;
    std::vector<std::uint8_t> decoded;
    result.error=inflate_block(compressed,1024*1024,stop,decoded);
    if (result.error!=DecodeError::none) return result;
    result.error=DecodeError::invalid;
    Binary parser(decoded); const auto root=parser.parse(); const auto fields=root?map(&*root):nullptr;
    if (!fields || parser.consumed()!=decoded.size()) return result;
    Skin skin;
    const auto names=array(get(*fields,"joint_names"));
    if (!names || names->empty() || names->size()>max_skin_joints) return result;
    // Weights address palette slots, not unique names. Two slots may resolve
    // to the same bone with distinct bind matrices; preserve their order.
    for (const auto& node:*names) {
        const auto name=std::get_if<std::string>(&node.value);
        if (!name || name->empty() || name->size()>64 ||
            !std::all_of(name->begin(),name->end(),[](unsigned char c){return c>=32 && c<127;})) return result;
        skin.joints.push_back(*name);
    }
    // A value that is not a number is malformed. A non-finite or huge one is stored as zero and marked in `bad`
    // (a bit per element), and the caller decides what the slot is still good for.
    const auto matrix=[](const Node& node,SkinMatrix& out,std::uint16_t& bad) {
        const auto values=array(&node); if (!values || values->size()!=16) return false;
        bad=0;
        for (unsigned i=0;i<16;++i) {
            const auto x=number((*values)[i]); if (!x) return false;
            if (!std::isfinite(*x) || std::abs(*x)>65536) {out[i]=0;bad|=std::uint16_t(1u<<i);} else out[i]=float(*x);
        }
        return true;
    };
    const auto matrices=[&](const Node* node,std::vector<SkinMatrix>& out,std::vector<std::uint16_t>& bad) {
        const auto values=array(node); if (!values || values->size()!=names->size()) return false;
        out.resize(values->size());bad.resize(values->size());
        for (std::size_t i=0;i<values->size();++i) if (!matrix((*values)[i],out[i],bad[i])) return false;
        return true;
    };
    std::vector<std::uint16_t> bad;
    if (!matrices(get(*fields,"inverse_bind_matrix"),skin.inverse_bind,bad)) return result;
    {
        // Slots no vertex uses may hold garbage (Skin::repaired); at least one must be usable to stand in for them.
        std::size_t usable=bad.size();
        for (std::size_t i=0;i<bad.size();++i) if (bad[i] || !valid_skin_matrix(skin.inverse_bind[i])) bad[i]=1; else if (usable==bad.size()) usable=i;
        if (usable==bad.size()) return result;
        if (std::find(bad.begin(),bad.end(),std::uint16_t(1))!=bad.end()) {
            skin.repaired.assign(bad.size(),0);
            for (std::size_t i=0;i<bad.size();++i) if (bad[i]) {skin.inverse_bind[i]=skin.inverse_bind[usable];skin.repaired[i]=1;}
        }
    }
    if (const auto value=get(*fields,"bind_shape_matrix")) {std::uint16_t wrong=0; if (!matrix(*value,skin.bind_shape,wrong) || wrong) return result;}
    if (const auto value=get(*fields,"alt_inverse_bind_matrix")) {
        const auto values=array(value); if (!values) return result;
        if (!values->empty()) {
            if (!matrices(value,skin.alternate_bind,bad)) return result;
            // A joint position override takes the translation alone, as the reference viewer's does; keep a slot
            // whose position reads, with the rest of its matrix made plain.
            for (std::size_t i=0;i<bad.size();++i) if (bad[i] || !valid_skin_matrix(skin.alternate_bind[i])) {
                if (bad[i]&0x7000) return result;
                auto& m=skin.alternate_bind[i];m={1,0,0,0,0,1,0,0,0,0,1,0,m[12],m[13],m[14],1};
            }
        }
    }
    if (const auto value=get(*fields,"pelvis_offset")) {
        const auto x=number(*value); if (!x || !std::isfinite(*x) || std::abs(*x)>65536) return result;
        skin.pelvis_offset=float(*x);
    }
    if (const auto value=get(*fields,"lock_scale_if_joint_position")) {
        const auto flag=std::get_if<bool>(&value->value); if (!flag) return result; skin.lock_scale=*flag;
    }
    if (stop.stop_requested()) { result.error=DecodeError::cancelled; return result; }
    if (!valid_skin(skin)) return result;
    result.skin=std::move(skin); result.error=DecodeError::none; return result;
}

MeshResult decode_lod(std::span<const std::uint8_t> compressed, std::stop_token stop,unsigned skin_joints) {
    MeshResult result; if (compressed.empty() || compressed.size()>max_compressed || skin_joints>max_skin_joints) return result;
    if (stop.stop_requested()) { result.error=DecodeError::cancelled; return result; }
    std::vector<std::uint8_t> decoded;
    result.error=inflate_block(compressed,max_inflated,stop,decoded);
    if (result.error!=DecodeError::none) return result;
    result.error=DecodeError::invalid;
    Binary parser(decoded); const auto root=parser.parse(); const auto faces=root?array(&*root):nullptr;
    if (!faces || faces->empty() || faces->size()>8 || parser.consumed()!=decoded.size()) return result;
    MeshData mesh{"mesh asset"}; mesh.sections.reserve(faces->size());
    std::vector<Influence> influences;
    for (const auto& node:*faces) {
        if (stop.stop_requested()) { result.error=DecodeError::cancelled; return result; }
        const auto face=map(&node); if (!face) return result;
        if (get(*face,"Weights") && !skin_joints) { result.error=DecodeError::rigged; return result; }
        if (const auto empty=get(*face,"NoGeometry")) {
            const auto flag=std::get_if<bool>(&empty->value); if (!flag || !*flag) return result;
            mesh.sections.push_back({std::uint32_t(mesh.vertices.size()),0,std::uint32_t(mesh.indices.size()),0});
            continue;
        }
        const auto positions=blob(get(*face,"Position")), indices=blob(get(*face,"TriangleList"));
        const auto normals=blob(get(*face,"Normal"));
        const auto texcoords=blob(get(*face,"TexCoord0"));
        if (!positions || positions->empty() || positions->size()%6 || !indices || indices->size()<6 || indices->size()%6 ||
            (get(*face,"Normal") && (!normals || normals->size()!=positions->size())) ||
            (get(*face,"TexCoord0") && (!texcoords || texcoords->size()!=positions->size()/6*4))) return result;
        const auto count=positions->size()/6; if (count>65535) return result;
        if ((mesh.vertices.size()+count)*(sizeof(Vertex)+(skin_joints?sizeof(Influence):0))+(mesh.indices.size()+indices->size()/2)*sizeof(std::uint32_t)>max_mesh_geometry_bytes) {
            result.error=DecodeError::too_large; return result;
        }
        if (skin_joints) {
            const auto weights=blob(get(*face,"Weights")); if (!weights) return result;
            std::size_t at=0;
            for (std::size_t v=0;v<count;++v) {
                Influence influence; float total=0;
                for (unsigned j=0;j<4;++j) {
                    if (at==weights->size()) return result;
                    const auto joint=(*weights)[at++]; if (joint==255) break;
                    if (joint>=skin_joints || weights->size()-at<2) return result;
                    for (unsigned k=0;k<j;++k) if (influence.joints[k]==joint) return result;
                    influence.joints[j]=joint;
                    // Match the source format's decoded influence floor/ceiling,
                    // then normalize once; the renderer never decodes packed floats.
                    influence.weights[j]=std::clamp(float(little(*weights,at))/65535.f,.001f,.999f);
                    total+=influence.weights[j]; at+=2;
                }
                // An explicit empty influence list is used by existing rigged
                // LODs. Bind that vertex to palette slot zero; absent/truncated
                // streams and out-of-range joint indices are still invalid.
                if (!(total>0)) {influence.weights[0]=1;total=1;}
                for (auto& weight:influence.weights) weight/=total;
                influences.push_back(influence);
            }
            if (at!=weights->size()) return result;
        }
        std::array<float,3> lo{-.5f,-.5f,-.5f}, hi{.5f,.5f,.5f};
        if (const auto item=get(*face,"PositionDomain")) {
            const auto d=map(item); if (!d || !domain(get(*d,"Min"),lo) || !domain(get(*d,"Max"),hi)) return result;
        }
        for (unsigned i=0;i<3;++i) if (lo[i]>hi[i]) return result;
        std::array<double,2> uv_lo{}, uv_hi{}; bool uv_fallback=false;
        if (texcoords) {
            const auto d=map(get(*face,"TexCoord0Domain"));
            if (!d || !uv_domain(get(*d,"Min"),uv_lo) || !uv_domain(get(*d,"Max"),uv_hi)) return result;
            for(unsigned i=0;i<2;++i)
                if(std::isfinite(uv_lo[i]) && std::isfinite(uv_hi[i]) && uv_lo[i]>uv_hi[i]) return result;
            uv_fallback=std::any_of(uv_lo.begin(),uv_lo.end(),[](double v){return !std::isfinite(v) || std::abs(v)>65536.;}) ||
                        std::any_of(uv_hi.begin(),uv_hi.end(),[](double v){return !std::isfinite(v) || std::abs(v)>65536.;});
            if (uv_fallback) mesh.uv_fallback_mask|=std::uint32_t(1)<<mesh.sections.size();
        }
        const auto base=std::uint32_t(mesh.vertices.size());
        const auto first_index=std::uint32_t(mesh.indices.size());
        for (std::size_t i=0;i<count;++i) {
            float p[3], n[3]{};
            for (unsigned k=0;k<3;++k) {
                p[k]=lo[k]+(hi[k]-lo[k])*(float(little(*positions,i*6+k*2))/65535.f);
                if (normals) n[k]=float(little(*normals,i*6+k*2))*(2.f/65535.f)-1.f;
            }
            DirectX::XMFLOAT2 uv{};
            if (texcoords && !uv_fallback) {
                uv.x=float(uv_lo[0]+(uv_hi[0]-uv_lo[0])*(double(little(*texcoords,i*4))/65535.));
                uv.y=float(uv_lo[1]+(uv_hi[1]-uv_lo[1])*(double(little(*texcoords,i*4+2))/65535.));
            }
            mesh.vertices.push_back({{p[0],p[2],-p[1]},{n[0],n[2],-n[1]},uv});
        }
        const auto index_begin=mesh.indices.size();
        for (std::size_t i=0;i<indices->size();i+=6) {
            const auto a=little(*indices,i), b=little(*indices,i+2), c=little(*indices,i+4);
            if (a>=count || b>=count || c>=count) return result;
            if (a==b || b==c || a==c) continue;
            mesh.indices.insert(mesh.indices.end(),{base+a,base+b,base+c});
        }
        if (!normals) {
            for (std::size_t i=index_begin;i<mesh.indices.size();i+=3) {
                auto& a=mesh.vertices[mesh.indices[i]]; auto& b=mesh.vertices[mesh.indices[i+1]]; auto& c=mesh.vertices[mesh.indices[i+2]];
                const auto u=DirectX::XMFLOAT3{b.position.x-a.position.x,b.position.y-a.position.y,b.position.z-a.position.z};
                const auto v=DirectX::XMFLOAT3{c.position.x-a.position.x,c.position.y-a.position.y,c.position.z-a.position.z};
                const DirectX::XMFLOAT3 n{u.y*v.z-u.z*v.y,u.z*v.x-u.x*v.z,u.x*v.y-u.y*v.x};
                for (auto* vertex:{&a,&b,&c}) { vertex->normal.x+=n.x; vertex->normal.y+=n.y; vertex->normal.z+=n.z; }
            }
        }
        for (std::size_t i=base;i<mesh.vertices.size();++i) {
            auto& n=mesh.vertices[i].normal; const float length=std::sqrt(n.x*n.x+n.y*n.y+n.z*n.z);
            if (!(length>1e-9f)) n={0,1,0};
            else { n.x/=length; n.y/=length; n.z/=length; }
        }
        mesh.sections.push_back({base,std::uint32_t(count),first_index,std::uint32_t(mesh.indices.size()-first_index)});
    }
    if (mesh.indices.empty()) return result;
    result.error=DecodeError::none; result.mesh=std::move(mesh); result.influences=std::move(influences); return result;
}
}
