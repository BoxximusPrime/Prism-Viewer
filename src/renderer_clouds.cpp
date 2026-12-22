// Clouds (shaders/clouds.hlsl; doc/environment-settings.md, "Status of the clouds"): the volumetric
// layer's march and its resolve over time before the blended faces, and laying the frame's clouds, flat or
// volumetric, over the scene after the water surface.
#include "renderer.h"
#include "runtime_paths.h"
#include "cloud_field.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace prism {
using namespace DirectX;
namespace {
void cloud_check(bool ok,const char* message) {if(!ok)throw std::runtime_error(message);}
std::vector<char> cloud_shader(const char* name) {
    std::ifstream input((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("clouds_")+name+".dxil")),std::ios::binary);
    std::vector<char> bytes(std::istreambuf_iterator<char>{input},{});
    cloud_check(!bytes.empty(),"Cloud shader unavailable");
    return bytes;
}
// The clouds' target (a fraction of the screen's width and height); one pixel of each `square` x `square`
// of it is marched a frame, in turn, and the rest carried over from the last frame; steps along the view and
// toward the light. High marched every pixel until 2026-12-03: 1.5 to 2.5 ms under a near-overcast deck at
// 3440 x 1369, where nearly every step is lit (agent switch debug.cloud_high_quarter set to false).
struct CloudQualityLevel {unsigned divisor,square,steps,light_steps;};
constexpr CloudQualityLevel cloud_quality_levels[]{{4,2,32,4},{2,2,64,5},{2,2,96,6}};
constexpr unsigned cloud_noise_size=64,cloud_noise_mips=7,cloud_weather_size=256;
constexpr float cloud_far=300000; // metres the volumetric layer fades out by
// Last frame's clouds are dropped when the eye has jumped further than this (a teleport, a region change).
constexpr float cloud_history_jump=500;
// A sky texture viewed as data (linear), whatever it is stored as.
nvrhi::Format sampled_format_data(const nvrhi::ITexture* texture) {
    const auto format=texture->getDesc().format;
    if(format==nvrhi::Format::SRGBA8_UNORM)return nvrhi::Format::RGBA8_UNORM;
    if(format==nvrhi::Format::BC7_UNORM_SRGB)return nvrhi::Format::BC7_UNORM;
    if(format==nvrhi::Format::BC1_UNORM_SRGB)return nvrhi::Format::BC1_UNORM;
    return format;
}
float wrapped_difference(float a,float b) {return a-b-16*std::round((a-b)/16);}
}

struct Renderer::Clouds {
    struct Constants {
        XMFLOAT4X4 inverse_clip,previous_clip;
        XMFLOAT4 layer,eye,density1,density2,color,march,target,tuning,tuning2,tuning3,temporal,turn[3];
    };
    nvrhi::BindingLayoutHandle layout;
    nvrhi::GraphicsPipelineHandle march,resolve,composite,eye_light;
    nvrhi::FramebufferHandle eye_light_framebuffer; // Renderer::cloud_eye_light_
    nvrhi::BufferHandle constants;
    nvrhi::SamplerHandle wrap,clamp;
    nvrhi::TextureHandle noise,weather;
    // This frame's marched pixels (light and transmittance, distance), and the clouds' target over two
    // frames: the one written this frame and the last.
    nvrhi::TextureHandle marched,marched_distance;
    std::array<nvrhi::TextureHandle,2> result,result_distance;
    nvrhi::FramebufferHandle marched_framebuffer,scene_framebuffer;
    std::array<nvrhi::FramebufferHandle,2> result_framebuffer;
    unsigned divisor=0,square=1,width=0,height=0,marched_width=0,marched_height=0,sequence=0,current=0;
    bool uploaded=false;
    // What last frame's clouds were drawn with, to carry them over.
    struct Previous {XMFLOAT4X4 view_projection;XMFLOAT3 eye;std::array<float,2> density;float period=0;std::array<double,2> origin{};CloudQuality quality{};bool valid=false;} previous;
    // This frame's: what is drawn, the constants, and the cloud textures that have arrived.
    CloudMode mode=CloudMode::off;
    Constants values{};
    nvrhi::ITexture* texture=nullptr,*next=nullptr;
};

