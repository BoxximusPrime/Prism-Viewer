#include "gpu_buffer_upload.h"
#include "runtime_paths.h"
#include "ui_renderer.h"
#include "RmlUi_Platform_Win32.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Geometry.h>
#include <RmlUi/Core/MeshUtilities.h>
#include <RmlUi/Core/RenderManager.h>

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>

namespace prism {
namespace {

// A feathered backing without a texture or an additional blur pass.
class FadeDecorator final : public Rml::Decorator {
public:
    explicit FadeDecorator(Rml::Colourb color) : color_(color) {}
    Rml::DecoratorDataHandle GenerateElementData(Rml::Element* element, Rml::BoxArea area) const override {
        auto* manager=element->GetRenderManager();
        const auto box=element->GetRenderBox(area);
        const auto size=box.GetFillSize(),offset=box.GetFillOffset();
        Rml::Mesh mesh;
        constexpr int columns=16,rows=8;
        for(int y=0;y<=rows;++y) for(int x=0;x<=columns;++x) {
            const float u=float(x)/columns,v=float(y)/rows;
            const float fade=std::max(0.f,std::sin(3.14159265f*u)*std::sin(3.14159265f*v));
            const auto alpha=Rml::byte(color_.alpha*fade*element->GetComputedValues().opacity());
            const Rml::ColourbPremultiplied color(Rml::byte(color_.red*alpha/255),Rml::byte(color_.green*alpha/255),Rml::byte(color_.blue*alpha/255),alpha);
            mesh.vertices.push_back({offset+Rml::Vector2f(u*size.x,v*size.y),color,{}});
            if(x<columns && y<rows) {
                const int i=y*(columns+1)+x;
                for(int index:{i,i+1,i+columns+1,i+1,i+columns+2,i+columns+1})mesh.indices.push_back(index);
            }
        }
        return reinterpret_cast<Rml::DecoratorDataHandle>(new Rml::Geometry(manager->MakeGeometry(std::move(mesh))));
    }
    void ReleaseElementData(Rml::DecoratorDataHandle handle) const override {delete reinterpret_cast<Rml::Geometry*>(handle);}
    void RenderElement(Rml::Element* element,Rml::DecoratorDataHandle handle) const override {
        reinterpret_cast<Rml::Geometry*>(handle)->Render(element->GetAbsoluteOffset(Rml::BoxArea::Border));
    }
private:
    Rml::Colourb color_;
};

class GlassDecorator final : public Rml::Decorator {
public:
    GlassDecorator(Rml::Colourb tint, Rml::Colourb edge, float shadow, Rml::NumericValue softness,
                   Rml::NumericValue offset_x, Rml::NumericValue offset_y, float blur)
        : tint_(tint), edge_(edge), shadow_(shadow), softness_(softness), offset_x_(offset_x), offset_y_(offset_y), blur_(blur) {}
    Rml::DecoratorDataHandle GenerateElementData(Rml::Element* element, Rml::BoxArea) const override
    {
        auto* manager = element->GetRenderManager();
        const auto box = element->GetRenderBox(Rml::BoxArea::Border);
        const auto size = box.GetFillSize();
        const auto offset = box.GetBorderOffset();
        const auto radii = box.GetBorderRadius();
        auto shader = manager->CompileShader("prism-glass", {
            {"bounds", Rml::Variant(Rml::Vector4f(offset.x,offset.y,offset.x+size.x,offset.y+size.y))},
            {"radii", Rml::Variant(Rml::Vector4f(radii[0],radii[1],radii[2],radii[3]))},
            {"tint", Rml::Variant(tint_)}, {"edge", Rml::Variant(edge_)}, {"shadow", Rml::Variant(shadow_)},
            {"softness", Rml::Variant(element->ResolveLength(softness_))},
            {"shadow-offset", Rml::Variant(Rml::Vector2f(element->ResolveLength(offset_x_),element->ResolveLength(offset_y_)))},
            {"opacity", Rml::Variant(element->GetComputedValues().opacity())}, {"blur", Rml::Variant(blur_)},
            {"density", Rml::Variant(Rml::ElementUtilities::GetDensityIndependentPixelRatio(element))}});
        if (!shader) return INVALID_DECORATORDATAHANDLE;
        Rml::Mesh mesh;
        Rml::MeshUtilities::GenerateQuad(mesh,offset,size,Rml::ColourbPremultiplied(255,255));
        return reinterpret_cast<Rml::DecoratorDataHandle>(new Data{manager->MakeGeometry(std::move(mesh)),std::move(shader)});
    }
    void ReleaseElementData(Rml::DecoratorDataHandle handle) const override { delete reinterpret_cast<Data*>(handle); }
    void RenderElement(Rml::Element* element, Rml::DecoratorDataHandle handle) const override
    {
        auto& data = *reinterpret_cast<Data*>(handle);
        data.geometry.Render(element->GetAbsoluteOffset(Rml::BoxArea::Border),{},data.shader);
    }
private:
    struct Data { Rml::Geometry geometry; Rml::CompiledShader shader; };
    Rml::Colourb tint_, edge_;
    float shadow_, blur_;
    Rml::NumericValue softness_, offset_x_, offset_y_;
};

Rml::byte encoded_linear_premultiplied(Rml::byte component,Rml::byte alpha)
{
    static const auto table=[] {
        std::array<std::array<Rml::byte,256>,256> result{};
        for (unsigned a=1;a<256;++a) for (unsigned c=0;c<256;++c) {
            const float encoded=std::min(1.f,float(c)/float(a));
            const float linear=encoded<=.04045f ? encoded/12.92f : std::pow((encoded+.055f)/1.055f,2.4f);
            const float premultiplied=linear*float(a)/255.f;
            const float stored=premultiplied<=.0031308f ? 12.92f*premultiplied : 1.055f*std::pow(premultiplied,1.f/2.4f)-.055f;
            result[a][c]=Rml::byte(std::lround(stored*255.f));
        }
        return result;
    }();
    return table[alpha][component];
}

void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
std::vector<char> shader(const char* path)
{
    std::ifstream input(path, std::ios::binary);
    check(bool(input), "cannot open UI shader");
    std::vector<char> bytes(std::istreambuf_iterator<char>{input}, {});
    check(!bytes.empty(), "UI shader is empty");
    return bytes;
}
}

UiFadeInstancer::UiFadeInstancer() {
    color_=RegisterProperty("color","#101513d0").AddParser("color").GetId();
    RegisterShorthand("decorator","color",Rml::ShorthandType::FallThrough);
}
Rml::SharedPtr<Rml::Decorator> UiFadeInstancer::InstanceDecorator(const Rml::String&,const Rml::PropertyDictionary& properties,
                                                                                const Rml::DecoratorInstancerInterface&) {
    return Rml::MakeShared<FadeDecorator>(properties.GetProperty(color_)->Get<Rml::Colourb>());
}

UiGlassInstancer::UiGlassInstancer()
{
    tint_ = RegisterProperty("tint","#202020f2").AddParser("color").GetId();
    edge_ = RegisterProperty("edge","#ffffff26").AddParser("color").GetId();
    shadow_ = RegisterProperty("shadow","0.22").AddParser("number").GetId();
    softness_ = RegisterProperty("shadow-softness","6dp").AddParser("length").GetId();
    offset_x_ = RegisterProperty("shadow-offset-x","0dp").AddParser("length").GetId();
    offset_y_ = RegisterProperty("shadow-offset-y","2dp").AddParser("length").GetId();
    blur_ = RegisterProperty("blur","1").AddParser("number").GetId(); // 1 the usual blur, 2 about twice as wide
    RegisterShorthand("decorator","tint, edge, shadow, shadow-softness, shadow-offset-x, shadow-offset-y, blur",Rml::ShorthandType::FallThrough);
}

Rml::SharedPtr<Rml::Decorator> UiGlassInstancer::InstanceDecorator(const Rml::String&, const Rml::PropertyDictionary& properties,
                                                                 const Rml::DecoratorInstancerInterface&)
{
    const float shadow = properties.GetProperty(shadow_)->Get<float>();
    const auto softness = properties.GetProperty(softness_)->GetNumericValue();
    const auto offset_x = properties.GetProperty(offset_x_)->GetNumericValue();
    const auto offset_y = properties.GetProperty(offset_y_)->GetNumericValue();
    if (!std::isfinite(shadow) || shadow < 0.f || shadow > 1.f || !std::isfinite(softness.number) || softness.number < 0.f ||
        !std::isfinite(offset_x.number) || !std::isfinite(offset_y.number)) return {};
    return Rml::MakeShared<GlassDecorator>(properties.GetProperty(tint_)->Get<Rml::Colourb>(),
                                          properties.GetProperty(edge_)->Get<Rml::Colourb>(),shadow,softness,offset_x,offset_y,
                                          properties.GetProperty(blur_)->Get<float>());
}

UiRenderer::UiRenderer(nvrhi::IDevice* device, const nvrhi::FramebufferInfo& framebuffer, std::filesystem::path asset_root)
    : device_(device), asset_root_(std::move(asset_root))
{
    static_assert(sizeof(Rml::Vertex) == 20);
    const auto vs = shader(PRISM_UI_VS_PATH), ps = shader(PRISM_UI_PS_PATH), world_ps = shader(PRISM_UI_WORLD_PS_PATH);
    vs_ = device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Vertex),vs.data(),vs.size());
    ps_ = device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),ps.data(),ps.size());
    world_ps_ = device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),world_ps.data(),world_ps.size());
    const nvrhi::VertexAttributeDesc attributes[] = {
        nvrhi::VertexAttributeDesc().setName("POSITION").setFormat(nvrhi::Format::RG32_FLOAT).setOffset(offsetof(Rml::Vertex,position)).setElementStride(sizeof(Rml::Vertex)),
        nvrhi::VertexAttributeDesc().setName("COLOR").setFormat(nvrhi::Format::RGBA8_UNORM).setOffset(offsetof(Rml::Vertex,colour)).setElementStride(sizeof(Rml::Vertex)),
        nvrhi::VertexAttributeDesc().setName("TEXCOORD").setFormat(nvrhi::Format::RG32_FLOAT).setOffset(offsetof(Rml::Vertex,tex_coord)).setElementStride(sizeof(Rml::Vertex))
    };
    check(vs_ && ps_ && world_ps_, "UI shader creation failed");
    input_ = device_->createInputLayout(attributes, unsigned(std::size(attributes)),vs_);
    layout_ = device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::All)
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0,32)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0))
        .addItem(nvrhi::BindingLayoutItem::Sampler(0)));
    sampler_ = device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
    nvrhi::RenderState state;
    state.rasterState.setCullNone().enableDepthClip().setScissorEnable(true);
    state.depthStencilState.disableDepthTest().disableDepthWrite();
    state.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::One).setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
        .setSrcBlendAlpha(nvrhi::BlendFactor::One).setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha);
    // World-placed text (translateZ, below) reads exact transparency's lists, or an empty one-pixel list.
    world_layout_ = device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel).setRegisterSpace(1)
        .addItem(nvrhi::BindingLayoutItem::ConstantBuffer(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0))
        .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1)));
    world_constants_ = device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(WorldLists)).setIsConstantBuffer(true)
        .setDebugName("UI world transparency").enableAutomaticStateTracking(nvrhi::ResourceStates::ConstantBuffer));
    no_heads_ = device_->createTexture(nvrhi::TextureDesc().setWidth(1).setHeight(1).setFormat(nvrhi::Format::R32_UINT)
        .setDebugName("UI without transparency lists").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    no_nodes_ = device_->createBuffer(nvrhi::BufferDesc().setByteSize(24).setStructStride(24)
        .setDebugName("UI without transparency fragments").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(input_ && layout_ && sampler_ && world_layout_ && world_constants_ && no_heads_ && no_nodes_, "UI layout creation failed");
    pipeline_ = device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setInputLayout(input_).setVertexShader(vs_)
        .setPixelShader(ps_).setRenderState(state).addBindingLayout(layout_),framebuffer);
    check(bool(pipeline_), "UI pipeline creation failed");
    state.depthStencilState.enableDepthTest().setDepthFunc(nvrhi::ComparisonFunc::LessOrEqual);
    auto world_desc = pipeline_->getDesc();
    world_desc.setPixelShader(world_ps_).addBindingLayout(world_layout_);
    depth_pipeline_=device_->createGraphicsPipeline(world_desc.setRenderState(state),framebuffer);
    check(bool(depth_pipeline_),"World UI depth pipeline creation failed");
    const auto stencil_test = nvrhi::DepthStencilState::StencilOpDesc().setStencilFunc(nvrhi::ComparisonFunc::Equal);
    auto clipped_state = state;
    clipped_state.depthStencilState.setStencilEnable(true).setDynamicStencilRef(true).setStencilWriteMask(0)
        .setFrontFaceStencil(stencil_test).setBackFaceStencil(stencil_test);
    auto clipped_desc = pipeline_->getDesc();
    clipped_depth_pipeline_ = device_->createGraphicsPipeline(world_desc.setRenderState(clipped_state),framebuffer);
    clipped_state.depthStencilState.disableDepthTest();
    clipped_pipeline_ = device_->createGraphicsPipeline(clipped_desc.setRenderState(clipped_state),framebuffer);
    check(clipped_pipeline_ && clipped_depth_pipeline_, "Clipped UI pipelines unavailable");

    auto mask_state = clipped_state;
    mask_state.blendState.targets[0].disableBlend().setColorWriteMask(nvrhi::ColorMask(0));
    auto mask_op = nvrhi::DepthStencilState::StencilOpDesc().setPassOp(nvrhi::StencilOp::Replace);
    mask_state.depthStencilState.setStencilWriteMask(0xff).setFrontFaceStencil(mask_op).setBackFaceStencil(mask_op);
    set_mask_pipeline_ = device_->createGraphicsPipeline(clipped_desc.setRenderState(mask_state),framebuffer);
    mask_op = stencil_test;
    mask_op.setPassOp(nvrhi::StencilOp::IncrementAndClamp);
    mask_state.depthStencilState.setFrontFaceStencil(mask_op).setBackFaceStencil(mask_op);
    intersect_mask_pipeline_ = device_->createGraphicsPipeline(clipped_desc.setRenderState(mask_state),framebuffer);
    check(set_mask_pipeline_ && intersect_mask_pipeline_, "UI stencil write pipelines unavailable");
    state.depthStencilState.disableDepthTest();
    const auto down = shader(PRISM_GLASS_DOWN_PATH), h = shader(PRISM_GLASS_H_PATH), v = shader(PRISM_GLASS_V_PATH);
    const auto glass_vs = shader(PRISM_GLASS_VS_PATH), glass_ps = shader(PRISM_GLASS_PS_PATH);
    down_cs_ = device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),down.data(),down.size());
    blur_h_cs_ = device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),h.data(),h.size());
    blur_v_cs_ = device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),v.data(),v.size());
    glass_vs_ = device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Vertex),glass_vs.data(),glass_vs.size());
    glass_ps_ = device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),glass_ps.data(),glass_ps.size());
    blur_layout_ = device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0,96)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0))
        .addItem(nvrhi::BindingLayoutItem::Texture_UAV(0)));
    glass_layout_ = device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::All)
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0,112)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::Sampler(0)));
    check(down_cs_ && blur_h_cs_ && blur_v_cs_ && glass_vs_ && glass_ps_ && blur_layout_ && glass_layout_, "glass shaders or layout failed");
    down_pipeline_ = device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(down_cs_).addBindingLayout(blur_layout_));
    blur_h_pipeline_ = device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(blur_h_cs_).addBindingLayout(blur_layout_));
    blur_v_pipeline_ = device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(blur_v_cs_).addBindingLayout(blur_layout_));
    glass_pipeline_ = device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(glass_vs_).setPixelShader(glass_ps_)
        .setRenderState(state).addBindingLayout(glass_layout_),framebuffer);
    auto clipped_glass = glass_pipeline_->getDesc();
    clipped_glass_pipeline_ = device_->createGraphicsPipeline(clipped_glass.setRenderState(clipped_state),framebuffer);
    check(down_pipeline_ && blur_h_pipeline_ && blur_v_pipeline_ && glass_pipeline_ && clipped_glass_pipeline_, "glass pipeline creation failed");
    refresh_limits();
    white_.width = white_.height = 1;
    white_.bytes = 4;
    white_.pixels = {255,255,255,255};
}

