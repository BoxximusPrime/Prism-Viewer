#pragma once

#include "texture_entry.h"
#include <array>
#include <optional>
#include <string_view>

namespace prism::avatar {
// Public protocol selectors, not image assets or account identities.
enum class BakeSlot : unsigned { head, upper, lower, eyes, skirt, hair, left_arm, left_leg, aux1, aux2, aux3 };
inline constexpr std::array<unsigned,11> baked_texture_faces{8,9,10,11,19,20,40,41,42,43,44};
namespace detail {
consteval session::Uuid texture_uuid(std::string_view text) {
    session::Uuid id{}; unsigned digit=0;
    for (char c:text) {
        if (c=='-') continue;
        const auto value=unsigned(c>='a'?c-'a'+10:c-'0');
        id[digit/2]|=std::uint8_t(value<<((digit%2)?0:4)); ++digit;
    }
    return id;
}
}
inline constexpr std::array<session::Uuid,13> special_textures{
    detail::texture_uuid("5a9f4a74-30f2-821c-b88d-70499d3e7183"),
    detail::texture_uuid("ae2de45c-d252-50b8-5c6e-19f39ce79317"),
    detail::texture_uuid("24daea5f-0539-cfcf-047f-fbc40b2786ba"),
    detail::texture_uuid("52cc6bb6-2ee5-e632-d3ad-50197b1dcb8a"),
    detail::texture_uuid("43529ce8-7faa-ad92-165a-bc4078371687"),
    detail::texture_uuid("09aac1fb-6bce-0bee-7d44-caac6dbb6c63"),
    detail::texture_uuid("ff62763f-d60a-9855-890b-0c96f8f8cd98"),
    detail::texture_uuid("8e915e25-31d1-cc95-ae08-d58a47488251"),
    detail::texture_uuid("9742065b-19b5-297c-858a-29711d539043"),
    detail::texture_uuid("03642e83-2bd1-4eb9-34b4-4c47ed586d2d"),
    detail::texture_uuid("edd51b77-fc10-ce7a-4b3d-011dfc349e4f"),
    detail::texture_uuid("c228d1cf-4b5d-4ba8-84f4-899a0796aa97"), // absent/default avatar image
    detail::texture_uuid("3a367d1c-bef1-6d43-7595-e88c1e3aadb3")  // deliberately invisible
};
inline std::optional<unsigned> special_texture(const session::Uuid& id) {
    for (unsigned i=0;i<special_textures.size();++i) if (id==special_textures[i]) return i;
    return {};
}
inline std::optional<BakeSlot> bake_slot(const session::Uuid& id) {
    const auto i=special_texture(id);
    return i && *i<baked_texture_faces.size()?std::optional{BakeSlot(*i)}:std::nullopt;
}
// Bakes that are painted on the body's skin, as opposed to eyes, hair and the skirt.
inline bool skin_bake(BakeSlot slot) {
    return slot==BakeSlot::head || slot==BakeSlot::upper || slot==BakeSlot::lower || slot==BakeSlot::left_arm ||
        slot==BakeSlot::left_leg || slot==BakeSlot::aux1 || slot==BakeSlot::aux2 || slot==BakeSlot::aux3;
}
enum class ImageKind { absent, invisible, asset, baked };
struct ImageSource {
    ImageKind kind=ImageKind::absent;
    session::Uuid image{};
    BakeSlot slot=BakeSlot::head;
};
inline ImageSource baked_image(const world::TextureEntry* textures,BakeSlot slot) {
    if(!textures || unsigned(slot)>=baked_texture_faces.size()) return {};
    const auto& image=textures->face(baked_texture_faces[unsigned(slot)]).texture;
    if(image==special_textures[12]) return {ImageKind::invisible};
    if(image==session::Uuid{} || special_texture(image)) return {};
    return {ImageKind::baked,image,slot};
}
inline ImageSource resolve_image(const session::Uuid& image,const world::TextureEntry* textures) {
    if(auto slot=bake_slot(image)) return baked_image(textures,*slot);
    if(image==special_textures[12]) return {ImageKind::invisible};
    if(image==session::Uuid{} || image==special_textures[11]) return {};
    return {ImageKind::asset,image};
}
}
