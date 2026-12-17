#include "sky_textures.h"

namespace prism {
std::array<std::uint64_t,SkyTextures::count> SkyTextures::update(const std::array<session::Uuid,count>& ids,Renderer& renderer,
                                                                 const streaming::AssetClient& assets) {
    std::erase_if(retiring_,[&](std::uint64_t handle) {return renderer.try_remove_texture(handle);});
    std::array<std::uint64_t,count> ready;ready.fill(no_texture);
    for (unsigned i=0;i<count;++i) {
        auto& entry=entries_[i];
        if (entry.id!=ids[i]) {
            if (entry.handle!=no_texture) retiring_.push_back(entry.handle);
            entry=Entry{};entry.id=ids[i];
        }
        if (entry.id==session::Uuid{} || entry.failed) continue;
        if (entry.handle!=no_texture) {
            if (renderer.texture_ready(entry.handle)) ready[i]=entry.handle;
            continue;
        }
        if (!assets) continue;
        // Shown small, so 1024 texels is plenty; colour textures, so filtered in linear light. Cloud textures
        // are noise read as numbers (shaders/clouds.hlsl), so their mips average the stored values.
        const auto sampling=i>=cloud ? texture::Sampling::linear_mips : texture::Sampling::srgb_mips;
        if (!entry.request) entry.request=assets.request_texture(entry.id,{50,1024,sampling});
        const auto asset=entry.request.snapshot();
        if (asset.failure==streaming::Failure::context_reset) {entry.request={};continue;} // the request went, not the image
        if (!asset.status().usable() && !asset.status().needs_poll()) {entry.failed=true;continue;}
        if (asset.status().final() && asset.image) if (const auto handle=renderer.add_texture(asset.image)) entry.handle=*handle;
    }
    return ready;
}
}