void UiRenderer::refresh_limits() {
    const auto budget=memory_.limit();
    geometry_limit=budget/3;geometry_pool_limit=budget/6;texture_limit=budget/2;frame_upload_limit=budget/2;
    while(!geometry_pool_.empty() && geometry_pool_bytes_>geometry_pool_limit) {
        const auto& old=*geometry_pool_.front();
        geometry_pool_bytes_-=old.vertex_buffer->getDesc().byteSize+old.index_buffer->getDesc().byteSize;
        geometry_pool_.erase(geometry_pool_.begin());
    }
}
Rml::CompiledGeometryHandle UiRenderer::CompileGeometry(Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices)
{
    refresh_limits();
    if (vertices.empty() || indices.empty() || vertices.size() > geometry_limit / sizeof(Rml::Vertex) ||
        indices.size() > geometry_limit / sizeof(int)) return 0;
    const auto bytes = vertices.size() * sizeof(Rml::Vertex) + indices.size() * sizeof(int);
    if (bytes > frame_upload_limit) return 0;
    if (std::any_of(indices.begin(),indices.end(),[&](int index) { return index < 0 || std::size_t(index) >= vertices.size(); })) return 0;
    // Small repeated controls often use identical meshes; share their GPU buffers.
    const bool cacheable=bytes<=4096;
    std::size_t hash=1469598103934665603ull;
    if (cacheable) {
        const auto mix=[&](const void* data,std::size_t size) {
            const auto* bytes_in=static_cast<const unsigned char*>(data);
            for (std::size_t i=0;i<size;++i) { hash^=bytes_in[i]; hash*=1099511628211ull; }
        };
        mix(vertices.data(),vertices.size()*sizeof(Rml::Vertex)); mix(indices.data(),indices.size()*sizeof(int));
        const auto [first,last]=geometry_cache_.equal_range(hash);
        for (auto it=first;it!=last;++it) {
            auto* existing=it->second;
            if (existing->vertices.size()==vertices.size() && existing->indices.size()==indices.size() &&
                std::memcmp(existing->vertices.data(),vertices.data(),vertices.size()*sizeof(Rml::Vertex))==0 &&
                std::memcmp(existing->indices.data(),indices.data(),indices.size()*sizeof(int))==0) {
                ++existing->references; return reinterpret_cast<Rml::CompiledGeometryHandle>(existing);
            }
        }
    }
    if (geometry_bytes_>geometry_limit || bytes>geometry_limit-geometry_bytes_) return 0;
    std::unique_ptr<Geometry> geometry;
    {
        auto best=geometry_pool_.end();
        for (auto it=geometry_pool_.begin();it!=geometry_pool_.end();++it)
            // Keep small controls from consuming the graph's larger allocations.
            if ((*it)->cached==cacheable && (*it)->vertex_buffer->getDesc().byteSize>=vertices.size()*sizeof(Rml::Vertex) &&
                (*it)->index_buffer->getDesc().byteSize>=indices.size()*sizeof(int) &&
                (best==geometry_pool_.end() ||
                 (*it)->vertex_buffer->getDesc().byteSize+(*it)->index_buffer->getDesc().byteSize<
                 (*best)->vertex_buffer->getDesc().byteSize+(*best)->index_buffer->getDesc().byteSize)) best=it;
        if (best!=geometry_pool_.end()) {
            geometry=std::move(*best); geometry_pool_.erase(best);
            geometry_pool_bytes_-=geometry->vertex_buffer->getDesc().byteSize+geometry->index_buffer->getDesc().byteSize;
            ++geometry_reuses_;
        }
    }
    if (!geometry) geometry=std::make_unique<Geometry>();
    geometry->references=1; geometry->uploaded=false;
    geometry->vertices.assign(vertices.begin(),vertices.end());
    geometry->indices.assign(indices.begin(),indices.end());
    geometry->bytes = bytes;
    geometry->hash=hash; geometry->cached=cacheable;
    if (cacheable) geometry_cache_.emplace(hash,geometry.get());
    geometry_bytes_ += bytes;
    return reinterpret_cast<Rml::CompiledGeometryHandle>(geometry.release());
}

