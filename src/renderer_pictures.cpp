#include "renderer_impostors.h"
#include <DirectXPackedVector.h>
#include <algorithm>
#include <cmath>
#include <map>

namespace prism {
using namespace DirectX;
namespace {
using Clock=std::chrono::steady_clock;
// The main view's tone curve (tonemap.hlsl, Hill's ACES fit) on one linear colour.
XMFLOAT3 aces_fitted(XMFLOAT3 c) {
    const float in[3][3]={{.59719f,.35458f,.04823f},{.07600f,.90834f,.01566f},{.02840f,.13383f,.83777f}};
    const float out[3][3]={{1.60475f,-.53108f,-.07367f},{-.10208f,1.10813f,-.00605f},{-.00327f,-.07276f,1.07602f}};
    const float v[3]={c.x,c.y,c.z};float a[3],b[3];
    for(int i=0;i<3;++i)a[i]=in[i][0]*v[0]+in[i][1]*v[1]+in[i][2]*v[2];
    for(float& x:a)x=(x*(x+.0245786f)-.000090537f)/(x*(.983729f*x+.4329510f)+.238081f);
    for(int i=0;i<3;++i)b[i]=std::clamp(out[i][0]*a[0]+out[i][1]*a[1]+out[i][2]*a[2],0.f,1.f);
    return {b[0],b[1],b[2]};
}
float encode_srgb(float v) {v=std::clamp(v,0.f,1.f);return v<=.0031308f ? 12.92f*v : 1.055f*std::pow(v,1.f/2.4f)-.055f;}
}
void Renderer::capture_avatar_pictures(std::vector<AvatarPictureCapture> requests) {
    if(requests.empty())return;
    if(!pictures_)pictures_=std::make_unique<PictureState>();
    std::lock_guard lock(pictures_->mutex);
    for(auto& request:requests)pictures_->queued.push_back(std::move(request));
}
void Renderer::cancel_avatar_pictures() {
    if(!pictures_)return;
    std::lock_guard lock(pictures_->mutex);
    pictures_->queued.clear();pictures_->cancelled=true;
}
std::vector<AvatarPictureResult> Renderer::take_avatar_pictures() {
    if(!pictures_)return {};
    std::lock_guard lock(pictures_->mutex);
    return std::exchange(pictures_->results,{});
}
InstanceView Renderer::prepare_pictures(InstanceView source) {
    if(!pictures_)pictures_=std::make_unique<PictureState>();
    auto& p=*pictures_;
    // A capture that never reached the capture pass (a frame drawn without one) goes again.
    for(auto& capture:p.captures)if(!capture.recorded)p.active.insert(p.active.begin(),{capture.request,Clock::now()});
    p.captures.clear();
    {
        std::lock_guard lock(p.mutex);
        if(p.cancelled) {p.active.clear();p.cancelled=false;}
        for(auto& request:p.queued)p.active.push_back({std::move(request),Clock::now()});
        p.queued.clear();
    }
    std::map<SceneId,std::vector<const Instance*>> hidden;
    for(std::size_t i=0;i<source.size();++i)if(source[i].avatar_preview)hidden[source[i].avatar].push_back(&source[i]);
    if(hidden.empty() && p.active.empty())return source;
    p.visible.clear();
    if(!hidden.empty()) {
        p.visible.reserve(source.size());
        for(std::size_t i=0;i<source.size();++i)if(!source[i].avatar_preview)p.visible.push_back(&source[i]);
    }
    std::vector<AvatarPictureResult> failed;
    std::vector<bool> used(p.targets.size(),false);
    const auto now=Clock::now();
    for(auto it=p.active.begin();it!=p.active.end() && p.captures.size()<2;) {
        const auto& request=it->request;
        const auto waited=std::chrono::duration<double>(now-it->queued).count();
        const auto found=hidden.find(request.group);
        bool ready=found!=hidden.end(),images=true;
        if(ready)for(const auto* instance:found->second) {
            if(!mesh_ready(instance->mesh) || (instance->skin && (!valid_palette(*instance->skin) || !valid_morph_weights(instance->skin->morph_weights))))ready=false;
            for(const auto& face:instance->faces) {
                if(face.hidden || face.invisible)continue;
                if(face.texture!=no_texture && !texture_ready(face.texture))images=false;
                if(face.surface)for(const auto& texture:face.surface->textures)
                    if(texture.present && texture.handle!=no_texture && !texture_ready(texture.handle))images=false;
            }
        }
        // Geometry is waited for up to ten seconds; images up to three, then it is pictured as it stands.
        if(!ready || (!images && waited<3)) {
            if(waited>10) {failed.push_back({request.id,nullptr});it=p.active.erase(it);}
            else ++it;
            continue;
        }
        const unsigned width=std::clamp(request.width,8u,1024u),height=std::clamp(request.height,8u,1024u);
        std::size_t target=0;
        while(target<p.targets.size() && (used[target] || p.targets[target].width!=width || p.targets[target].height!=height))++target;
        if(target==p.targets.size()) {
            PictureState::Target made;made.width=width;made.height=height;
            made.color=device_->createTexture(nvrhi::TextureDesc().setWidth(width).setHeight(height).setFormat(nvrhi::Format::RGBA16_FLOAT)
                .setIsRenderTarget(true).setDebugName("avatar picture color").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
            made.depth=device_->createTexture(nvrhi::TextureDesc().setWidth(width).setHeight(height).setFormat(nvrhi::Format::D32S8)
                .setIsRenderTarget(true).setDebugName("avatar picture depth").enableAutomaticStateTracking(nvrhi::ResourceStates::DepthWrite));
            if(made.color && made.depth)made.framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(made.color).setDepthAttachment(made.depth));
            if(!made.framebuffer) {failed.push_back({request.id,nullptr});it=p.active.erase(it);continue;}
            // Sizes in use stay; a few at most.
            if(p.targets.size()>=8) {p.targets.erase(p.targets.begin());used.erase(used.begin());}
            p.targets.push_back(std::move(made));used.push_back(false);target=p.targets.size()-1;
        }
        used[target]=true;const auto& t=p.targets[target];
        PictureState::Capture capture;capture.request=request;capture.instances=found->second;
        auto& entry=capture.entry;
        entry.color=t.color;entry.depth=t.depth;entry.target=t.framebuffer;entry.width=width;entry.height=height;
        entry.resolution=std::max(width,height);entry.picture=true;entry.valid=true;
        const auto eye=XMLoadFloat3(&request.eye),look=XMLoadFloat3(&request.target);
        const auto direction=XMVector3Normalize(look-eye);
        const auto up=std::abs(XMVectorGetY(direction))>.99f ? XMVectorSet(0,0,-1,0) : XMVectorSet(0,1,0,0);
        const float distance=XMVectorGetX(XMVector3Length(look-eye));
        const float fov=std::clamp(request.fov,.05f,2.5f);
        const float aspect=float(width)/float(height),span=2*distance*std::tan(fov*.5f);
        // Orthographic: nothing in front of the eye is clipped, as a parallel view has no reason to stop at it.
        const auto projection=request.orthographic ? XMMatrixOrthographicRH(span*aspect,span,-distance,distance+20.f)
                                                   : XMMatrixPerspectiveFovRH(fov,aspect,std::max(.01f,distance*.05f),distance+20.f);
        XMStoreFloat4x4(&entry.projection,XMMatrixLookAtRH(eye,look,up)*projection);
        p.captures.push_back(std::move(capture));
        it=p.active.erase(it);
    }
    if(!failed.empty()) {std::lock_guard lock(p.mutex);for(auto& item:failed)p.results.push_back(std::move(item));}
    return hidden.empty() ? source : InstanceView(std::span<const Instance* const>(p.visible));
}
InstanceView Renderer::add_picture_captures(InstanceView view) {
    if(!pictures_ || pictures_->captures.empty())return view;
    if(!impostors_)impostors_=std::make_unique<ImpostorState>();
    auto& state=*impostors_;auto& p=*pictures_;
    if(state.suppressed.size()!=view.size() || state.capture.size()!=view.size()) {
        state.suppressed.assign(view.size(),false);state.capture.assign(view.size(),-1);
    }
    p.combined.clear();p.combined.reserve(view.size()+64);
    for(std::size_t i=0;i<view.size();++i)p.combined.push_back(&view[i]);
    for(auto& capture:p.captures) {
        const int index=int(state.updates.size());state.updates.push_back(&capture.entry);
        for(const auto* instance:capture.instances) {p.combined.push_back(instance);state.suppressed.push_back(true);state.capture.push_back(index);}
    }
    return InstanceView(std::span<const Instance* const>(p.combined));
}
void Renderer::record_picture_readbacks(nvrhi::ICommandList* commands) {
    if(!pictures_)return;
    auto& p=*pictures_;
    std::vector<AvatarPictureResult> failed;
    for(auto& capture:p.captures) {
        if(capture.recorded)continue;
        PictureState::Readback readback;readback.request=capture.request;
        readback.pixels=device_->createStagingTexture(nvrhi::TextureDesc().setWidth(capture.entry.width).setHeight(capture.entry.height)
            .setFormat(nvrhi::Format::RGBA16_FLOAT).setDebugName("avatar picture readback"),nvrhi::CpuAccessMode::Read);
        readback.exposure=device_->createBuffer(nvrhi::BufferDesc().setByteSize(8).setCpuAccess(nvrhi::CpuAccessMode::Read)
            .setDebugName("avatar picture exposure").enableAutomaticStateTracking(nvrhi::ResourceStates::CopyDest));
        readback.done=device_->createEventQuery();
        capture.recorded=true;
        if(!readback.pixels || !readback.exposure || !readback.done) {failed.push_back({capture.request.id,nullptr});continue;}
        commands->copyTexture(readback.pixels,nvrhi::TextureSlice(),capture.entry.color,nvrhi::TextureSlice());
        commands->copyBuffer(readback.exposure,0,exposure_value_,0,8);
        p.readbacks.push_back(std::move(readback));
    }
    if(!failed.empty()) {std::lock_guard lock(p.mutex);for(auto& item:failed)p.results.push_back(std::move(item));}
}
void Renderer::submit_pictures() {
    if(!pictures_)return;
    for(auto& readback:pictures_->readbacks)if(!readback.submitted) {
        device_->resetEventQuery(readback.done);device_->setEventQuery(readback.done,nvrhi::CommandQueue::Graphics);readback.submitted=true;
    }
}
void Renderer::poll_pictures() {
    if(!pictures_ || pictures_->readbacks.empty())return;
    auto& p=*pictures_;
    std::vector<AvatarPictureResult> done;
    for(auto it=p.readbacks.begin();it!=p.readbacks.end();) {
        if(!it->submitted || !device_->pollEventQuery(it->done)) {++it;continue;}
        float exposure[2]={1,0};
        if(const auto* mapped=static_cast<const float*>(device_->mapBuffer(it->exposure,nvrhi::CpuAccessMode::Read))) {
            exposure[0]=mapped[0];exposure[1]=mapped[1];device_->unmapBuffer(it->exposure);
        }
        if(!std::isfinite(exposure[0]) || exposure[0]<=0)exposure[0]=1;
        const float share=std::isfinite(exposure[1]) ? std::clamp(exposure[1],0.f,1.f) : 0.f;
        const unsigned width=std::clamp(it->request.width,8u,1024u),height=std::clamp(it->request.height,8u,1024u);
        std::size_t pitch=0;
        const auto* source=static_cast<const std::uint8_t*>(device_->mapStagingTexture(it->pixels,nvrhi::TextureSlice(),nvrhi::CpuAccessMode::Read,&pitch));
        AvatarPictureResult result;result.id=it->request.id;
        if(source && pitch>=std::size_t(width)*8) {
            auto image=std::make_shared<texture::Image>();image->width=width;image->height=height;image->rgba.resize(std::size_t(width)*height*4);
            const auto& background=it->request.background;
            const float back_alpha=std::clamp(background[3],0.f,1.f);
            image->opaque=back_alpha>=1;
            for(unsigned y=0;y<height;++y) {
                const auto* row=reinterpret_cast<const PackedVector::HALF*>(source+std::size_t(y)*pitch);
                for(unsigned x=0;x<width;++x) {
                    float value[4];for(unsigned c=0;c<4;++c)value[c]=PackedVector::XMConvertHalfToFloat(row[x*4+c]);
                    for(float& v:value)if(!std::isfinite(v))v=0;
                    // Colour is held premultiplied by coverage (as impostors keep it); tone-map the surface's own colour.
                    const float alpha=std::clamp(value[3],0.f,1.f);
                    XMFLOAT3 exposed{0,0,0};
                    if(alpha>1e-4f)exposed={std::max(0.f,value[0]/alpha)*exposure[0],std::max(0.f,value[1]/alpha)*exposure[0],std::max(0.f,value[2]/alpha)*exposure[0]};
                    const auto curved=aces_fitted(exposed);
                    const float toned[3]={std::clamp(std::lerp(exposed.x,curved.x,share),0.f,1.f),std::clamp(std::lerp(exposed.y,curved.y,share),0.f,1.f),
                                          std::clamp(std::lerp(exposed.z,curved.z,share),0.f,1.f)};
                    const float covered=alpha+back_alpha*(1-alpha);
                    auto* out=&image->rgba[(std::size_t(y)*width+x)*4];
                    for(unsigned c=0;c<3;++c) {
                        const float mixed=covered>0 ? (toned[c]*alpha+background[c]*back_alpha*(1-alpha))/covered : 0.f;
                        out[c]=std::uint8_t(std::lround(encode_srgb(mixed)*255.f));
                    }
                    out[3]=std::uint8_t(std::lround(std::clamp(covered,0.f,1.f)*255.f));
                }
            }
            result.image=std::move(image);
        }
        if(source)device_->unmapStagingTexture(it->pixels);
        done.push_back(std::move(result));
        it=p.readbacks.erase(it);
    }
    if(!done.empty()) {std::lock_guard lock(p.mutex);for(auto& item:done)p.results.push_back(std::move(item));}
}
}
