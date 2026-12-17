#include "particle_textures.h"
#include <algorithm>
#include <cmath>

namespace prism {
namespace {
// About as long as a burst takes to come round again; images kept no longer than that once unnamed.
constexpr std::uint64_t keep_frames=600;
constexpr std::size_t entry_limit=512;
std::shared_ptr<texture::Image> default_particle() {
    auto image=std::make_shared<texture::Image>();
    constexpr unsigned size=32;
    image->width=image->height=size;image->rgba.resize(size*size*4);image->opaque=false;
    for(unsigned y=0;y<size;++y)for(unsigned x=0;x<size;++x) {
        const float dx=(float(x)+.5f)/size*2-1,dy=(float(y)+.5f)/size*2-1,r=std::sqrt(dx*dx+dy*dy);
        const float a=std::clamp(1-r,0.f,1.f);
        auto* p=&image->rgba[(y*size+x)*4];p[0]=p[1]=p[2]=255;p[3]=std::uint8_t(std::lround(255*a*a));
    }
    texture::prepare_image(*image,size,texture::Sampling::srgb_mips);
    return image;
}
}

void ParticleTextures::update(std::span<const session::Uuid> ids,Renderer& renderer,const streaming::AssetClient& assets) {
    renderer_=&renderer;++frame_;
    std::erase_if(retiring_,[&](std::uint64_t handle){return renderer.try_remove_texture(handle);});
    if(default_==no_texture)if(const auto handle=renderer.add_texture(default_particle()))default_=*handle;
    for(const auto& id:ids) {
        if(id==session::Uuid{})continue;
        auto found=entries_.find(id);
        if(found==entries_.end()) {
            if(entries_.size()>=entry_limit)continue;
            found=entries_.emplace(id,Entry{}).first;
        }
        auto& entry=found->second;entry.seen=frame_;
        if(entry.failed || entry.handle!=no_texture || !assets)continue;
        // Particles are seldom large on screen: 512 texels is plenty. Colour images, filtered in linear light.
        if(!entry.request)entry.request=assets.request_texture(id,{40,512,texture::Sampling::srgb_mips});
        const auto asset=entry.request.snapshot();
        if(asset.failure==streaming::Failure::context_reset) {entry.request={};continue;} // the request went, not the image
        if(!asset.status().usable() && !asset.status().needs_poll()) {entry.failed=true;entry.request={};continue;}
        if(asset.status().final() && asset.image)if(const auto handle=renderer.add_texture(asset.image)) {entry.handle=*handle;entry.request={};}
    }
    for(auto it=entries_.begin();it!=entries_.end();) {
        if(frame_-it->second.seen<=keep_frames) {++it;continue;}
        if(it->second.handle!=no_texture)retiring_.push_back(it->second.handle);
        it=entries_.erase(it);
    }
}

std::uint64_t ParticleTextures::handle(const session::Uuid& id) const {
    const auto ready=[&](std::uint64_t handle){return handle!=no_texture && renderer_ && renderer_->texture_ready(handle) ? handle : no_texture;};
    if(id==session::Uuid{})return ready(default_);
    const auto found=entries_.find(id);
    if(found==entries_.end())return no_texture;
    // An image that could not be had must not hide the system: its particles draw as the default one.
    return ready(found->second.failed ? default_ : found->second.handle);
}

void ParticleTextures::clear(Renderer& renderer) {
    for(const auto& [id,entry]:entries_)if(entry.handle!=no_texture)retiring_.push_back(entry.handle);
    entries_.clear();
    std::erase_if(retiring_,[&](std::uint64_t handle){return renderer.try_remove_texture(handle);});
}
}
