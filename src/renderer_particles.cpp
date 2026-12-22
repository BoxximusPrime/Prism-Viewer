#include "renderer.h"
#include "runtime_paths.h"
#include "particle_system.h"
#include <bit>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <unordered_map>

namespace prism {
using namespace DirectX;
namespace {
void check(bool ok,const char* message) {if(!ok)throw std::runtime_error(message);}
std::vector<char> shader_bytes(const char* name) {
    const auto path=std::filesystem::path(PRISM_TAA_SHADER_DIR)/name;
    std::ifstream file(path,std::ios::binary);
    check(bool(file),"Particle shader missing");
    return {std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
}
// Second Life's blend factors (PSYS_PART_BF_*) for the colour. Source alpha is the particle's coverage, which the
// shader writes to its second output.
nvrhi::BlendFactor factor(std::uint8_t value) {
    using B=world::ParticleSystem::Blend;
    switch(value) {
    case B::one: return nvrhi::BlendFactor::One;
    case B::zero: return nvrhi::BlendFactor::Zero;
    case B::dest_color: return nvrhi::BlendFactor::DstColor;
    case B::source_color: return nvrhi::BlendFactor::SrcColor;
    case B::one_minus_dest_color: return nvrhi::BlendFactor::InvDstColor;
    case B::one_minus_source_color: return nvrhi::BlendFactor::InvSrcColor;
    case B::source_alpha: return nvrhi::BlendFactor::Src1Alpha;
    default: return nvrhi::BlendFactor::InvSrc1Alpha;
    }
}
// A binding unused for this many frames is let go, and with it the texture it holds.
constexpr std::uint64_t binding_frames=120;
// Mirrors shaders/particles.hlsl's ParticleView.
struct ParticleView {XMFLOAT4X4 clip;XMFLOAT2 list_scale;std::uint32_t scale_color=0;float eye_height=0;};
static_assert(sizeof(ParticleView)==80);
}

struct Renderer::Particles {
    nvrhi::ShaderHandle vertex,pixel,depth_pixel;
    // Photo mode's lens: the particles' depth, written where they cover the pixel (particles_depth_ps).
    nvrhi::FramebufferInfo depth_target;
    nvrhi::GraphicsPipelineHandle depth_pipeline;
    nvrhi::InputLayoutHandle input;
    nvrhi::BindingLayoutHandle layout,lists_layout;
    nvrhi::SamplerHandle sampler;
    nvrhi::FramebufferInfo target; // what the pipelines were made for: the scene target, or the resolved image
    std::map<std::uint16_t,nvrhi::GraphicsPipelineHandle> pipelines; // by blend source and destination
    struct Binding {nvrhi::BindingSetHandle set;std::uint64_t used=0;};
    std::unordered_map<std::uint64_t,Binding> bindings; // by texture handle
    // Exact transparency's lists as last bound, or an empty one-pixel list without them.
    nvrhi::TextureHandle no_heads;
    nvrhi::BufferHandle no_nodes;
    nvrhi::BindingSetHandle lists;
    const void* bound_heads=nullptr;const void* bound_nodes=nullptr;
    nvrhi::BufferHandle vertices;
    std::size_t capacity=0;
    std::uint64_t frame=0;
};

void Renderer::draw_particles(nvrhi::ICommandList* commands,nvrhi::IBindingSet* lighting,const XMMATRIX& clip,nvrhi::IFramebuffer* target,
                              unsigned width,unsigned height,float eye_height,nvrhi::ITexture* heads,nvrhi::IBuffer* nodes,nvrhi::IFramebuffer* depth_target) {
    if(particles_.vertices.empty() || particles_.runs.empty() || !lighting || !target)return;
    if(!particle_state_) {
        auto state=std::make_shared<Particles>();
        const auto vs=shader_bytes("particles_vs.dxil"),ps=shader_bytes("particles_ps.dxil");
        state->vertex=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Vertex),vs.data(),vs.size());
        state->pixel=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),ps.data(),ps.size());
        const auto depth_ps=shader_bytes("particles_depth_ps.dxil");
        state->depth_pixel=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),depth_ps.data(),depth_ps.size());
        check(state->vertex && state->pixel && state->depth_pixel,"Particle shader creation failed");
        const auto stride=std::uint32_t(sizeof(ParticleVertex));
        const nvrhi::VertexAttributeDesc attributes[]{
            nvrhi::VertexAttributeDesc().setName("POSITION").setFormat(nvrhi::Format::RGB32_FLOAT).setOffset(offsetof(ParticleVertex,position)).setElementStride(stride),
            nvrhi::VertexAttributeDesc().setName("TEXCOORD").setFormat(nvrhi::Format::RG32_FLOAT).setOffset(offsetof(ParticleVertex,uv)).setElementStride(stride),
            nvrhi::VertexAttributeDesc().setName("COLOR").setFormat(nvrhi::Format::RGBA8_UNORM).setOffset(offsetof(ParticleVertex,color)).setElementStride(stride),
            nvrhi::VertexAttributeDesc().setName("GLOW").setFormat(nvrhi::Format::R32_FLOAT).setOffset(offsetof(ParticleVertex,glow)).setElementStride(stride),
            nvrhi::VertexAttributeDesc().setName("FLAGS").setFormat(nvrhi::Format::R32_UINT).setOffset(offsetof(ParticleVertex,flags)).setElementStride(stride)};
        state->input=device_->createInputLayout(attributes,5,state->vertex);
        state->layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::All).setRegisterSpace(10)
            .addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(ParticleView))).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0))
            .addItem(nvrhi::BindingLayoutItem::Sampler(0)));
        state->lists_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel).setRegisterSpace(11)
            .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1)));
        state->sampler=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Clamp).setAllFilters(true));
        state->no_heads=device_->createTexture(nvrhi::TextureDesc().setWidth(1).setHeight(1).setFormat(nvrhi::Format::R32_UINT)
            .setDebugName("particles without transparency lists").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        state->no_nodes=device_->createBuffer(nvrhi::BufferDesc().setByteSize(24).setStructStride(24)
            .setDebugName("particles without transparency fragments").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        check(state->input && state->layout && state->lists_layout && state->sampler && state->no_heads && state->no_nodes,"Particle resources unavailable");
        const std::uint32_t empty=0;commands->writeTexture(state->no_heads,0,0,&empty,sizeof(empty));
        particle_state_=std::move(state);
    }
    auto& state=*particle_state_;
    ++state.frame;
    if(!heads || !nodes) {heads=state.no_heads;nodes=state.no_nodes;}
    if(!state.lists || state.bound_heads!=heads || state.bound_nodes!=nodes) {
        // The set holds the lists it was made with, so a pool made since cannot reuse their address.
        state.lists=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,heads))
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,nodes)),state.lists_layout);
        check(bool(state.lists),"Particle transparency binding unavailable");
        state.bound_heads=heads;state.bound_nodes=nodes;
    }
    if(target->getFramebufferInfo()!=state.target) {state.pipelines.clear();state.target=target->getFramebufferInfo();}
    const auto pipeline=[&](std::uint8_t source,std::uint8_t dest)->nvrhi::IGraphicsPipeline* {
        auto& slot=state.pipelines[std::uint16_t(source<<8 | dest)];
        if(!slot) {
            // Tested against the opaque depth, never written. The target's alpha is glow: each particle lays its
            // own over what is there by its coverage, or adds it where the blend adds.
            nvrhi::RenderState render;render.rasterState.setCullNone().enableDepthClip();
            render.depthStencilState.enableDepthTest().disableDepthWrite().setDepthFunc(nvrhi::ComparisonFunc::LessOrEqual);
            const bool adds=dest==world::ParticleSystem::one;
            render.blendState.targets[0].enableBlend().setSrcBlend(factor(source)).setDestBlend(factor(dest))
                .setSrcBlendAlpha(nvrhi::BlendFactor::One).setDestBlendAlpha(adds ? nvrhi::BlendFactor::One : nvrhi::BlendFactor::InvSrc1Alpha);
            slot=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setInputLayout(state.input).setVertexShader(state.vertex)
                .setPixelShader(state.pixel).setRenderState(render).addBindingLayout(state.layout).addBindingLayout(lighting_layout_)
                .addBindingLayout(state.lists_layout),state.target);
            check(bool(slot),"Particle pipeline unavailable");
        }
        return slot;
    };
    const auto binding=[&](std::uint64_t handle)->nvrhi::IBindingSet* {
        if(handle==no_texture || !texture_ready(handle))return nullptr;
        auto& slot=state.bindings[handle];
        if(!slot.set) {
            auto* texture=textures_[std::uint32_t(handle)].texture->texture.Get();
            const auto format=texture->getDesc().format==nvrhi::Format::BC7_UNORM ? nvrhi::Format::BC7_UNORM_SRGB :
                texture->getDesc().format==nvrhi::Format::BC1_UNORM ? nvrhi::Format::BC1_UNORM_SRGB :
                texture->getDesc().format==nvrhi::Format::RGBA16_FLOAT ? nvrhi::Format::RGBA16_FLOAT : nvrhi::Format::SRGBA8_UNORM;
            slot.set=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(ParticleView)))
                .addItem(nvrhi::BindingSetItem::Texture_SRV(0,texture,format)).addItem(nvrhi::BindingSetItem::Sampler(0,state.sampler)),state.layout);
            check(bool(slot.set),"Particle binding creation failed");
        }
        slot.used=state.frame;
        return slot.set;
    };
    const auto bytes=particles_.vertices.size()*sizeof(ParticleVertex);
    if(bytes>state.capacity) {
        state.capacity=std::max<std::size_t>(256*1024,std::bit_ceil(bytes));
        state.vertices=device_->createBuffer(nvrhi::BufferDesc().setByteSize(state.capacity).setIsVertexBuffer(true)
            .setInitialState(nvrhi::ResourceStates::VertexBuffer).setKeepInitialState(true).setDebugName("particles"));
        check(bool(state.vertices),"Particle buffer unavailable");
    }
    commands->writeBuffer(state.vertices,particles_.vertices.data(),bytes);
    ParticleView view;XMStoreFloat4x4(&view.clip,clip);view.eye_height=eye_height;
    // The lists are the scene's size, smaller than the resolved image under resolution scaling.
    const auto& lists=heads->getDesc();
    view.list_scale={float(lists.width)/float(width),float(lists.height)/float(height)};
    for(const auto& run:particles_.runs) {
        if(!run.count)continue;
        auto* set=binding(run.texture);
        if(!set)continue;
        commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(pipeline(run.blend_source,run.blend_dest)).setFramebuffer(target)
            .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width),float(height))))
            .addBindingSet(set).addBindingSet(lighting).addBindingSet(state.lists)
            .addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(state.vertices).setSlot(0).setOffset(0)));
        // Where the source factor is not the coverage, the dimming has to be in the colour itself.
        view.scale_color=run.blend_source!=world::ParticleSystem::Blend::source_alpha;
        commands->setPushConstants(&view,sizeof(view));
        commands->draw(nvrhi::DrawArguments().setVertexCount(run.count).setStartVertexLocation(run.first));
    }
    // Once all are drawn, so that none hides another's colour.
    if(depth_target) {
        if(!state.depth_pipeline || depth_target->getFramebufferInfo()!=state.depth_target) {
            nvrhi::RenderState render;render.rasterState.setCullNone().enableDepthClip();
            render.depthStencilState.enableDepthTest().enableDepthWrite().setDepthFunc(nvrhi::ComparisonFunc::LessOrEqual);
            state.depth_target=depth_target->getFramebufferInfo();
            state.depth_pipeline=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setInputLayout(state.input).setVertexShader(state.vertex)
                .setPixelShader(state.depth_pixel).setRenderState(render).addBindingLayout(state.layout).addBindingLayout(lighting_layout_)
                .addBindingLayout(state.lists_layout),state.depth_target);
            check(bool(state.depth_pipeline),"Particle depth pipeline unavailable");
        }
        for(const auto& run:particles_.runs) {
            if(!run.count)continue;
            auto* set=binding(run.texture);
            if(!set)continue;
            commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(state.depth_pipeline).setFramebuffer(depth_target)
                .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width),float(height))))
                .addBindingSet(set).addBindingSet(lighting).addBindingSet(state.lists)
                .addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(state.vertices).setSlot(0).setOffset(0)));
            view.scale_color=0;
            commands->setPushConstants(&view,sizeof(view));
            commands->draw(nvrhi::DrawArguments().setVertexCount(run.count).setStartVertexLocation(run.first));
        }
    }
    std::erase_if(state.bindings,[&](const auto& item){return state.frame-item.second.used>binding_frames;});
}

}