void Renderer::make_clouds() {
    auto state=std::make_shared<Clouds>();
    const auto shader=[&](const char* name,nvrhi::ShaderType type) {
        const auto bytes=cloud_shader(name);
        auto result=device_->createShader(nvrhi::ShaderDesc().setShaderType(type),bytes.data(),bytes.size());
        cloud_check(bool(result),"Cloud shader creation failed");
        return result;
    };
    using Item=nvrhi::BindingLayoutItem;
    auto layout=nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::All).setRegisterSpace(11).addItem(Item::VolatileConstantBuffer(0));
    for(unsigned i=0;i<8;++i)layout.addItem(Item::Texture_SRV(i));
    layout.addItem(Item::StructuredBuffer_SRV(8)); // the exposure in force (clouds.hlsl, cloud_white)
    state->layout=device_->createBindingLayout(layout.addItem(Item::Sampler(0)).addItem(Item::Sampler(1)));
    state->constants=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(Clouds::Constants)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(16).setDebugName("cloud constants"));
    state->wrap=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Wrap).setAllFilters(true));
    state->clamp=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Clamp).setAllFilters(true));
    state->noise=device_->createTexture(nvrhi::TextureDesc().setDimension(nvrhi::TextureDimension::Texture3D).setWidth(cloud_noise_size)
        .setHeight(cloud_noise_size).setDepth(cloud_noise_size).setMipLevels(cloud_noise_mips).setFormat(nvrhi::Format::RGBA8_UNORM).setDebugName("cloud noise")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    unsigned levels=0;for(unsigned s=cloud_weather_size;s>=1;s/=2) {++levels;if(s==1)break;}
    state->weather=device_->createTexture(nvrhi::TextureDesc().setWidth(cloud_weather_size).setHeight(cloud_weather_size).setMipLevels(levels)
        .setFormat(nvrhi::Format::RGBA8_UNORM).setDebugName("cloud stand-in texture").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    const auto vertex=shader("vs",nvrhi::ShaderType::Vertex);
    nvrhi::RenderState render;render.rasterState.setCullNone();render.depthStencilState.disableDepthTest().disableDepthWrite();
    // scene x alpha + rgb; the scene target's alpha holds glow, which clouds leave alone.
    auto composite=render;
    composite.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::One).setDestBlend(nvrhi::BlendFactor::SrcAlpha)
        .setColorWriteMask(nvrhi::ColorMask::Red|nvrhi::ColorMask::Green|nvrhi::ColorMask::Blue);
    state->scene_framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_));
    state->composite=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(vertex).setPixelShader(shader("composite_ps",nvrhi::ShaderType::Pixel))
        .setRenderState(composite).addBindingLayout(state->layout).addBindingLayout(lighting_layout_),state->scene_framebuffer->getFramebufferInfo());
    // The targets' sizes follow the quality (below); the pipelines only need their formats.
    const auto targets=nvrhi::FramebufferInfo().addColorFormat(nvrhi::Format::RGBA16_FLOAT).addColorFormat(nvrhi::Format::R32_FLOAT);
    state->march=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(vertex).setPixelShader(shader("march_ps",nvrhi::ShaderType::Pixel))
        .setRenderState(render).addBindingLayout(state->layout).addBindingLayout(lighting_layout_),targets);
    state->resolve=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(vertex).setPixelShader(shader("resolve_ps",nvrhi::ShaderType::Pixel))
        .setRenderState(render).addBindingLayout(state->layout).addBindingLayout(lighting_layout_),targets);
    state->eye_light_framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(cloud_eye_light_));
    state->eye_light=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(vertex).setPixelShader(shader("eye_light_ps",nvrhi::ShaderType::Pixel))
        .setRenderState(render).addBindingLayout(state->layout).addBindingLayout(lighting_layout_),state->eye_light_framebuffer->getFramebufferInfo());
    cloud_check(state->layout && state->constants && state->wrap && state->clamp && state->noise && state->weather && state->scene_framebuffer &&
                state->composite && state->march && state->resolve && state->eye_light,"Cloud resources unavailable");
    clouds_=std::move(state);
}