void UiRenderer::ReleaseGeometry(Rml::CompiledGeometryHandle handle)
{
    auto* geometry = reinterpret_cast<Geometry*>(handle);
    if (!geometry || --geometry->references) return;
    if (geometry->cached) {
        const auto [first,last]=geometry_cache_.equal_range(geometry->hash);
        for (auto it=first;it!=last;++it) if (it->second==geometry) { geometry_cache_.erase(it); break; }
    }
    geometry_bytes_ -= geometry->bytes;
    if (geometry->vertex_buffer && geometry->index_buffer) {
        const auto bytes=geometry->vertex_buffer->getDesc().byteSize+geometry->index_buffer->getDesc().byteSize;
        if (bytes<=geometry_pool_limit) {
            while (!geometry_pool_.empty() && (geometry_pool_bytes_>geometry_pool_limit || bytes>geometry_pool_limit-geometry_pool_bytes_)) {
                const auto& old=*geometry_pool_.front();
                geometry_pool_bytes_-=old.vertex_buffer->getDesc().byteSize+old.index_buffer->getDesc().byteSize;
                geometry_pool_.erase(geometry_pool_.begin());
            }
            geometry_pool_bytes_+=bytes; geometry_pool_.emplace_back(geometry); return;
        }
    }
    delete geometry;
}

