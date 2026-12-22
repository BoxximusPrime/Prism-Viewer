// What RLV draws over the picture (doc/rlv.md, shaders/rlv_vision.hlsl): vision spheres and the overlay, from a frame's
// VisionFrame. Nothing here exists until a frame has one of them, and it goes again a while after the last.
#include "renderer.h"
#include "runtime_paths.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace prism {
using namespace DirectX;
namespace {
void check(bool ok,const char* message) {if(!ok)throw std::runtime_error(message);}
nvrhi::ShaderHandle load(nvrhi::IDevice* device,const char* name,nvrhi::ShaderType type) {
    std::ifstream file(std::filesystem::path(PRISM_TAA_SHADER_DIR)/name,std::ios::binary);check(bool(file),"RLV shader missing");
    const std::vector<char> bytes{std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
    auto shader=device->createShader(nvrhi::ShaderDesc().setShaderType(type),bytes.data(),bytes.size());
    check(bool(shader),"RLV shader creation failed");return shader;
}
// The picture as it is displayed, not converted to linear light: how scripts mean their colours and strengths.
constexpr auto displayed=nvrhi::Format::RGBA8_UNORM;
constexpr unsigned kept_frames=600; // without a sphere or an overlay before what draws them goes
// Mirrors shaders/rlv_vision.hlsl's Vision.
struct SphereConstants {XMFLOAT3 centre;std::uint32_t mode;float nearest,farthest,value_near,value_far;std::array<float,4> param;std::uint32_t extend,shells,unused[2];};
struct VisionConstants {
    XMFLOAT4X4 inverse;XMFLOAT2 size,depth_size,jitter;std::uint32_t count,smooth,axis[2],lists,hdr;
    std::array<SphereConstants,VisionFrame::max_spheres> spheres;
};
static_assert(sizeof(SphereConstants)==64 && sizeof(VisionConstants)==112+64*VisionFrame::max_spheres);
struct OverlayConstants {float tint[4];float view[2];};
bool reads_neighbours(VisionSphere::Mode mode) {return mode!=VisionSphere::Mode::blend;}
}

struct Renderer::Vision {
    unsigned unused=0; // frames since the last sphere or overlay
    nvrhi::ShaderHandle vertex;
    nvrhi::SamplerHandle sampler;
    nvrhi::BindingLayoutHandle layout,overlay_layout;
    nvrhi::GraphicsPipelineHandle pipeline,overlay_pipeline;
    nvrhi::BufferHandle constants,no_nodes;
    nvrhi::TextureHandle no_heads,copy; // the picture as the effects before left it
    // By what it is drawn into: the interface's scene, or the swap chain's buffers without an interface.
    std::vector<std::pair<nvrhi::ITexture*,nvrhi::FramebufferHandle>> targets;
    nvrhi::BindingSetHandle binding;
    nvrhi::ITexture* bound_heads=nullptr;nvrhi::IBuffer* bound_nodes=nullptr;nvrhi::ITexture* bound_depth=nullptr;
    struct Layer {nvrhi::ITexture* texture=nullptr;nvrhi::BindingSetHandle set;bool used=false;};
    std::vector<Layer> layers;
    // Surfaces with the one texture in place of their own (blank_face), by the surface they stand for.
    struct Blank {std::weak_ptr<const material::BoundSurface> owner;material::BoundSurface source;std::shared_ptr<const material::BoundSurface> surface;std::uint64_t texture=no_texture;};
    std::unordered_map<const material::BoundSurface*,Blank> blanks;
    std::size_t blanks_swept=1024;
    FaceMaterial blank;
    nvrhi::IFramebuffer* target(nvrhi::IDevice* device,nvrhi::ITexture* texture) {
        for(const auto& [known,framebuffer]:targets)if(known==texture)return framebuffer;
        targets.emplace_back(texture,device->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(nvrhi::FramebufferAttachment().setTexture(texture).setFormat(displayed))));
        check(bool(targets.back().second),"RLV target unavailable");return targets.back().second;
    }
};

Renderer::Vision& Renderer::vision_state() {
    if(!vision_) {
        vision_=std::make_shared<Vision>();
        vision_->vertex=load(device_,"rlv_vision_vs.dxil",nvrhi::ShaderType::Vertex);
        vision_->sampler=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Clamp).setAllFilters(true));
        check(bool(vision_->sampler),"RLV sampler unavailable");
    }
    vision_->unused=0;return *vision_;
}
void Renderer::age_vision() {if(vision_ && ++vision_->unused>kept_frames)vision_.reset();}

