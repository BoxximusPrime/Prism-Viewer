#pragma once
#include "asset_streamer.h"
#include "renderer.h"
#include <array>
#include <vector>

namespace prism {
// The sun, moon and star textures a region's sky names (doc/environment-settings.md, section 16.4), and its
// cloud texture with the one it is blending toward, fetched as any other texture is and kept while the sky
// still names them.
class SkyTextures {
public:
    enum Slot : unsigned {sun,moon,star,cloud,cloud_next,count};
    // Renderer texture handles ready to draw, in Slot order: no_texture where the sky names none, or
    // where it has not arrived or could not be fetched.
    std::array<std::uint64_t,count> update(const std::array<session::Uuid,count>& ids,Renderer&,const streaming::AssetClient&);
private:
    struct Entry {session::Uuid id{};streaming::Handle<texture::Asset> request;std::uint64_t handle=no_texture;bool failed=false;};
    std::array<Entry,count> entries_;
    std::vector<std::uint64_t> retiring_; // textures no longer named, removed once the renderer can let them go
};
}