bool UiRenderer::decode_image(const std::filesystem::path& path, std::vector<Rml::byte>& pixels, Rml::Vector2i& dimensions) const
{
    std::error_code error;
    const auto root = std::filesystem::weakly_canonical(asset_root_,error);
    if (error) return false;
    const auto source = std::filesystem::weakly_canonical(path,error);
    if (error) return false;
    const auto relative = std::filesystem::relative(source,root,error);
    if (error || relative.empty() || relative.is_absolute() || *relative.begin() == L"..") return false;
    const auto file_bytes = std::filesystem::file_size(source,error);
    if (error || !file_bytes || file_bytes > 8 * 1024 * 1024) return false;
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(source.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,&decoder)) ||
        FAILED(decoder->GetFrame(0,&frame)) || FAILED(factory->CreateFormatConverter(&converter))) return false;
    UINT width = 0, height = 0;
    if (FAILED(frame->GetSize(&width,&height)) || !width || !height || width > 4096 || height > 4096 ||
        std::uint64_t(width) * height * 4 > frame_upload_limit) return false;
    if (FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return false;
    pixels.resize(std::size_t(width)*height*4);
    if (FAILED(converter->CopyPixels(nullptr,width*4,UINT(pixels.size()),pixels.data()))) return false;
    for (std::size_t i = 0; i < pixels.size(); i += 4)
        for (unsigned c = 0; c < 3; ++c) pixels[i+c] = Rml::byte((unsigned(pixels[i+c])*pixels[i+3]+127)/255);
    dimensions = {int(width),int(height)};
    return true;
}

bool UiRenderer::valid_image(const std::filesystem::path& path) const
{
    if (avatar_images_.contains(path.filename().string())) return true;
    std::vector<Rml::byte> pixels;
    Rml::Vector2i dimensions;
    return decode_image(path,pixels,dimensions);
}

Rml::TextureHandle UiRenderer::LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source)
{
    const auto path=std::filesystem::path(RmlWin32::ConvertToUTF16(source));
    const auto name=path.filename().string();
    if (auto it=avatar_images_.find(name); it!=avatar_images_.end() && it->second) {
        const auto& image=*it->second; dimensions={int(image.width),int(image.height)};
        const auto handle=create_texture(Rml::Span<const Rml::byte>(image.rgba.data(),image.rgba.size()),dimensions,true);
        if (!handle) return empty_texture(dimensions,name,source);
        // The login screen draws its pictures far smaller than they are (a whole frame on an account's card), and a link
        // preview is kept at 1.5 times its largest size on screen.
        if (name.starts_with("login-") || name.starts_with("link-preview-")) build_mips(*reinterpret_cast<Texture*>(handle));
        remember_picture(name,source);
        return handle;
    }
    refresh_limits();
    std::vector<Rml::byte> pixels;
    if (!decode_image(path,pixels,dimensions)) return empty_texture(dimensions,name,source);
    const auto handle = create_texture(Rml::Span<const Rml::byte>(pixels.data(),pixels.size()),dimensions,true);
    auto* texture = reinterpret_cast<Texture*>(handle);
    if (!texture) return empty_texture(dimensions,name,source);
    build_mips(*texture);
    return handle;
}

// Filter premultiplied color in linear space, including the full area of odd-sized images.
void UiRenderer::build_mips(Texture& base)
{
    auto* texture=&base;
    unsigned width = texture->width, height = texture->height;
    std::size_t offset = 0;
    while (width > 1 || height > 1) {
        const unsigned next_width = std::max(1u,width/2), next_height = std::max(1u,height/2);
        const auto level_bytes = std::size_t(next_width)*next_height*4;
        if (texture->bytes>frame_upload_limit || level_bytes>frame_upload_limit-texture->bytes || texture_bytes_>texture_limit || level_bytes>texture_limit-texture_bytes_) break;
        const auto next_offset = texture->pixels.size();
        texture->pixels.resize(next_offset+level_bytes);
        for (unsigned y=0;y<next_height;++y) for (unsigned x=0;x<next_width;++x) {
            const float left=float(x)*width/next_width, right=float(x+1)*width/next_width;
            const float top=float(y)*height/next_height, bottom=float(y+1)*height/next_height;
            float sums[4] = {}, total = 0;
            for (unsigned sy=unsigned(top);sy<unsigned(std::ceil(bottom));++sy)
                for (unsigned sx=unsigned(left);sx<unsigned(std::ceil(right));++sx) {
                    const float weight=(std::min(right,float(sx+1))-std::max(left,float(sx))) *
                                       (std::min(bottom,float(sy+1))-std::max(top,float(sy)));
                    const auto index=offset+(std::size_t(sy)*width+sx)*4;
                    for (unsigned c=0;c<4;++c) {
                        float value=texture->pixels[index+c]/255.f;
                        if (c<3) value=value<=.04045f ? value/12.92f : std::pow((value+.055f)/1.055f,2.4f);
                        sums[c]+=value*weight;
                    }
                    total+=weight;
                }
            const auto index=next_offset+(std::size_t(y)*next_width+x)*4;
            for (unsigned c=0;c<4;++c) {
                float value=sums[c]/total;
                if (c<3) value=value<=.0031308f ? 12.92f*value : 1.055f*std::pow(value,1.f/2.4f)-.055f;
                texture->pixels[index+c]=Rml::byte(std::lround(std::clamp(value,0.f,1.f)*255.f));
            }
        }
        texture->bytes+=level_bytes; texture_bytes_+=level_bytes; ++texture->mip_levels;
        offset=next_offset; width=next_width; height=next_height;
    }
}