CloudMode Renderer::prepare_clouds(const FrameLighting* lighting,const Camera& camera,const XMMATRIX& relative_view_projection,const XMMATRIX& projection,bool) {
    const CloudFrame frame=lighting && lighting->environment.atmosphere.enabled ? lighting->clouds : CloudFrame{};
    // Under the water the surface shows nothing of the sky above it (water.hlsl); no clouds either.
    const bool underwater=lighting && lighting->water_height && camera.position.y<*lighting->water_height;
    if(frame.mode==CloudMode::off || underwater) {if(clouds_) {clouds_->mode=CloudMode::off;clouds_->previous.valid=false;}return CloudMode::off;}
    if(!clouds_)make_clouds();
    auto& c=*clouds_;
    if(c.mode==CloudMode::off)c.previous.valid=false;
    c.mode=frame.mode;
    auto level=cloud_quality_levels[std::min(unsigned(frame.quality),2u)];
    if(frame.quality==CloudQuality::high && !cloud_high_quarter_)level.square=1;
    if(frame.mode==CloudMode::volumetric && (c.divisor!=level.divisor || c.square!=level.square || !c.marched)) {
        c.divisor=level.divisor;c.square=level.square;
        c.width=(scene_width_+c.divisor-1)/c.divisor;c.height=(scene_height_+c.divisor-1)/c.divisor;
        c.marched_width=(c.width+c.square-1)/c.square;c.marched_height=(c.height+c.square-1)/c.square;
        const auto target=[&](unsigned w,unsigned h,nvrhi::Format format,const char* name) {
            return device_->createTexture(nvrhi::TextureDesc().setWidth(w).setHeight(h).setFormat(format).setIsRenderTarget(true)
                .setDebugName(name).enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        };
        c.marched=target(c.marched_width,c.marched_height,nvrhi::Format::RGBA16_FLOAT,"cloud march");
        c.marched_distance=target(c.marched_width,c.marched_height,nvrhi::Format::R32_FLOAT,"cloud march distance");
        c.marched_framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(c.marched).addColorAttachment(c.marched_distance));
        for(unsigned i=0;i<2;++i) {
            c.result[i]=target(c.width,c.height,nvrhi::Format::RGBA16_FLOAT,"clouds");
            c.result_distance[i]=target(c.width,c.height,nvrhi::Format::R32_FLOAT,"cloud distance");
            c.result_framebuffer[i]=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(c.result[i]).addColorAttachment(c.result_distance[i]));
            cloud_check(c.result[i] && c.result_distance[i] && c.result_framebuffer[i],"Cloud targets unavailable");
        }
        cloud_check(c.marched && c.marched_distance && c.marched_framebuffer,"Cloud march targets unavailable");
        c.previous.valid=false;
    }
    const auto texture=[&](std::uint64_t handle)->nvrhi::ITexture* {
        return handle!=no_texture && texture_ready(handle) ? textures_[std::uint32_t(handle)].texture->texture.Get() : nullptr;
    };
    c.texture=texture(frame.texture);c.next=texture(frame.next);
    if(!c.texture)c.texture=c.next;
    if(!c.next)c.next=c.texture;
    cloud_texture_source_=c.texture ? "asset" : "stand-in";
    auto& v=c.values;
    XMStoreFloat4x4(&v.inverse_clip,XMMatrixInverse(nullptr,relative_view_projection));
    const auto& t=frame.tuning;
    // Noise tiles per repeat of the cloud texture: eight billows to a tile, each about a ninety-sixth of a
    // repeat between 300 m and 3 km; a whole number of tiles in sixteen repeats so the pattern wraps.
    const float period=std::max(frame.period,1.f),billow=std::clamp(period/96,300.f,3000.f);
    const float tiles=std::max(1.f/16,std::round(16*period/(8*billow))/16);
    const auto eye=cloud_pattern_position(frame,camera.position.x,camera.position.z);
    v.layer={frame.base-camera.position.y,frame.top-camera.position.y,1/period,cloud_far};
    // The march's noise moves each frame; the resolve averages it away.
    const unsigned sequence=c.sequence++;
    v.eye={eye[0],eye[1],tiles,float(sequence%64)};
    // The noise's cube lies turned 30 degrees about a level axis 21 degrees off the grid's. Laid level, every tile of the
    // layer was the same slab of it, in straight rows to the horizon; turned, the layer cuts it aslant and the next tile
    // is another part of it. The level columns are rounded to whole tiles in sixteen repeats, so the pattern still wraps.
    constexpr float turn[3][3]{{.9828f,.1792f,.0448f},{-.1792f,.8660f,.4668f},{.0448f,-.4668f,.8832f}};
    for(unsigned i=0;i<3;++i)v.turn[i]={std::round(16*tiles*turn[i][0])/16,tiles*turn[i][1],std::round(16*tiles*turn[i][2])/16,0};
    v.density1={frame.density1[0],frame.density1[1],frame.density1[2],frame.scale};
    v.density2={frame.density2[0],frame.density2[1],frame.density2[2],frame.variance};
    v.color={frame.color[0],frame.color[1],frame.color[2],frame.cover};
    v.march={c.next==c.texture ? 0.f : frame.blend,float(level.steps),float(level.light_steps),frame.mode==CloudMode::volumetric ? 2.f : 1.f};
    v.target={float(c.width),float(c.height),float(scene_width_),float(scene_height_)};
    v.tuning={t.density,t.detail,t.sunlight,t.ambient};
    // Radians one pixel of the clouds' target spans, from the projection's vertical scale.
    v.tuning2={t.silver,t.shadow,t.haze,2/(XMVectorGetY(projection.r[1])*float(std::max(c.height,1u)))};
    v.tuning3={t.highlights,t.moonlight,t.billows,0};
    if(frame.mode!=CloudMode::volumetric)v.target.x=v.target.y=1;
    // Last frame's clouds, carried to where they are now: this frame's eye-relative position, moved by the eye's
    // step since then and back by the clouds' drift (the scroll moves the pattern by minus the change in
    // cloud_pos_density1 times the pattern's size), then through last frame's eye-relative projection.
    auto& p=c.previous;
    const XMFLOAT3 step{camera.position.x-p.eye.x,camera.position.y-p.eye.y,camera.position.z-p.eye.z};
    // A day cycle between skies of different cloud_scale changes the pattern's size a little every frame, which moves it
    // by less than a metre a frame; only a quicker change (an environment fading in) starts the clouds afresh.
    const bool carried=p.valid && frame.mode==CloudMode::volumetric && p.quality==frame.quality && std::abs(p.period-frame.period)<=2e-5f*frame.period && p.origin==frame.origin &&
        step.x*step.x+step.y*step.y+step.z*step.z<cloud_history_jump*cloud_history_jump;
    const float drift_x=wrapped_difference(frame.density1[0],p.density[0])*period,drift_z=wrapped_difference(frame.density1[1],p.density[1])*period;
    XMStoreFloat4x4(&v.previous_clip,XMMatrixTranslation(step.x+drift_x,step.y,step.z+drift_z)*XMLoadFloat4x4(&p.view_projection));
    v.temporal={float(c.square),float(sequence%4),carried ? 1.f : 0.f,0};
    XMStoreFloat4x4(&p.view_projection,relative_view_projection);
    p.eye=camera.position;p.density={frame.density1[0],frame.density1[1]};p.period=frame.period;p.origin=frame.origin;p.quality=frame.quality;
    p.valid=frame.mode==CloudMode::volumetric;
    return frame.mode;
}