// The base map, a PBR one too, gives way; its placing on the face, the face's colour and every other map stay. Alpha is the
// new texture's: what was cut out by the old one is whole. Until the new one is there it is plain white.
const FaceMaterial& Renderer::blank_face(const FaceMaterial& face) {
    if(face.terrain || face.impostor || (face.surface && face.surface->model==material::SurfaceModel::terrain))return face;
    auto& state=vision_state();
    const auto texture=texture_ready(vision_frame_.blank_texture) ? vision_frame_.blank_texture : no_texture;
    state.blank=face;
    if(!face.surface) {state.blank.texture=texture;return state.blank;}
    auto& entry=state.blanks[face.surface.get()];
    if(!entry.surface || entry.texture!=texture || entry.owner.expired() || entry.source!=*face.surface) {
        auto surface=*face.surface;auto& base=surface.textures[0];
        base.handle=texture;base.present=texture!=no_texture;
        if(surface.alpha==material::SurfaceAlpha::emissive)surface.alpha=material::SurfaceAlpha::opaque; // the old map's alpha was its light
        surface.hair=false;
        entry={face.surface,*face.surface,std::make_shared<const material::BoundSurface>(std::move(surface)),texture};
    }
    state.blank.surface=entry.surface;
    if(state.blanks.size()>=state.blanks_swept) {
        std::erase_if(state.blanks,[](const auto& item) {return item.second.owner.expired();});
        state.blanks_swept=std::max<std::size_t>(1024,2*state.blanks.size());
    }
    return state.blank;
}

void Renderer::draw_vision(nvrhi::ICommandList* commands,nvrhi::ITexture* target,const VisionFrame& frame,const XMMATRIX& relative_view_projection,
                           const Camera& camera,const XMFLOAT2& jitter,bool smooth,nvrhi::ITexture* heads,nvrhi::IBuffer* nodes) {
    using Layout=nvrhi::BindingLayoutItem;using Set=nvrhi::BindingSetItem;
    auto& state=vision_state();
    auto* const framebuffer=state.target(device_,target);
    if(!state.pipeline) {
        state.layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::All).addItem(Layout::VolatileConstantBuffer(0))
            .addItem(Layout::Texture_SRV(0)).addItem(Layout::Texture_SRV(1)).addItem(Layout::Texture_SRV(2)).addItem(Layout::StructuredBuffer_SRV(3)).addItem(Layout::Sampler(0)));
        state.constants=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(VisionConstants)).setIsConstantBuffer(true)
            .setIsVolatile(true).setMaxVersions(64).setDebugName("RLV vision constants"));
        // Bound where exact transparency is off; its lists are then not read.
        state.no_heads=device_->createTexture(nvrhi::TextureDesc().setWidth(1).setHeight(1).setFormat(nvrhi::Format::R32_UINT)
            .setDebugName("RLV vision without transparency lists").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        state.no_nodes=device_->createBuffer(nvrhi::BufferDesc().setByteSize(20).setStructStride(20)
            .setDebugName("RLV vision without transparency fragments").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        nvrhi::RenderState render;render.rasterState.setCullNone();render.depthStencilState.disableDepthTest().disableDepthWrite();
        state.pipeline=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(state.vertex)
            .setPixelShader(load(device_,"rlv_vision_ps.dxil",nvrhi::ShaderType::Pixel)).setRenderState(render).addBindingLayout(state.layout),framebuffer->getFramebufferInfo());
        check(state.layout && state.constants && state.no_heads && state.no_nodes && state.pipeline,"RLV vision pipeline unavailable");
    }
    if(!state.copy) {
        state.copy=device_->createTexture(nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(nvrhi::Format::RGBA8_UNORM).setIsTypeless(true)
            .setDebugName("RLV vision scene").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        check(bool(state.copy),"RLV vision scene unavailable");
    }
    const bool lists=heads && nodes;
    if(!lists) {heads=state.no_heads;nodes=state.no_nodes;}
    if(!state.binding || state.bound_heads!=heads || state.bound_nodes!=nodes || state.bound_depth!=depth_.Get()) {
        state.binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(Set::ConstantBuffer(0,state.constants)).addItem(Set::Texture_SRV(0,state.copy,displayed))
            .addItem(Set::Texture_SRV(1,depth_)).addItem(Set::Texture_SRV(2,heads)).addItem(Set::StructuredBuffer_SRV(3,nodes)).addItem(Set::Sampler(0,state.sampler)),state.layout);
        check(bool(state.binding),"RLV vision binding unavailable");
        state.bound_heads=heads;state.bound_nodes=nodes;state.bound_depth=depth_;
    }
    VisionConstants constants{};
    XMStoreFloat4x4(&constants.inverse,XMMatrixInverse(nullptr,relative_view_projection));
    constants.size={float(width_),float(height_)};constants.depth_size={float(scene_width_),float(scene_height_)};constants.jitter=jitter;
    constants.smooth=smooth;constants.lists=lists;constants.hdr=bool(hdr_output_);
    const auto pass=[&](unsigned x,unsigned y) {
        constants.axis[0]=x;constants.axis[1]=y;
        commands->copyTexture(state.copy,nvrhi::TextureSlice(),target,nvrhi::TextureSlice());
        commands->writeBuffer(state.constants,&constants,sizeof(constants));
        commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(state.pipeline).setFramebuffer(framebuffer)
            .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width_),float(height_)))).addBindingSet(state.binding));
        commands->draw(nvrhi::DrawArguments().setVertexCount(3));
    };
    // Each works on what the one before left. Blends need only their own pixel, so they share the pass of the effect they
    // follow; one that reads its neighbours needs them finished and begins a new one.
    for(unsigned i=0;i<frame.sphere_count;) {
        const auto first=i;constants.count=0;
        do {
            const auto& from=frame.spheres[i++];auto& to=constants.spheres[constants.count++];
            to.centre=from.camera ? XMFLOAT3{} : XMFLOAT3{from.centre.x-camera.position.x,from.centre.y-camera.position.y,from.centre.z-camera.position.z};
            to.mode=std::uint32_t(from.mode);to.nearest=from.nearest;to.farthest=from.farthest;to.value_near=from.value_near;to.value_far=from.value_far;
            to.param=from.param;to.extend=from.extend;to.shells=from.shells;
        } while(i<frame.sphere_count && !reads_neighbours(frame.spheres[i].mode));
        if(frame.spheres[first].mode==VisionSphere::Mode::blur_variable) {
            // Across alone, then down with the blends that follow.
            const auto count=std::exchange(constants.count,1);pass(1,0);constants.count=count;pass(0,1);
        } else pass(0,0);
    }
}

