#pragma once
#include "avatar_textures.h"
#include <algorithm>
#include <compare>
#include <tuple>

namespace prism::session {
struct BakedTextureSource {
    Uuid avatar{}, image{}, context{};
    avatar::BakeSlot slot=avatar::BakeSlot::head;
    std::uint64_t generation=0;
    bool valid() const {
        const auto nonzero=[](const Uuid& id){return std::any_of(id.begin(),id.end(),[](auto b){return b!=0;});};
        return nonzero(avatar) && nonzero(image) && nonzero(context) && generation &&
               unsigned(slot)<avatar::baked_texture_faces.size() && !avatar::special_texture(image);
    }
    // Generation authorizes transport; immutable content can survive a reconnect.
    auto identity() const {return std::tie(context,avatar,slot,image);}
    auto operator<=>(const BakedTextureSource& other) const {return identity()<=>other.identity();}
    bool operator==(const BakedTextureSource& other) const {return identity()==other.identity();}
};
class MeshEndpoint;
std::optional<Uuid> baked_context(const MeshEndpoint&);
std::optional<Uuid> baked_cache_key(const BakedTextureSource&);
}