void Renderer::march_clouds(nvrhi::ICommandList* commands,nvrhi::IBindingSet* lighting) {
    auto& c=*clouds_;
    if(!c.uploaded) {
        auto noise=clouds::shape_noise(cloud_noise_size);
        for(unsigned level=0,size=cloud_noise_size;level<cloud_noise_mips;++level,size/=2) {
            if(level)noise=clouds::half_volume(noise,size*2);
            commands->writeTexture(c.noise,0,level,noise.data(),size*4,std::size_t(size)*size*4);
        }
        const auto weather=clouds::stand_in_weather(cloud_weather_size);
        for(unsigned i=0;i<weather.size();++i)commands->writeTexture(c.weather,0,i,weather[i].data(),std::max(1u,cloud_weather_size>>i)*4);
        c.uploaded=true;
    }
    if(c.mode!=CloudMode::volumetric)return;
    commands->writeBuffer(c.constants,&c.values,sizeof(c.values));
    const auto weather=[&](unsigned slot,nvrhi::ITexture* image) {
        return image ? nvrhi::BindingSetItem::Texture_SRV(slot,image,sampled_format_data(image)) : nvrhi::BindingSetItem::Texture_SRV(slot,c.weather);
    };
    const auto pass=[&](nvrhi::IGraphicsPipeline* pipeline,nvrhi::IFramebuffer* target,unsigned w,unsigned h,nvrhi::ITexture* depth,
                        nvrhi::ITexture* t4,nvrhi::ITexture* t5,nvrhi::ITexture* t6,nvrhi::ITexture* t7) {
        const auto binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,c.constants))
            .addItem(weather(0,c.texture)).addItem(weather(1,c.next)).addItem(nvrhi::BindingSetItem::Texture_SRV(2,c.noise))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(3,depth)).addItem(nvrhi::BindingSetItem::Texture_SRV(4,t4)).addItem(nvrhi::BindingSetItem::Texture_SRV(5,t5))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(6,t6)).addItem(nvrhi::BindingSetItem::Texture_SRV(7,t7))
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(8,exposure_value_)).addItem(nvrhi::BindingSetItem::Sampler(0,c.wrap)).addItem(nvrhi::BindingSetItem::Sampler(1,c.clamp)),c.layout);
        cloud_check(bool(binding),"Cloud binding unavailable");
        commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(pipeline).setFramebuffer(target)
            .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(w),float(h))))
            .addBindingSet(binding).addBindingSet(lighting));
        commands->draw(nvrhi::DrawArguments().setVertexCount(3));
    };
    nvrhi::ITexture* white=white_texture_.Get();
    // This frame's pixels, from the opaque faces' depth; then the clouds' target from them and the last frame's.
    pass(c.march,c.marched_framebuffer,c.marched_width,c.marched_height,depth_.Get(),white,white,white,white);
    const unsigned last=c.current;c.current^=1;
    pass(c.resolve,c.result_framebuffer[c.current],c.width,c.height,white,c.marched.Get(),c.marched_distance.Get(),c.result[last].Get(),c.result_distance[last].Get());
    // The light the layer leaves the eye, for the next frame's volumetric fog.
    pass(c.eye_light,c.eye_light_framebuffer,1,1,white,white,white,white,white);cloud_eye_light_written_=true;
}

