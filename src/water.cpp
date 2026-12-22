#include "water.h"
#include "runtime_paths.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <vector>
namespace prism {
namespace {
using namespace DirectX;
void check(bool ok,const char* text) {if(!ok)throw std::runtime_error(text);}
nvrhi::ShaderHandle shader(nvrhi::IDevice* device,const char* name,nvrhi::ShaderType type) {
    std::ifstream file(std::filesystem::path(PRISM_WATER_SHADER_DIR)/(std::string(name)+".dxil"),std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(file)),{});
    check(!bytes.empty(),"Water shader unavailable");
    auto result=device->createShader(nvrhi::ShaderDesc().setShaderType(type),bytes.data(),bytes.size());
    check(bool(result),"Water shader creation failed");return result;
}
struct Simulation {unsigned stage,axis;float time;unsigned dimension;};
// water_wake.hlsl WakeStep. An outline is its place (x, z, cosine, sine) and its size (half length, half width, weight).
struct WakeStep {
    int shift[2];unsigned count,fresh;
    XMFLOAT4 window,motion,churn;
    XMFLOAT4 now[water_wake_limit][2],before[water_wake_limit][2];
};
}
WaterRenderer::WaterRenderer(nvrhi::IDevice* device):device_(device) {
    clear_terrain();
    constants_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(Frame)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(16).setDebugName("water frame"));
    clamp_=device_->createSampler(nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
    wrap_=device_->createSampler(nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Wrap));
    terrain_=device_->createTexture(nvrhi::TextureDesc().setWidth(512).setHeight(512).setFormat(nvrhi::Format::R32_FLOAT)
        .setDebugName("water terrain heights").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    auto desc=nvrhi::TextureDesc().setWidth(256).setHeight(256).setFormat(nvrhi::Format::RGBA32_FLOAT).setIsUAV(true)
        .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource);
    for(auto& texture:fft_)texture=device_->createTexture(nvrhi::TextureDesc(desc).setDebugName("water FFT scratch"));
    waves_=device_->createTexture(nvrhi::TextureDesc(desc).setMipLevels(9).setDebugName("water wave slopes"));
    ripples_=device_->createTexture(nvrhi::TextureDesc(desc).setFormat(nvrhi::Format::RGBA16_FLOAT).setMipLevels(9).setDebugName("water ripple slopes"));
    caustics_=device_->createTexture(nvrhi::TextureDesc(desc).setWidth(512).setHeight(512).setFormat(nvrhi::Format::RGBA16_FLOAT).setMipLevels(10).setDebugName("water caustics"));
    fft_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(0))
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(Simulation))));
    auto pipeline=[&](const char* name) {return device_->createComputePipeline(nvrhi::ComputePipelineDesc()
        .setComputeShader(shader(device_,name,nvrhi::ShaderType::Compute)).addBindingLayout(fft_layout_));};
    spectrum_=pipeline("water_spectrum");transform_=pipeline("water_transform");resolve_=pipeline("water_resolve");mip_=pipeline("water_downsample");
    caustic_=pipeline("water_caustics");
    for(unsigned i=0;i<2;++i)fft_bindings_[i]=device_->createBindingSet(nvrhi::BindingSetDesc()
        .addItem(nvrhi::BindingSetItem::Texture_SRV(0,fft_[1-i])).addItem(nvrhi::BindingSetItem::Texture_UAV(0,fft_[i]))
        .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(Simulation))),fft_layout_);
    resolve_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,fft_[0]))
        .addItem(nvrhi::BindingSetItem::Texture_UAV(0,waves_)).addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(Simulation))),fft_layout_);
    ripple_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,fft_[0]))
        .addItem(nvrhi::BindingSetItem::Texture_UAV(0,ripples_,nvrhi::Format::UNKNOWN,{0,1,0,1})).addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(Simulation))),fft_layout_);
    const auto mips=[&](nvrhi::ITexture* texture,auto& bindings) {
        for(unsigned i=0;i<bindings.size();++i)bindings[i]=device_->createBindingSet(nvrhi::BindingSetDesc()
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,texture,nvrhi::Format::UNKNOWN,{i,1,0,1}))
            .addItem(nvrhi::BindingSetItem::Texture_UAV(0,texture,nvrhi::Format::UNKNOWN,{i+1,1,0,1}))
            .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(Simulation))),fft_layout_);
    };
    mips(waves_,mip_bindings_);mips(ripples_,ripple_mip_bindings_);mips(caustics_,caustic_mip_bindings_);
    caustic_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,waves_,nvrhi::Format::UNKNOWN,{0,1,0,1}))
        .addItem(nvrhi::BindingSetItem::Texture_UAV(0,caustics_,nvrhi::Format::UNKNOWN,{0,1,0,1})).addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(Simulation))),fft_layout_);
    // The wakes: two states, what the surface reads of them, and their step.
    const auto wake_desc=nvrhi::TextureDesc(desc).setWidth(wake_texels).setHeight(wake_texels).setFormat(nvrhi::Format::RGBA16_FLOAT);
    for(auto& texture:wake_)texture=device_->createTexture(nvrhi::TextureDesc(wake_desc).setDebugName("water wake state"));
    wake_surface_=device_->createTexture(nvrhi::TextureDesc(wake_desc).setMipLevels(wake_mips).setDebugName("water wake slopes"));
    wake_constants_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(WakeStep)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(16).setDebugName("water wake step"));
    wake_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0))
        .addItem(nvrhi::BindingLayoutItem::Texture_UAV(0)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(1)));
    check(wake_[0] && wake_[1] && wake_surface_ && wake_constants_ && wake_layout_,"Water wake resources unavailable");
    wake_step_=device_->createComputePipeline(nvrhi::ComputePipelineDesc()
        .setComputeShader(shader(device_,"water_wake",nvrhi::ShaderType::Compute)).addBindingLayout(wake_layout_));
    for(unsigned i=0;i<2;++i)wake_bindings_[i]=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,wake_constants_))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(0,wake_[1-i])).addItem(nvrhi::BindingSetItem::Texture_UAV(0,wake_[i]))
        .addItem(nvrhi::BindingSetItem::Texture_UAV(1,wake_surface_,nvrhi::Format::UNKNOWN,{0,1,0,1})),wake_layout_);
    mips(wake_surface_,wake_mip_bindings_);
    check(wake_step_ && wake_bindings_[0] && wake_bindings_[1],"Water wake step unavailable");
    for(auto& binding:wake_mip_bindings_)check(bool(binding),"Water wake mip binding unavailable");
    layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel).setRegisterSpace(8)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(2)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(3))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(4)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(5))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(6))
        .addItem(nvrhi::BindingLayoutItem::Sampler(0)).addItem(nvrhi::BindingLayoutItem::Sampler(1)));
    check(constants_ && clamp_ && wrap_ && terrain_ && waves_ && ripples_ && fft_[0] && fft_[1] && layout_ && spectrum_ && transform_ && resolve_ && mip_ && caustics_ && caustic_,"Water resources unavailable");
    check(fft_bindings_[0] && fft_bindings_[1] && resolve_binding_ && ripple_binding_,"Water FFT bindings unavailable");
    for(auto& binding:mip_bindings_)check(bool(binding),"Water mip binding unavailable");
    for(auto& binding:ripple_mip_bindings_)check(bool(binding),"Water ripple mip binding unavailable");
    for(auto& binding:caustic_mip_bindings_)check(bool(binding),"Water caustic mip binding unavailable");
    check(bool(caustic_binding_),"Water caustic binding unavailable");
}
void WaterRenderer::clear_terrain() {heights_.fill(-65536);terrain_dirty_=true;last_seconds_=-1;wave_time_=0;caustic_time_=0;wake_live_=false;}
void WaterRenderer::terrain(const MeshData& mesh) {
    for(const auto& vertex:mesh.vertices) {
        const auto& p=vertex.position;
        if(!std::isfinite(p.x)||!std::isfinite(p.y)||!std::isfinite(p.z))continue;
        int x=int(std::lround(p.x)),y=int(std::lround(-p.z));
        if(x>=0 && x<512 && y>=0 && y<512)heights_[y*512+x]=p.y;
    }
    terrain_dirty_=true;
}
void WaterRenderer::targets(nvrhi::IFramebuffer* target) {
    const auto& desc=target->getDesc();const auto& color=desc.colorAttachments[0].texture->getDesc();
    const bool resized=width_!=color.width || height_!=color.height;
    if(!resized && binding_ && bound_reflection_==reflection_.Get())return;
    if(resized) {
        width_=color.width;height_=color.height;
        color_=device_->createTexture(nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(color.format)
            .setDebugName("water pre-surface color").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        depth_=device_->createTexture(nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(desc.depthAttachment.texture->getDesc().format).setIsTypeless(true)
            .setDebugName("water pre-surface depth").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        check(color_ && depth_,"Water scene copies unavailable");
    }
    // Without a planar reflection its place holds the scene copy, which is then not read.
    const auto bind=[&](nvrhi::ITexture* reflection) {
        return device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,constants_))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,color_)).addItem(nvrhi::BindingSetItem::Texture_SRV(1,depth_))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(2,terrain_)).addItem(nvrhi::BindingSetItem::Texture_SRV(3,waves_))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(4,reflection)).addItem(nvrhi::BindingSetItem::Texture_SRV(5,ripples_))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(6,wake_surface_))
            .addItem(nvrhi::BindingSetItem::Sampler(0,clamp_)).addItem(nvrhi::BindingSetItem::Sampler(1,wrap_)),layout_);
    };
    binding_=bind(reflection_ ? reflection_.Get() : color_.Get());bound_reflection_=reflection_.Get();
    if(resized || !capture_binding_)capture_binding_=bind(color_);
    check(binding_ && capture_binding_,"Water scene binding unavailable");
}
void WaterRenderer::pipelines(nvrhi::IFramebuffer* target,nvrhi::IBindingLayout* lighting,nvrhi::IBindingLayout* shadows) {
    if(sky_)return;
    auto vertex=shader(device_,"water_vs",nvrhi::ShaderType::Vertex);
    nvrhi::RenderState state;state.rasterState.setCullNone();state.depthStencilState.disableDepthTest().disableDepthWrite();
    auto desc=nvrhi::GraphicsPipelineDesc().setVertexShader(vertex).setPixelShader(shader(device_,"water_sky",nvrhi::ShaderType::Pixel))
        .setRenderState(state).addBindingLayout(layout_).addBindingLayout(lighting).addBindingLayout(shadows);
    sky_=device_->createGraphicsPipeline(desc,target->getFramebufferInfo());
    state.depthStencilState.enableDepthTest().enableDepthWrite().setDepthFunc(nvrhi::ComparisonFunc::LessOrEqual);
    // The surface leaves the scene target's alpha alone: it holds the glow of what is under the water.
    state.blendState.targets[0].setColorWriteMask(nvrhi::ColorMask::Red|nvrhi::ColorMask::Green|nvrhi::ColorMask::Blue);
    surface_=device_->createGraphicsPipeline(desc.setRenderState(state).setPixelShader(shader(device_,"water_ps",nvrhi::ShaderType::Pixel)),target->getFramebufferInfo());
    check(sky_ && surface_,"Water graphics pipelines unavailable");
}
void WaterRenderer::reflection_pipelines(nvrhi::IFramebuffer* target,nvrhi::IBindingLayout* lighting,nvrhi::IBindingLayout* shadows) {
    if(mask_)return;
    auto vertex=shader(device_,"water_vs",nvrhi::ShaderType::Vertex);
    // The sky lies at the far plane, behind the mask and behind the scene drawn after it.
    nvrhi::RenderState state;state.rasterState.setCullNone();
    state.depthStencilState.enableDepthTest().disableDepthWrite().setDepthFunc(nvrhi::ComparisonFunc::LessOrEqual);
    auto desc=nvrhi::GraphicsPipelineDesc().setVertexShader(vertex).setPixelShader(shader(device_,"water_sky",nvrhi::ShaderType::Pixel))
        .setRenderState(state).addBindingLayout(layout_).addBindingLayout(lighting).addBindingLayout(shadows);
    reflection_sky_=device_->createGraphicsPipeline(desc,target->getFramebufferInfo());
    // The mask writes depth alone, whatever is there.
    state.depthStencilState.enableDepthTest().enableDepthWrite().setDepthFunc(nvrhi::ComparisonFunc::Always);
    state.blendState.targets[0].setColorWriteMask(nvrhi::ColorMask(0));
    mask_=device_->createGraphicsPipeline(desc.setRenderState(state).setPixelShader(shader(device_,"water_mask",nvrhi::ShaderType::Pixel)),target->getFramebufferInfo());
    check(mask_ && reflection_sky_,"Water reflection pipelines unavailable");
}
void WaterRenderer::reflection_mask(nvrhi::ICommandList* commands,nvrhi::IFramebuffer* target,nvrhi::IFramebuffer* scene,const nvrhi::Rect& area,DirectX::FXMMATRIX vp,
                                    const XMFLOAT3& eye,float height,float margin,float reach,nvrhi::IBindingLayout* lighting_layout,nvrhi::IBindingLayout* shadows_layout,
                                    nvrhi::IBindingSet* lighting,nvrhi::IBindingSet* shadows) {
    targets(scene);reflection_pipelines(target,lighting_layout,shadows_layout);
    // The main view's depth so far; surface() takes its own copy when its turn comes.
    commands->copyTexture(depth_,nvrhi::TextureSlice(),scene->getDesc().depthAttachment.texture,nvrhi::TextureSlice());
    const auto& size=target->getDesc().colorAttachments[0].texture->getDesc();
    Frame value{};XMStoreFloat4x4(&value.inverse,XMMatrixInverse(nullptr,vp));XMStoreFloat4x4(&value.view_projection,vp);
    value.eye={eye.x,eye.y,eye.z,height};value.viewport={float(size.width),float(size.height),margin,reach};
    commands->writeBuffer(constants_,&value,sizeof(value));
    commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(mask_).setFramebuffer(target)
        .setViewport(nvrhi::ViewportState().addViewport(nvrhi::Viewport(float(size.width),float(size.height))).addScissorRect(area))
        .addBindingSet(capture_binding_).addBindingSet(lighting).addBindingSet(shadows));
    commands->draw(nvrhi::DrawArguments().setVertexCount(3));
}
void WaterRenderer::reflection_done(nvrhi::ICommandList* commands,nvrhi::IFramebuffer* scene,nvrhi::ITexture* picture,DirectX::FXMMATRIX view_projection) {
    reflection(picture,view_projection);targets(scene);
    frame_.reflection=reflection_view_projection_;frame_.reflection_state={picture ? 1.f : 0.f,0,0,0};
    commands->writeBuffer(constants_,&frame_,sizeof(frame_));
}
void WaterRenderer::reflection(nvrhi::ITexture* picture,DirectX::FXMMATRIX view_projection) {
    reflection_=picture;XMStoreFloat4x4(&reflection_view_projection_,view_projection);
}
void WaterRenderer::reflection_sky(nvrhi::ICommandList* commands,nvrhi::IFramebuffer* target,nvrhi::IFramebuffer* scene,const nvrhi::Rect& area,DirectX::FXMMATRIX vp,
                                   const XMFLOAT3& eye,float height,nvrhi::IBindingLayout* lighting_layout,nvrhi::IBindingLayout* shadows_layout,
                                   nvrhi::IBindingSet* lighting,nvrhi::IBindingSet* shadows) {
    targets(scene);reflection_pipelines(target,lighting_layout,shadows_layout);
    // The sky pass reads the inverse matrix, the eye and the target's size; reflection_done() writes the frame's own values again.
    const auto& size=target->getDesc().colorAttachments[0].texture->getDesc();
    Frame value{};XMStoreFloat4x4(&value.inverse,XMMatrixInverse(nullptr,vp));XMStoreFloat4x4(&value.view_projection,vp);
    value.eye={eye.x,eye.y,eye.z,height};value.viewport={float(size.width),float(size.height),0,0};value.reflection_state.y=1;
    commands->writeBuffer(constants_,&value,sizeof(value));
    commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(reflection_sky_).setFramebuffer(target)
        .setViewport(nvrhi::ViewportState().addViewport(nvrhi::Viewport(float(size.width),float(size.height))).addScissorRect(area))
        .addBindingSet(capture_binding_).addBindingSet(lighting).addBindingSet(shadows));
    commands->draw(nvrhi::DrawArguments().setVertexCount(3));
}
void WaterRenderer::step_wakes(nvrhi::ICommandList* commands,const Camera& camera,float height,double elapsed,const WaterSettings& tuning,
                               std::span<const WaterWake> wakes,Frame& frame) {
    frame.wake={};frame.wake_look={};
    const bool wanted=(tuning.wakes>0 || tuning.wake_foam>0) && std::abs(camera.position.y-height)<2*water_wake_reach &&
        std::isfinite(camera.position.x) && std::isfinite(camera.position.z) && std::abs(camera.position.x)<1e6f && std::abs(camera.position.z)<1e6f;
    const bool raised=wanted && !wakes.empty();
    // Still water is not stepped. Once nothing has stood in the surface for as long as waves and foam
    // last, the steps stop until something does, and then start from still water.
    wake_quiet_=raised ? 0 : wake_quiet_+elapsed;
    if(!wanted || wake_quiet_>12*tuning.wake_life || height!=wake_height_)wake_live_=false;
    wake_height_=height;
    if(raised && !wake_live_) {wake_live_=true;wake_fresh_=true;}
    if(!wake_live_)return;
    // The square stands a little ahead of the eye, on whole texels so that moving it blurs nothing.
    const float texel=wake_side/wake_texels;
    const int origin[2]{int(std::floor((camera.position.x+std::sin(camera.yaw)*12-wake_side/2)/texel)),
                        int(std::floor((camera.position.z+std::cos(camera.yaw)*12-wake_side/2)/texel))};
    int shift[2]{};
    if(!wake_fresh_)for(unsigned i=0;i<2;++i)shift[i]=int(std::clamp<long long>((long long)origin[i]-wake_origin_[i],-int(wake_texels),int(wake_texels)));
    wake_origin_[0]=origin[0];wake_origin_[1]=origin[1];
    // The step stays under the longest the waves' speed allows on this grid; a long frame takes several.
    const float speed=1.5f*tuning.wake_speed,seconds=float(std::min(elapsed,.1)),longest=.6f*texel/speed;
    const unsigned steps=std::clamp(unsigned(std::ceil(seconds/longest)),1u,3u);
    const float h=std::min(seconds/steps,longest);
    WakeStep step{};
    const auto count=unsigned(std::min(wakes.size(),water_wake_limit));
    for(unsigned i=0;i<count;++i) {
        const auto& wake=wakes[i];
        // A thing as wide as it is deep raises the most, a hull more than a wader but not in proportion (a
        // wader's waves are short and steep). The same weight both times, so only its moving counts.
        const float narrow=std::max(wake.now.width,wake.before.width),weight=std::clamp(.8f*std::sqrt(std::max(0.f,std::min(narrow,2*wake.depth))),.1f,1.2f);
        const auto fill=[&](XMFLOAT4* out,const WaterOutline& o) {out[0]={o.x,o.z,o.cos,o.sin};out[1]={o.length,o.width,weight,0};};
        fill(step.now[i],wake.now);fill(step.before[i],wake.before);
    }
    step.window={origin[0]*texel,origin[1]*texel,texel,float(wake_texels)};
    step.motion={h,speed*speed,std::exp(-h*1.2f/tuning.wake_life),std::exp(-h*.25f)};
    step.churn={.2f,1,std::exp(-h/(3*tuning.wake_life)),4*texel};
    for(unsigned i=0;i<steps;++i) {
        // What stands in the surface, and the square's move, are taken by the first.
        step.shift[0]=i ? 0 : shift[0];step.shift[1]=i ? 0 : shift[1];step.count=i ? 0 : count;step.fresh=!i && wake_fresh_;
        commands->writeBuffer(wake_constants_,&step,sizeof(step));
        wake_target_=1-wake_target_;
        commands->setComputeState(nvrhi::ComputeState().setPipeline(wake_step_).addBindingSet(wake_bindings_[wake_target_]));
        commands->dispatch(wake_texels/8,wake_texels/8);
    }
    wake_fresh_=false;
    Simulation simulation{};
    for(unsigned i=0;i+1<wake_mips;++i) {
        simulation.dimension=(wake_texels/2)>>i;
        commands->setComputeState(nvrhi::ComputeState().setPipeline(mip_).addBindingSet(wake_mip_bindings_[i]));
        commands->setPushConstants(&simulation,sizeof(simulation));commands->dispatch((simulation.dimension+7)/8,(simulation.dimension+7)/8);
    }
    frame.wake={origin[0]*texel,origin[1]*texel,1/wake_side,texel};
    frame.wake_look={tuning.wakes,tuning.wake_foam,1,0};
}
void WaterRenderer::prepare(nvrhi::ICommandList* commands,const Camera& camera,DirectX::FXMMATRIX vp,double seconds,float height,
                            nvrhi::IFramebuffer* target,nvrhi::IBindingLayout* lighting,nvrhi::IBindingLayout* shadows,const WaterSettings& settings,
                            std::span<const WaterWake> wakes,const WaterLook& look) {
    targets(target);pipelines(target,lighting,shadows);
    Frame value{};XMStoreFloat4x4(&value.inverse,XMMatrixInverse(nullptr,vp));XMStoreFloat4x4(&value.view_projection,vp);
    value.eye={camera.position.x,camera.position.y,camera.position.z,height};
    const auto tuning=region_tuned(settings,look,camera.position.y<height);
    value.region={look.fresnel_scale,look.fresnel_offset,look.tilt_x,look.tilt_z};value.turn={look.turn_cos,look.turn_sin,1,0};
    // Integrate speed so moving the slider does not jump to another wave phase.
    double elapsed=0;
    if(std::isfinite(seconds)) {
        if(last_seconds_>=0 && seconds>=last_seconds_) {
            elapsed=seconds-last_seconds_;
            wave_time_=std::fmod(wave_time_+elapsed*tuning.wave_speed/std::sqrt(tuning.wave_scale),1200.);
            caustic_time_=std::fmod(caustic_time_+elapsed*tuning.caustic_speed,1200.);
        }
        last_seconds_=seconds;
    }
    const float time=float(wave_time_);
    value.waves={tuning.wave_scale,tuning.wave_strength,tuning.shallow_damping,tuning.ripples};
    value.optics={tuning.clarity,tuning.roughness,tuning.reflections,tuning.refraction};
    value.effects={tuning.foam,tuning.caustics,float(tuning.nearby_reflections),tuning.glitter};
    value.viewport={float(width_),float(height_),time,bounded_draw_distance(camera.draw_distance)};
    value.reflection=reflection_view_projection_;value.reflection_state={reflection_ ? 1.f : 0.f,0,0,0};
    step_wakes(commands,camera,height,elapsed,tuning,wakes,value);
    commands->writeBuffer(constants_,&value,sizeof(value));frame_=value;
    if(terrain_dirty_) {commands->writeTexture(terrain_,0,0,heights_.data(),512*sizeof(float));terrain_dirty_=false;}
    Simulation simulation{0,0,time,256};
    auto dispatch=[&](nvrhi::IComputePipeline* pipeline,nvrhi::IBindingSet* binding,unsigned size) {
        commands->setComputeState(nvrhi::ComputeState().setPipeline(pipeline).addBindingSet(binding));
        commands->setPushConstants(&simulation,sizeof(simulation));commands->dispatch((size+7)/8,(size+7)/8);
    };
    dispatch(spectrum_,fft_bindings_[0],256);
    unsigned output=1;
    for(unsigned axis=0;axis<2;++axis)for(unsigned stage=1;stage<=8;++stage) {
        simulation.axis=axis;simulation.stage=stage;dispatch(transform_,fft_bindings_[output],256);output=1-output;
    }
    // The transform holds all four bands (water_fft.hlsl): the broad waves and the chop go to waves_, the ripples and the capillary waves to ripples_.
    simulation.stage=0;dispatch(resolve_,resolve_binding_,256);
    simulation.stage=1;dispatch(resolve_,ripple_binding_,256);
    for(unsigned i=0;i<8;++i) {simulation.dimension=128>>i;dispatch(mip_,mip_bindings_[i],simulation.dimension);dispatch(mip_,ripple_mip_bindings_[i],simulation.dimension);}
    // The caustics (water_fft.hlsl): a net of light drawn on its own clock.
    simulation.time=float(caustic_time_);simulation.dimension=512;
    dispatch(caustic_,caustic_binding_,512);
    for(unsigned i=0;i<9;++i) {simulation.dimension=256>>i;dispatch(mip_,caustic_mip_bindings_[i],simulation.dimension);}
}
void WaterRenderer::sky(nvrhi::ICommandList* commands,nvrhi::IFramebuffer* target,nvrhi::IBindingSet* lighting,nvrhi::IBindingSet* shadows) {
    commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(sky_).setFramebuffer(target)
        .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width_),float(height_))))
        .addBindingSet(binding_).addBindingSet(lighting).addBindingSet(shadows));
    commands->draw(nvrhi::DrawArguments().setVertexCount(3));
}
nvrhi::IGraphicsPipeline* WaterRenderer::showing_pipeline(nvrhi::IFramebuffer* target) {
    auto& pipeline=target->getDesc().colorAttachments.size()>1 ? temporal_showing_ : showing_;
    if(!pipeline) {
        // It reads the depth the surface copied before it drew, and tests it in the shader.
        auto desc=surface_->getDesc();
        desc.renderState.depthStencilState.disableDepthTest().disableDepthWrite();
        for(auto& written:desc.renderState.blendState.targets)written.setColorWriteMask(nvrhi::ColorMask(0));
        desc.setPixelShader(shader(device_,"water_showing",nvrhi::ShaderType::Pixel));
        pipeline=device_->createGraphicsPipeline(desc,target->getFramebufferInfo());
        check(bool(pipeline),"Water visibility pipeline unavailable");
    }
    return pipeline;
}
void WaterRenderer::showing(nvrhi::ICommandList* commands,nvrhi::IFramebuffer* target,nvrhi::IBindingSet* lighting,nvrhi::IBindingSet* shadows) {
    commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(showing_pipeline(target)).setFramebuffer(target)
        .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width_),float(height_))))
        .addBindingSet(binding_).addBindingSet(lighting).addBindingSet(shadows));
    commands->draw(nvrhi::DrawArguments().setVertexCount(3));
}
void WaterRenderer::temporal_pipeline(nvrhi::IFramebuffer* target) {
    if(!temporal_surface_) {
        auto desc=surface_->getDesc();
        desc.setPixelShader(shader(device_,"water_temporal",nvrhi::ShaderType::Pixel));
        temporal_surface_=device_->createGraphicsPipeline(desc,target->getFramebufferInfo());
        check(bool(temporal_surface_),"Water temporal pipeline unavailable");
    }
}
void WaterRenderer::surface(nvrhi::ICommandList* commands,nvrhi::IFramebuffer* target,nvrhi::IBindingSet* lighting,nvrhi::IBindingSet* shadows) {
    const bool temporal=target->getDesc().colorAttachments.size()>1;
    if(temporal)temporal_pipeline(target);
    commands->copyTexture(color_,nvrhi::TextureSlice(),target->getDesc().colorAttachments[0].texture,nvrhi::TextureSlice());
    commands->copyTexture(depth_,nvrhi::TextureSlice(),target->getDesc().depthAttachment.texture,nvrhi::TextureSlice());
    commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(temporal ? temporal_surface_ : surface_).setFramebuffer(target)
        .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width_),float(height_))))
        .addBindingSet(binding_).addBindingSet(lighting).addBindingSet(shadows));
    commands->draw(nvrhi::DrawArguments().setVertexCount(3));
}
// Every pipeline the passes above make on first use, for targets of these formats (Renderer::warm_pipelines).
void WaterRenderer::warm(nvrhi::IFramebuffer* scene,nvrhi::IFramebuffer* temporal,nvrhi::IBindingLayout* lighting,nvrhi::IBindingLayout* shadows) {
    pipelines(scene,lighting,shadows);showing_pipeline(scene);
    temporal_pipeline(temporal);showing_pipeline(temporal);
}
}