void Renderer::draw_vision_overlays(nvrhi::ICommandList* commands,nvrhi::ITexture* target,const VisionFrame& frame) {
    using Layout=nvrhi::BindingLayoutItem;using Set=nvrhi::BindingSetItem;
    auto& state=vision_state();
    auto* const framebuffer=state.target(device_,target);
    if(!state.overlay_pipeline) {
        state.overlay_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::All)
            .addItem(Layout::Texture_SRV(0)).addItem(Layout::Sampler(0)).addItem(Layout::PushConstants(1,sizeof(OverlayConstants))));
        nvrhi::RenderState render;render.rasterState.setCullNone();render.depthStencilState.disableDepthTest().disableDepthWrite();
        // Its cover goes into alpha, which hides the light past white that HDR output adds.
        render.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::SrcAlpha).setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
            .setSrcBlendAlpha(nvrhi::BlendFactor::One).setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha);
        state.overlay_pipeline=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(state.vertex)
            .setPixelShader(load(device_,"rlv_overlay_ps.dxil",nvrhi::ShaderType::Pixel)).setRenderState(render).addBindingLayout(state.overlay_layout),framebuffer->getFramebufferInfo());
        check(state.overlay_layout && state.overlay_pipeline,"RLV overlay pipeline unavailable");
    }
    for(auto& layer:state.layers)layer.used=false;
    for(unsigned i=0;i<frame.overlay_count;++i) {
        const auto& overlay=frame.overlays[i];
        if(overlay.texture==no_texture || !texture_ready(overlay.texture))continue;
        auto* const texture=textures_[std::uint32_t(overlay.texture)].texture->texture.Get(); // another one after a step in its size
        auto layer=std::find_if(state.layers.begin(),state.layers.end(),[&](const auto& known) {return known.texture==texture;});
        if(layer==state.layers.end()) {
            const auto stored=texture->getDesc().format;
            const auto format=stored==nvrhi::Format::BC7_UNORM || stored==nvrhi::Format::BC1_UNORM || stored==nvrhi::Format::RGBA16_FLOAT ? stored : displayed;
            layer=state.layers.insert(state.layers.end(),{texture,device_->createBindingSet(nvrhi::BindingSetDesc().addItem(Set::Texture_SRV(0,texture,format))
                .addItem(Set::Sampler(0,state.sampler)).addItem(Set::PushConstants(1,sizeof(OverlayConstants))),state.overlay_layout)});
            check(bool(layer->set),"RLV overlay binding unavailable");
        }
        layer->used=true;
        const OverlayConstants constants{{overlay.tint[0],overlay.tint[1],overlay.tint[2],overlay.alpha},{float(width_),float(height_)}};
        commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(state.overlay_pipeline).setFramebuffer(framebuffer)
            .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width_),float(height_)))).addBindingSet(layer->set));
        commands->setPushConstants(&constants,sizeof(constants));
        commands->draw(nvrhi::DrawArguments().setVertexCount(3));
    }
    std::erase_if(state.layers,[](const auto& layer) {return !layer.used;}); // a set holds its texture
}
}
