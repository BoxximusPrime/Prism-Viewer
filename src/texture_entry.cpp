#include "texture_entry.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace prism::world {
namespace {
constexpr std::size_t max_faces=45;
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    std::span<const std::uint8_t> take(std::size_t size) {
        if (size>bytes_.size()-at_) { valid_=false; return {}; }
        auto result=bytes_.subspan(at_,size); at_+=size; return result;
    }
    bool done() const { return valid_ && at_==bytes_.size(); }
    bool mask(std::uint64_t& value) {
        value=0;
        for (unsigned i=0;i<7;++i) {
            auto byte=take(1); if (byte.empty()) return false;
            value=(value<<7)|(byte[0]&0x7f);
            if (!(byte[0]&0x80)) return value < (std::uint64_t(1)<<max_faces);
        }
        return false;
    }
private:
    std::span<const std::uint8_t> bytes_; std::size_t at_=0; bool valid_=true;
};
std::uint16_t u16(std::span<const std::uint8_t> data) { return std::uint16_t(data[0] | (std::uint16_t(data[1])<<8)); }
std::uint32_t u32(std::span<const std::uint8_t> data) {
    return std::uint32_t(data[0]) | (std::uint32_t(data[1])<<8) | (std::uint32_t(data[2])<<16) | (std::uint32_t(data[3])<<24);
}
template<class F> bool field(Reader& input,std::array<TextureFace,max_faces+1>& faces,std::size_t width,F apply,bool final=false) {
    const auto initial=input.take(width); if (initial.size()!=width) return false;
    for (auto& face:faces) if (!apply(face,initial)) return false;
    while (!input.done()) {
        std::uint64_t bits=0; if (!input.mask(bits)) return false;
        if (!bits) return true;
        const auto value=input.take(width); if (value.size()!=width) return false;
        for (std::size_t i=0;i<max_faces;++i) if ((bits>>i)&1u) if (!apply(faces[i],value)) return false;
    }
    return final;
}
}

std::optional<TextureEntry> decode_texture_entry(std::span<const std::uint8_t> bytes) {
    if (bytes.empty() || bytes.size()>4096) return std::nullopt;
    Reader input(bytes); std::array<TextureFace,max_faces+1> faces{};
    auto texture=[](TextureFace& f,auto b) { std::copy(b.begin(),b.end(),f.texture.begin()); return true; };
    auto color=[](TextureFace& f,auto b) { for (unsigned i=0;i<4;++i) f.color[i]=std::uint8_t(255-b[i]); return true; };
    auto scale_s=[](TextureFace& f,auto b) { f.scale_s=std::bit_cast<float>(u32(b)); return std::isfinite(f.scale_s) && std::abs(f.scale_s)<=65536.f; };
    auto scale_t=[](TextureFace& f,auto b) { f.scale_t=std::bit_cast<float>(u32(b)); return std::isfinite(f.scale_t) && std::abs(f.scale_t)<=65536.f; };
    auto offset_s=[](TextureFace& f,auto b) { f.offset_s=std::bit_cast<std::int16_t>(u16(b)); return true; };
    auto offset_t=[](TextureFace& f,auto b) { f.offset_t=std::bit_cast<std::int16_t>(u16(b)); return true; };
    auto rotation=[](TextureFace& f,auto b) { f.rotation=std::bit_cast<std::int16_t>(u16(b)); return true; };
    auto bump=[](TextureFace& f,auto b) { f.bump=b[0]; return true; };
    auto media=[](TextureFace& f,auto b) { f.media=b[0]; return true; };
    auto glow=[](TextureFace& f,auto b) { f.glow=b[0]; return true; };
    auto material=[](TextureFace& f,auto b) { std::copy(b.begin(),b.end(),f.material.begin()); return true; };
    if (!field(input,faces,16,texture) || !field(input,faces,4,color) || !field(input,faces,4,scale_s) ||
        !field(input,faces,4,scale_t) || !field(input,faces,2,offset_s) || !field(input,faces,2,offset_t) ||
        !field(input,faces,2,rotation) || !field(input,faces,1,bump) || !field(input,faces,1,media) ||
        !field(input,faces,1,glow,true)) return std::nullopt;
    if (!input.done() && !field(input,faces,16,material,true)) return std::nullopt;
    if (!input.done()) return std::nullopt;
    TextureEntry result; result.base=faces.back();
    std::size_t count=max_faces; while (count && faces[count-1]==result.base) --count;
    result.faces.assign(faces.begin(),faces.begin()+count); return result;
}