// RmlUi asks for these itself, font atlases above all, and keeps a refusal for good: text drawn from a refused atlas is
// solid blocks until that face next gains a glyph (2026-11-29). So only pictures are held to the texture budget.
Rml::TextureHandle UiRenderer::GenerateTexture(Rml::Span<const Rml::byte> pixels, Rml::Vector2i dimensions)
{
    return create_texture(pixels,dimensions,false);
}

// A picture RmlUi was refused is never asked for again and draws as a white box. One that is missing or over budget
// gets a clear texture instead, freed when the picture is set or removed, so RmlUi then asks again.
Rml::TextureHandle UiRenderer::empty_texture(Rml::Vector2i& dimensions, const std::string& name, const Rml::String& source)
{
    static constexpr Rml::byte clear[4]{};
    dimensions={1,1};
    remember_picture(name,source);
    return create_texture(Rml::Span<const Rml::byte>(clear,4),dimensions,false);
}

void UiRenderer::remember_picture(const std::string& name, const Rml::String& source)
{
    const auto [first,last]=picture_sources_.equal_range(name);
    if (std::none_of(first,last,[&](const auto& entry) { return entry.second==source; })) picture_sources_.emplace(name,source);
}

void UiRenderer::release_pictures(const std::string& name)
{
    const auto [first,last]=picture_sources_.equal_range(name);
    for (auto it=first;it!=last;++it) Rml::ReleaseTexture(it->second,this);
    picture_sources_.erase(first,last);
}

void UiRenderer::set_avatar_image(const std::string& name, std::shared_ptr<const texture::Image> image)
{
    auto& shown=avatar_images_[name];
    if (shown!=image) release_pictures(name);
    shown=std::move(image);
}

void UiRenderer::remove_avatar_image(const std::string& name) { avatar_images_.erase(name); release_pictures(name); }

// The session's pictures. The login screen's own ("login-...") are not the session's: it shows them once the session ends.
void UiRenderer::clear_avatar_images()
{
    std::erase_if(avatar_images_,[](const auto& entry) { return !entry.first.starts_with("login-"); });
    for (auto it=picture_sources_.begin();it!=picture_sources_.end();) {
        if (it->first.starts_with("login-")) { ++it; continue; }
        Rml::ReleaseTexture(it->second,this);
        it=picture_sources_.erase(it);
    }
}

Rml::TextureHandle UiRenderer::create_texture(Rml::Span<const Rml::byte> pixels, Rml::Vector2i dimensions, bool budgeted)
{
    if (dimensions.x <= 0 || dimensions.y <= 0 || dimensions.x > 4096 || dimensions.y > 4096) return 0;
    const auto bytes = std::size_t(dimensions.x) * std::size_t(dimensions.y) * 4;
    refresh_limits();
    if (pixels.size()!=bytes) return 0;
    if (budgeted && (bytes>frame_upload_limit || texture_bytes_>texture_limit || bytes>texture_limit-texture_bytes_)) return 0;
    auto texture = std::make_unique<Texture>();
    texture->pixels.assign(pixels.begin(),pixels.end());
    for (std::size_t i=0;i<texture->pixels.size();i+=4)
        for (unsigned channel=0;channel<3;++channel)
            texture->pixels[i+channel]=encoded_linear_premultiplied(texture->pixels[i+channel],texture->pixels[i+3]);
    texture->width = unsigned(dimensions.x); texture->height = unsigned(dimensions.y); texture->bytes = bytes;
    texture_bytes_ += bytes;
    return reinterpret_cast<Rml::TextureHandle>(texture.release());
}

void UiRenderer::ReleaseTexture(Rml::TextureHandle handle)
{
    auto* texture = reinterpret_cast<Texture*>(handle);
    if (texture) { texture_bytes_ -= texture->bytes; delete texture; }
}

void UiRenderer::SetTransform(const Rml::Matrix4f* transform)
{
    // The matrix's 2D part: rotation, scale and skew (axes) and translation. Perspective is not drawn.
    transform_axes_=transform ? std::array<float,4>{transform->GetColumn(0)[0],transform->GetColumn(0)[1],transform->GetColumn(1)[0],transform->GetColumn(1)[1]}
                              : std::array<float,4>{1.f,0.f,0.f,1.f};
    transform_translation_=transform ? Rml::Vector2f(transform->GetColumn(3)[0],transform->GetColumn(3)[1]) : Rml::Vector2f(0.f);
    // Positive UI translateZ carries normalized world depth; ordinary screen UI stays at zero.
    transform_depth_=transform ? std::clamp(transform->GetColumn(3)[2],0.f,1.f) : 0.f;
}

void UiRenderer::EnableScissorRegion(bool enabled) { scissor_enabled_ = enabled; }
void UiRenderer::SetScissorRegion(Rml::Rectanglei region) { scissor_ = region; }

void UiRenderer::EnableClipMask(bool enabled) { clip_mask_enabled_ = enabled; }