void Renderer::composite_clouds(nvrhi::ICommandList* commands,nvrhi::IBindingSet* lighting) {
    auto& c=*clouds_;
    if(c.mode==CloudMode::off)return;
    commands->writeBuffer(c.constants,&c.values,sizeof(c.values));
    const bool volumetric=c.mode==CloudMode::volumetric;
    nvrhi::ITexture* white=white_texture_.Get();
    const auto weather=[&](unsigned slot,nvrhi::ITexture* image) {
        return image ? nvrhi::BindingSetItem::Texture_SRV(slot,image,sampled_format_data(image)) : nvrhi::BindingSetItem::Texture_SRV(slot,c.weather);
    };
    const auto binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,c.constants))
        .addItem(weather(0,c.texture)).addItem(weather(1,c.next)).addItem(nvrhi::BindingSetItem::Texture_SRV(2,c.noise))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(3,depth_)).addItem(nvrhi::BindingSetItem::Texture_SRV(4,volumetric ? c.result[c.current].Get() : white))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(5,white)).addItem(nvrhi::BindingSetItem::Texture_SRV(6,white)).addItem(nvrhi::BindingSetItem::Texture_SRV(7,white))
        .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(8,exposure_value_)).addItem(nvrhi::BindingSetItem::Sampler(0,c.wrap)).addItem(nvrhi::BindingSetItem::Sampler(1,c.clamp)),c.layout);
    cloud_check(bool(binding),"Cloud composite binding unavailable");
    commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(c.composite).setFramebuffer(c.scene_framebuffer)
        .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(scene_width_),float(scene_height_))))
        .addBindingSet(binding).addBindingSet(lighting));
    commands->draw(nvrhi::DrawArguments().setVertexCount(3));
}
}