namespace {
// A face mask in 7-bit groups, most significant first, every group but the last flagged as continued.
void put_mask(std::vector<std::uint8_t>& out,std::uint64_t bits) {
    std::uint8_t groups[10]; unsigned count=0;
    do { groups[count++]=std::uint8_t(bits&0x7f); bits>>=7; } while (bits);
    while (count--) out.push_back(std::uint8_t(groups[count] | (count ? 0x80 : 0)));
}
template<class Get> void put_field(std::vector<std::uint8_t>& out,const TextureEntry& entry,Get get,bool last=false) {
    const auto base=get(entry.base); out.insert(out.end(),base.begin(),base.end());
    // Faces sharing a value that differs from the base go out together under one mask.
    std::array<bool,max_faces> done{};
    for (std::size_t i=0;i<max_faces;++i) {
        if (done[i]) continue;
        const auto value=get(entry.face(i)); if (value==base) continue;
        std::uint64_t bits=0;
        for (std::size_t j=i;j<max_faces;++j) if (!done[j] && get(entry.face(j))==value) { bits|=std::uint64_t(1)<<j; done[j]=true; }
        put_mask(out,bits); out.insert(out.end(),value.begin(),value.end());
    }
    if (!last) out.push_back(0);
}
template<std::size_t N> std::array<std::uint8_t,N> bytes_of(const void* data) { std::array<std::uint8_t,N> out; std::memcpy(out.data(),data,N); return out; }
}

std::vector<std::uint8_t> encode_texture_entry(const TextureEntry& entry) {
    std::vector<std::uint8_t> out;
    put_field(out,entry,[](const TextureFace& f){ return f.texture; });
    put_field(out,entry,[](const TextureFace& f){ std::array<std::uint8_t,4> c; for (unsigned i=0;i<4;++i) c[i]=std::uint8_t(255-f.color[i]); return c; });
    put_field(out,entry,[](const TextureFace& f){ return bytes_of<4>(&f.scale_s); });
    put_field(out,entry,[](const TextureFace& f){ return bytes_of<4>(&f.scale_t); });
    put_field(out,entry,[](const TextureFace& f){ return bytes_of<2>(&f.offset_s); });
    put_field(out,entry,[](const TextureFace& f){ return bytes_of<2>(&f.offset_t); });
    put_field(out,entry,[](const TextureFace& f){ return bytes_of<2>(&f.rotation); });
    put_field(out,entry,[](const TextureFace& f){ return std::array<std::uint8_t,1>{f.bump}; });
    put_field(out,entry,[](const TextureFace& f){ return std::array<std::uint8_t,1>{f.media}; });
    put_field(out,entry,[](const TextureFace& f){ return std::array<std::uint8_t,1>{f.glow}; });
    put_field(out,entry,[](const TextureFace& f){ return f.material; },true);
    return out;
}

TextureEntry with_texture(TextureEntry entry,const session::Uuid& texture,std::span<const std::uint32_t> only) {
    if (!only.empty()) {
        for (const auto index:only) own_face(entry,index).texture=texture;
        return entry;
    }
    entry.base.texture=texture;
    for (auto& face:entry.faces) face.texture=texture;
    return entry;
}

TextureFace& own_face(TextureEntry& entry,std::uint32_t index) {
    // A texture entry holds at most 45 faces.
    index=std::min<std::uint32_t>(index,44);
    if (entry.faces.size()<=index) entry.faces.resize(index+1,entry.base);
    return entry.faces[index];
}

bool has_media(const TextureEntry& entry) {
    if (entry.base.media&1u) return true;
    return std::any_of(entry.faces.begin(),entry.faces.end(),[](const TextureFace& f){ return (f.media&1u)!=0; });
}
}