void UiRenderer::RenderToClipMask(Rml::ClipMaskOperation operation, Rml::CompiledGeometryHandle handle, Rml::Vector2f translation)
{
    if (!commands_) return;
    const auto& depth = framebuffer_->getDesc().depthAttachment;
    const auto clear = [&](uint8_t value) {
        commands_->clearDepthStencilTexture(depth.texture,depth.subresources,false,1.f,true,value);
    };
    const auto clip = nvrhi::Rect(0,int(width_),0,int(height_));
    auto& geometry = *reinterpret_cast<Geometry*>(handle);
    switch (operation) {
    case Rml::ClipMaskOperation::Set:
        clear(0);
        stencil_ref_ = 1;
        draw_geometry(geometry,white_,translation,set_mask_pipeline_,clip,stencil_ref_);
        break;
    case Rml::ClipMaskOperation::SetInverse:
        stencil_ref_ = 1;
        clear(stencil_ref_);
        draw_geometry(geometry,white_,translation,set_mask_pipeline_,clip,0);
        break;
    case Rml::ClipMaskOperation::Intersect:
        if (stencil_ref_ == 0) break;
        if (stencil_ref_ == UINT8_MAX) {
            // shortcut: stencil references are eight bits; hide an overlong mask chain until the next Set.
            clear(1);
            stencil_ref_ = 0;
            break;
        }
        draw_geometry(geometry,white_,translation,intersect_mask_pipeline_,clip,stencil_ref_++);
        break;
    }
}

void UiRenderer::begin(nvrhi::ICommandList* commands, nvrhi::IFramebuffer* framebuffer, unsigned width, unsigned height,
                       nvrhi::ITexture* scene, nvrhi::ITimerQuery* blur_timer, bool blur_enabled, bool opaque, bool profile)
{
    refresh_limits();
    commands_ = commands; framebuffer_ = framebuffer; width_ = width; height_ = height;
    draws_ = 0; uploaded_ = 0; scissor_enabled_ = false;
    clip_mask_enabled_ = false; stencil_ref_ = 0;
    geometry_allocations_=0; geometry_reuses_=0;
    geometry_upload_ms_=0; profile_=profile;
    scene_ = scene; blur_timer_ = blur_timer; blur_enabled_ = blur_enabled; opaque_ = opaque;
    blur_prepared_ = false; wide_prepared_ = false; glass_draws_ = 0;
    if (!no_heads_written_) { const std::uint32_t empty=0; commands_->writeTexture(no_heads_,0,0,&empty,sizeof(empty)); no_heads_written_=true; }
    auto* heads = world_heads_ ? world_heads_ : no_heads_.Get();
    auto* nodes = world_nodes_ ? world_nodes_ : no_nodes_.Get();
    if (!world_binding_ || bound_heads_!=heads || bound_nodes_!=nodes) {
        // The set holds the lists it was made with, so a pool made since cannot reuse their address.
        world_binding_ = device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,world_constants_))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,heads)).addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,nodes)),world_layout_);
        check(bool(world_binding_), "UI world transparency binding failed");
        bound_heads_ = heads; bound_nodes_ = nodes;
    }
    commands_->writeBuffer(world_constants_,&world_,sizeof(world_));
}

// Only for the frame drawn next: end() lets them go.
void UiRenderer::set_world_lists(nvrhi::ITexture* heads, nvrhi::IBuffer* nodes, const std::array<float,4>& projection, const std::array<float,2>& scale)
{
    world_heads_ = heads; world_nodes_ = nodes;
    world_ = {}; for (int i=0;i<4;++i) world_.projection[i]=projection[i];
    world_.scale[0]=scale[0]; world_.scale[1]=scale[1];
}

void UiRenderer::end()
{
    commands_ = nullptr; framebuffer_ = nullptr; scene_ = nullptr; blur_timer_ = nullptr;
    world_heads_ = nullptr; world_nodes_ = nullptr; world_ = {};
}

Rml::CompiledShaderHandle UiRenderer::CompileShader(const Rml::String& name, const Rml::Dictionary& parameters)
{
    if (name != "prism-glass") return 0;
    auto glass = std::make_unique<Glass>();
    const auto bounds = Rml::Get(parameters,"bounds",Rml::Vector4f(0));
    const auto radii = Rml::Get(parameters,"radii",Rml::Vector4f(0));
    for (unsigned i=0;i<4;++i) { glass->bounds[i]=bounds[i]; glass->radii[i]=radii[i]; }
    const auto color = [](Rml::Colourb value) {
        const auto linear = [](float x) { return x<=.04045f ? x/12.92f : std::pow((x+.055f)/1.055f,2.4f); };
        return std::array<float,4>{linear(value.red/255.f),linear(value.green/255.f),linear(value.blue/255.f),value.alpha/255.f};
    };
    glass->tint = color(Rml::Get(parameters,"tint",Rml::Colourb(32,32,32,242)));
    glass->edge = color(Rml::Get(parameters,"edge",Rml::Colourb(255,255,255,38)));
    glass->opacity = std::clamp(Rml::Get(parameters,"opacity",1.f),0.f,1.f);
    glass->density = Rml::Get(parameters,"density",1.f);
    glass->shadow = Rml::Get(parameters,"shadow",.22f);
    glass->softness = Rml::Get(parameters,"softness",6.f*glass->density);
    glass->shadow_offset = Rml::Get(parameters,"shadow-offset",Rml::Vector2f(0.f,2.f*glass->density));
    glass->wide = Rml::Get(parameters,"blur",1.f)>1.5f;
    return reinterpret_cast<Rml::CompiledShaderHandle>(glass.release());
}

void UiRenderer::ReleaseShader(Rml::CompiledShaderHandle shader) { delete reinterpret_cast<Glass*>(shader); }

void UiRenderer::prepare_blur(bool wide)
{
    const unsigned target_width = (width_ + 1) / 2, target_height = (height_ + 1) / 2;
    if (!blurred_ || blur_width_ != target_width || blur_height_ != target_height || blur_source_ != scene_) {
        blur_width_ = target_width; blur_height_ = target_height; blur_source_ = scene_;
        blurred_ = device_->createTexture(nvrhi::TextureDesc().setWidth(target_width).setHeight(target_height)
            .setFormat(nvrhi::Format::RGBA16_FLOAT).setIsUAV(true).setDebugName("UI blurred scene")
            .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        blur_temp_ = device_->createTexture(nvrhi::TextureDesc().setWidth(target_width).setHeight(target_height)
            .setFormat(nvrhi::Format::RGBA16_FLOAT).setIsUAV(true).setDebugName("UI blur temporary")
            .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        check(blurred_ && blur_temp_, "glass texture allocation failed");
        down_binding_ = device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,96))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,scene_,nvrhi::Format::SRGBA8_UNORM)).addItem(nvrhi::BindingSetItem::Texture_UAV(0,blurred_)),blur_layout_);
        blur_h_binding_ = device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,96))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,blurred_)).addItem(nvrhi::BindingSetItem::Texture_UAV(0,blur_temp_)),blur_layout_);
        blur_v_binding_ = device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,96))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,blur_temp_)).addItem(nvrhi::BindingSetItem::Texture_UAV(0,blurred_)),blur_layout_);
        glass_binding_ = device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,112))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,scene_,nvrhi::Format::SRGBA8_UNORM))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(1,blurred_)).addItem(nvrhi::BindingSetItem::Sampler(0,sampler_)),glass_layout_);
        check(down_binding_ && blur_h_binding_ && blur_v_binding_ && glass_binding_, "glass binding creation failed");
        wide_=nullptr; wide_temp_=nullptr; // made again at the new size when asked for
    }
    if (!blur_prepared_ && blur_enabled_ && !opaque_) blur_half();
    if (wide && !wide_prepared_ && blur_enabled_ && !opaque_) blur_wide();
}

