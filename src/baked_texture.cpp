#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "session_http.h"
#include <windows.h>
#include <bcrypt.h>

namespace prism::session {
namespace {
std::optional<Uuid> hash(std::span<const std::uint8_t> bytes) {
    std::array<std::uint8_t,32> digest{};
    if(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,const_cast<PUCHAR>(bytes.data()),ULONG(bytes.size()),digest.data(),ULONG(digest.size()))<0) return {};
    Uuid id{}; std::copy_n(digest.begin(),id.size(),id.begin()); return id;
}
}
std::optional<Uuid> baked_context(const MeshEndpoint& endpoint) {
    // Hash the complete validated endpoint; never persist its capability path.
    std::vector<std::uint8_t> bytes{std::uint8_t(endpoint.secure()),std::uint8_t(endpoint.port()),std::uint8_t(endpoint.port()>>8)};
    for(const auto* text:{&endpoint.host(),&endpoint.path()}) {
        for(auto c:*text) {bytes.push_back(std::uint8_t(c)); bytes.push_back(std::uint8_t(c>>8));}
        bytes.push_back(0);bytes.push_back(0);
    }
    const auto result=hash(bytes); SecureZeroMemory(bytes.data(),bytes.size()); return result;
}
std::optional<Uuid> baked_cache_key(const BakedTextureSource& source) {
    if(!source.valid()) return {};
    std::array<std::uint8_t,49> bytes{}; auto out=bytes.begin();
    for(const auto* id:{&source.context,&source.avatar,&source.image}) out=std::copy(id->begin(),id->end(),out);
    *out=std::uint8_t(source.slot); return hash(bytes);
}
std::optional<MeshEndpoint> baked_texture_url(const MeshEndpoint& base,const BakedTextureSource& source) {
    if(!source.valid() || base.host_.empty() || base.path_.empty()) return {};
    constexpr std::wstring_view slots[]{L"head",L"upper",L"lower",L"eyes",L"skirt",L"hair",L"leftarm",L"leftleg",L"aux1",L"aux2",L"aux3"};
    MeshEndpoint result; result.host_=base.host_;result.port_=base.port_;result.secure_=base.secure_;
    const auto query=base.path_.find(L'?'); result.path_=base.path_.substr(0,query);
    if(result.path_.empty() || result.path_.back()!=L'/') result.path_+=L'/';
    result.path_+=L"texture/";
    const auto append=[&](const Uuid& id) {
        constexpr wchar_t digits[]=L"0123456789abcdef";
        for(std::size_t i=0;i<id.size();++i) {
            if(i==4 || i==6 || i==8 || i==10) result.path_+=L'-';
            result.path_+=digits[id[i]>>4];result.path_+=digits[id[i]&15];
        }
    };
    append(source.avatar);result.path_+=L'/';result.path_+=slots[unsigned(source.slot)];result.path_+=L'/';append(source.image);
    if(query!=std::wstring::npos) result.path_+=base.path_.substr(query);
    if(result.path_.size()>8192) return {};
    return result;
}
}
