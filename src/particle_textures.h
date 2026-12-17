#pragma once
#include "asset_streamer.h"
#include "renderer.h"
#include <map>
#include <span>
#include <vector>

namespace prism {
// The images particle sources name, fetched as any other texture is and let go a while after nothing names
// them. The null id is the reference viewer's default particle (pixiesmall.j2c, a soft white dot), made here.
class ParticleTextures {
public:
    // Call once a frame with every id in use (particles::Simulation::textures).
    void update(std::span<const session::Uuid> ids,Renderer&,const streaming::AssetClient&);
    // A handle ready to draw: the image's, the default particle's when the image could not be had, or
    // no_texture while it is on its way.
    std::uint64_t handle(const session::Uuid& id) const;
    void clear(Renderer&);
private:
    struct Entry {streaming::Handle<texture::Asset> request;std::uint64_t handle=no_texture,seen=0;bool failed=false;};
    std::map<session::Uuid,Entry> entries_;
    std::vector<std::uint64_t> retiring_;
    std::uint64_t frame_=0,default_=no_texture;
    const Renderer* renderer_=nullptr;
};
}