void UiRenderer::blur_wide()
{
    const unsigned half_width = blur_width_, half_height = blur_height_;
    const unsigned target_width = (half_width + 1) / 2, target_height = (half_height + 1) / 2;
    if (!wide_) {
        const auto texture = [&](const char* name) {
            return device_->createTexture(nvrhi::TextureDesc().setWidth(target_width).setHeight(target_height)
                .setFormat(nvrhi::Format::RGBA16_FLOAT).setIsUAV(true).setDebugName(name)
                .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        };
        wide_ = texture("UI wide blurred scene"); wide_temp_ = texture("UI wide blur temporary");
        check(wide_ && wide_temp_, "wide glass texture allocation failed");
        wide_down_binding_ = device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,96))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,blurred_)).addItem(nvrhi::BindingSetItem::Texture_UAV(0,wide_)),blur_layout_);
        wide_h_binding_ = device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,96))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,wide_)).addItem(nvrhi::BindingSetItem::Texture_UAV(0,wide_temp_)),blur_layout_);
        wide_v_binding_ = device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,96))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,wide_temp_)).addItem(nvrhi::BindingSetItem::Texture_UAV(0,wide_)),blur_layout_);
        wide_glass_binding_ = device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,112))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,scene_,nvrhi::Format::SRGBA8_UNORM))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(1,wide_)).addItem(nvrhi::BindingSetItem::Sampler(0,sampler_)),glass_layout_);
        check(wide_down_binding_ && wide_h_binding_ && wide_v_binding_ && wide_glass_binding_, "wide glass binding creation failed");
    }
    std::array<float,24> constants{float(half_width),float(half_height)};
    commands_->setComputeState(nvrhi::ComputeState().setPipeline(down_pipeline_).addBindingSet(wide_down_binding_));
    commands_->setPushConstants(constants.data(),sizeof(constants));
    commands_->dispatch((target_width+7)/8,(target_height+7)/8);
    constants[0] = float(target_width); constants[1] = float(target_height);
    commands_->setComputeState(nvrhi::ComputeState().setPipeline(blur_h_pipeline_).addBindingSet(wide_h_binding_));
    commands_->setPushConstants(constants.data(),sizeof(constants));
    commands_->dispatch((target_width+7)/8,(target_height+7)/8);
    commands_->setComputeState(nvrhi::ComputeState().setPipeline(blur_v_pipeline_).addBindingSet(wide_v_binding_));
    commands_->setPushConstants(constants.data(),sizeof(constants));
    commands_->dispatch((target_width+7)/8,(target_height+7)/8);
    wide_prepared_ = true;
}

void UiRenderer::blur_half()
{
    const unsigned target_width = blur_width_, target_height = blur_height_;
    std::array<float,24> constants{float(width_),float(height_)};
    if (blur_timer_) commands_->beginTimerQuery(blur_timer_);
    commands_->setComputeState(nvrhi::ComputeState().setPipeline(down_pipeline_).addBindingSet(down_binding_));
    commands_->setPushConstants(constants.data(),sizeof(constants));
    commands_->dispatch((target_width+7)/8,(target_height+7)/8);
    constants[0] = float(target_width); constants[1] = float(target_height);
    commands_->setComputeState(nvrhi::ComputeState().setPipeline(blur_h_pipeline_).addBindingSet(blur_h_binding_));
    commands_->setPushConstants(constants.data(),sizeof(constants));
    commands_->dispatch((target_width+7)/8,(target_height+7)/8);
    commands_->setComputeState(nvrhi::ComputeState().setPipeline(blur_v_pipeline_).addBindingSet(blur_v_binding_));
    commands_->setPushConstants(constants.data(),sizeof(constants));
    commands_->dispatch((target_width+7)/8,(target_height+7)/8);
    if (blur_timer_) commands_->endTimerQuery(blur_timer_);
    blur_prepared_ = true;
}

void UiRenderer::RenderShader(Rml::CompiledShaderHandle shader, Rml::CompiledGeometryHandle geometry,
                              Rml::Vector2f translation, Rml::TextureHandle)
{
    const auto* glass = reinterpret_cast<const Glass*>(shader);
    if (!commands_ || !scene_ || !glass || !geometry || glass->opacity<=0.f) return;
    translation+=transform_translation_;
    auto bounds = glass->bounds;
    bounds[0]+=translation.x; bounds[2]+=translation.x; bounds[1]+=translation.y; bounds[3]+=translation.y;
    if (bounds[2]<=bounds[0] || bounds[3]<=bounds[1]) return;
    // Include the shifted shadow's four-sigma falloff, then apply the ancestor clip.
    const float spread = glass->shadow>0.f ? 4.f*glass->softness+1.f : 0.f;
    const auto offset = glass->shadow>0.f ? glass->shadow_offset : Rml::Vector2f(0.f);
    nvrhi::Rect clip(int(std::floor(bounds[0]+std::min(-1.f,offset.x-spread))),
                     int(std::ceil(bounds[2]+std::max(1.f,offset.x+spread))),
                     int(std::floor(bounds[1]+std::min(-1.f,offset.y-spread))),
                     int(std::ceil(bounds[3]+std::max(1.f,offset.y+spread))));
    clip.minX=std::max(clip.minX,scissor_enabled_ ? std::max(0,scissor_.Left()) : 0);
    clip.minY=std::max(clip.minY,scissor_enabled_ ? std::max(0,scissor_.Top()) : 0);
    clip.maxX=std::min(clip.maxX,scissor_enabled_ ? std::min(int(width_),scissor_.Right()) : int(width_));
    clip.maxY=std::min(clip.maxY,scissor_enabled_ ? std::min(int(height_),scissor_.Bottom()) : int(height_));
    if (clip.minX>=clip.maxX || clip.minY>=clip.maxY) return;
    prepare_blur(glass->wide);
    const bool wide = glass->wide && wide_prepared_;
    const float constants[] = {float(width_),float(height_),glass->opacity,float(opaque_),
        bounds[0],bounds[1],bounds[2],bounds[3],glass->radii[0],glass->radii[1],glass->radii[2],glass->radii[3],
        glass->tint[0],glass->tint[1],glass->tint[2],glass->tint[3],glass->edge[0],glass->edge[1],glass->edge[2],glass->edge[3],
        glass->density,glass->softness,glass->shadow,float(blur_enabled_ && !opaque_),
        glass->shadow_offset.x,glass->shadow_offset.y,0.f,0.f};
    const auto viewport = nvrhi::ViewportState().addViewport(nvrhi::Viewport(float(width_),float(height_))).addScissorRect(clip);
    commands_->setGraphicsState(nvrhi::GraphicsState().setPipeline(clip_mask_enabled_ ? clipped_glass_pipeline_ : glass_pipeline_).setFramebuffer(framebuffer_)
        .setDynamicStencilRefValue(stencil_ref_)
        .setViewport(viewport).addBindingSet(wide ? wide_glass_binding_ : glass_binding_));
    commands_->setPushConstants(constants,sizeof(constants));
    commands_->draw(nvrhi::DrawArguments().setVertexCount(3));
    ++draws_; ++glass_draws_;
}

