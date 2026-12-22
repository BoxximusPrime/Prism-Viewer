#include "renderer.h"
#include "runtime_paths.h"
#include <iterator>
#include <stdexcept>

namespace prism {
namespace {
void require(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
std::vector<char> shader(const std::filesystem::path& path) {
    std::ifstream file(path,std::ios::binary);require(bool(file),"HUD shader missing");
    return {std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
}
}
nvrhi::FramebufferHandle Renderer::prepare_hud(nvrhi::IFramebuffer* resolved,std::span<const nvrhi::BindingLayoutHandle> layouts) {
    auto& hud=attachment_hud_;
    if(!hud.depth) {
        hud.depth=device_->createTexture(nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(nvrhi::Format::D32)
            .setIsRenderTarget(true).setDebugName("attachment HUD depth").enableAutomaticStateTracking(nvrhi::ResourceStates::DepthWrite));
        hud.picks=device_->createTexture(nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(nvrhi::Format::R32_UINT)
            .setIsRenderTarget(true).setDebugName("attachment HUD picking").enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget));
        require(hud.depth && hud.picks,"HUD targets unavailable");
    }
    const auto& color=resolved->getDesc().colorAttachments[0];auto& framebuffer=hud.framebuffers[color.texture];
    if(!framebuffer) {
        framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(color).addColorAttachment(hud.picks).setDepthAttachment(hud.depth));
        require(bool(framebuffer),"HUD framebuffer unavailable");
    }
    if(!hud.opaque) {
        const auto code=shader(PRISM_HUD_PS_PATH);
        hud.pixel=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),code.data(),code.size());
        require(bool(hud.pixel),"HUD shader unavailable");
        nvrhi::RenderState state;state.rasterState.setCullNone().setFrontCounterClockwise(true).enableDepthClip();
        state.depthStencilState.enableDepthTest().enableDepthWrite().setDepthFunc(nvrhi::ComparisonFunc::Less);
        auto description=nvrhi::GraphicsPipelineDesc().setInputLayout(input_layout_).setVertexShader(vertex_shader_).setPixelShader(hud.pixel).setRenderState(state);
        for(const auto& layout:layouts)description.addBindingLayout(layout);
        hud.opaque=device_->createGraphicsPipeline(description,framebuffer->getFramebufferInfo());
        state.depthStencilState.disableDepthWrite();
        state.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::SrcAlpha).setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
            .setSrcBlendAlpha(nvrhi::BlendFactor::One).setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha);
        description.setRenderState(state);hud.blend=device_->createGraphicsPipeline(description,framebuffer->getFramebufferInfo());
        require(hud.opaque && hud.blend,"HUD pipeline unavailable");
    }
    return framebuffer;
}
void Renderer::sample_hud(HudProbe& probe,int x,int y) {
    auto& hud=attachment_hud_;
    if(!hud.pick_pipeline) {
        const auto code=shader(PRISM_HUD_PICK_PATH);
        auto compute=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),code.data(),code.size());
        hud.pick_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
            .addItem(nvrhi::BindingLayoutItem::PushConstants(0,8)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::RawBuffer_UAV(0)));
        require(compute && hud.pick_layout,"HUD pick shader unavailable");
        hud.pick_pipeline=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(compute).addBindingLayout(hud.pick_layout));
        require(bool(hud.pick_pipeline),"HUD pick pipeline unavailable");
    }
    if(!probe.result) {
    probe.result=device_->createBuffer(nvrhi::BufferDesc().setByteSize(4).setCanHaveUAVs(true).setCanHaveRawViews(true)
        .setDebugName("HUD pick sample").enableAutomaticStateTracking(nvrhi::ResourceStates::UnorderedAccess));
    probe.readback=device_->createBuffer(nvrhi::BufferDesc().setByteSize(4).setCpuAccess(nvrhi::CpuAccessMode::Read)
        .setDebugName("HUD pick readback").enableAutomaticStateTracking(nvrhi::ResourceStates::CopyDest));
    require(probe.result && probe.readback,"HUD pick buffer unavailable");
    probe.binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,8))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(0,hud.picks)).addItem(nvrhi::BindingSetItem::RawBuffer_UAV(0,probe.result)),hud.pick_layout);
    probe.commands=device_->createCommandList();probe.done=device_->createEventQuery();
    require(probe.binding && probe.commands && probe.done,"HUD pick commands unavailable");
    }
    auto& commands=probe.commands;auto& binding=probe.binding;
    device_->resetEventQuery(probe.done);
    commands->open();commands->setComputeState(nvrhi::ComputeState().setPipeline(hud.pick_pipeline).addBindingSet(binding));
    const std::uint32_t pixel[]{unsigned(x),unsigned(y)};commands->setPushConstants(pixel,sizeof(pixel));commands->dispatch(1);
    commands->copyBuffer(probe.readback,0,probe.result,0,4);commands->close();device_->executeCommandList(commands);
    device_->setEventQuery(probe.done,nvrhi::CommandQueue::Graphics);probe.x=x;probe.y=y;probe.pending=true;
}
std::uint32_t Renderer::read_hud(HudProbe& probe) {
    const auto* mapped=static_cast<const std::uint32_t*>(device_->mapBuffer(probe.readback,nvrhi::CpuAccessMode::Read));
    require(mapped!=nullptr,"HUD pick mapping failed");const auto index=*mapped;device_->unmapBuffer(probe.readback);probe.pending=false;
    require(!messages_.error,"HUD pick validation failed");
    return index;
}
std::optional<Renderer::HudPick> Renderer::pick_hud(int x,int y) {
    const auto& hud=attachment_hud_;
    if(!hud.valid || hud.records.empty() || x<0 || y<0 || unsigned(x)>=width_ || unsigned(y)>=height_)return {};
    HudProbe probe;sample_hud(probe,x,y);
    // A press resolves its exact face; hover only polls an asynchronous sample.
    device_->waitEventQuery(probe.done);const auto index=read_hud(probe);
    if(!index || index>hud.records.size())return {};return hud.records[index-1];
}
bool Renderer::hover_hud(int x,int y) {
    auto& hud=attachment_hud_;auto& probe=hud.hover;
    if(!hud.valid || hud.records.empty() || x<0 || y<0 || unsigned(x)>=width_ || unsigned(y)>=height_) {
        hud.hovered=false;hud.hover_completed={};return false;
    }
    const auto now=std::chrono::steady_clock::now();
    if(probe.pending && device_->pollEventQuery(probe.done)) {
        const auto index=read_hud(probe);hud.hovered=index!=0;hud.hover_completed=hud.hover_sample;
        hud.hovered_id=index && index<=hud.records.size() ? hud.records[index-1].id : 0;
    }
    // One reusable probe, at most 30 Hz, including when animated HUD pixels move
    // beneath a stationary pointer. Never wait for the GPU on mouse movement.
    if(!probe.pending && now-hud.hover_sample>=std::chrono::milliseconds(33)) {
        sample_hud(probe,x,y);hud.hover_sample=now;
    }
    return hud.hovered && now-hud.hover_completed<std::chrono::milliseconds(150);
}
}