bool UiRenderer::upload(Geometry& geometry)
{
    if (geometry.uploaded) return true;
    if (uploaded_>frame_upload_limit || geometry.bytes>frame_upload_limit-uploaded_) return false;
    const auto started=profile_ ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    if (!geometry.vertex_buffer) {
        geometry.vertex_buffer = device_->createBuffer(nvrhi::BufferDesc().setByteSize(std::bit_ceil(geometry.vertices.size()*sizeof(Rml::Vertex)))
            .setIsVertexBuffer(true).setDebugName("UI vertices").enableAutomaticStateTracking(nvrhi::ResourceStates::VertexBuffer));
        geometry.index_buffer = device_->createBuffer(nvrhi::BufferDesc().setByteSize(std::bit_ceil(geometry.indices.size()*sizeof(int)))
            .setIsIndexBuffer(true).setDebugName("UI indices").enableAutomaticStateTracking(nvrhi::ResourceStates::IndexBuffer));
        check(geometry.vertex_buffer && geometry.index_buffer, "UI geometry allocation failed");
        geometry_allocations_+=2;
    }
    // Copies and draws share the graphics queue, including earlier users of recycled buffers.
    write_buffer(commands_,geometry.vertex_buffer,geometry.vertices.data(),geometry.vertices.size()*sizeof(Rml::Vertex));
    write_buffer(commands_,geometry.index_buffer,geometry.indices.data(),geometry.indices.size()*sizeof(int));
    uploaded_ += geometry.bytes;
    geometry.uploaded=true;
    if (profile_) geometry_upload_ms_+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
    return true;
}

bool UiRenderer::upload(Texture& texture)
{
    if (texture.texture) return true;
    if (uploaded_>frame_upload_limit || texture.bytes>frame_upload_limit-uploaded_) return false;
    texture.texture = device_->createTexture(nvrhi::TextureDesc().setWidth(texture.width).setHeight(texture.height)
        .setMipLevels(texture.mip_levels).setFormat(nvrhi::Format::RGBA8_UNORM).setIsTypeless(true).setDebugName("UI texture").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(bool(texture.texture), "UI texture allocation failed");
    unsigned width=texture.width, height=texture.height;
    std::size_t offset=0;
    for (unsigned mip=0;mip<texture.mip_levels;++mip) {
        commands_->writeTexture(texture.texture,0,mip,texture.pixels.data()+offset,std::size_t(width)*4);
        offset+=std::size_t(width)*height*4;
        width=std::max(1u,width/2); height=std::max(1u,height/2);
    }
    texture.binding = device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,32))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(0,texture.texture,nvrhi::Format::SRGBA8_UNORM)).addItem(nvrhi::BindingSetItem::Sampler(0,sampler_)),layout_);
    check(bool(texture.binding), "UI texture binding failed");
    uploaded_ += texture.bytes;
    texture.pixels.clear();
    return true;
}

void UiRenderer::RenderGeometry(Rml::CompiledGeometryHandle handle, Rml::Vector2f translation, Rml::TextureHandle texture_handle)
{
    auto* geometry = reinterpret_cast<Geometry*>(handle);
    auto* texture = texture_handle ? reinterpret_cast<Texture*>(texture_handle) : &white_;
    if (!commands_ || !geometry) return;
    int left = 0, top = 0, right = int(width_), bottom = int(height_);
    if (scissor_enabled_) {
        left = std::clamp(scissor_.Left(),0,int(width_)); right = std::clamp(scissor_.Right(),0,int(width_));
        top = std::clamp(scissor_.Top(),0,int(height_)); bottom = std::clamp(scissor_.Bottom(),0,int(height_));
    }
    if (left >= right || top >= bottom) return;
    const auto pipeline = transform_depth_ > 0
        ? (clip_mask_enabled_ ? clipped_depth_pipeline_ : depth_pipeline_)
        : (clip_mask_enabled_ ? clipped_pipeline_ : pipeline_);
    draw_geometry(*geometry,*texture,translation,pipeline,nvrhi::Rect(left,right,top,bottom),stencil_ref_);
}

void UiRenderer::draw_geometry(Geometry& geometry, Texture& texture, Rml::Vector2f translation,
                               nvrhi::IGraphicsPipeline* pipeline, const nvrhi::Rect& clip, uint8_t stencil_ref)
{
    if (!upload(geometry) || !upload(texture)) return;
    const auto viewport = nvrhi::ViewportState().addViewport(nvrhi::Viewport(0.f,float(width_),0.f,float(height_),transform_depth_,transform_depth_))
        .addScissorRect(clip);
    auto state = nvrhi::GraphicsState().setPipeline(pipeline).setFramebuffer(framebuffer_).setViewport(viewport)
        .setDynamicStencilRefValue(stencil_ref).addBindingSet(texture.binding).addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(geometry.vertex_buffer).setSlot(0))
        .setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(geometry.index_buffer).setFormat(nvrhi::Format::R32_UINT).setOffset(0));
    if (pipeline==depth_pipeline_.Get() || pipeline==clipped_depth_pipeline_.Get()) state.addBindingSet(world_binding_);
    // RmlUi transforms the translated vertex: axes*(position+translation)+transform translation.
    const auto& a=transform_axes_;
    const float constants[] = {float(width_),float(height_),
        a[0]*translation.x+a[2]*translation.y+transform_translation_.x,a[1]*translation.x+a[3]*translation.y+transform_translation_.y,
        a[0],a[1],a[2],a[3]};
    commands_->setGraphicsState(state);
    commands_->setPushConstants(constants,sizeof(constants));
    commands_->drawIndexed(nvrhi::DrawArguments().setVertexCount(unsigned(geometry.indices.size())));
    ++draws_;
}

}
