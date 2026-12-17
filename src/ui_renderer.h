#pragma once

#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/Decorator.h>
#include <nvrhi/nvrhi.h>
#include "memory_budget.h"
#include "texture_decode.h"

#include <cstddef>
#include <cstdint>
#include <array>
#include <filesystem>
#include <memory>
#include <vector>
#include <unordered_map>

namespace prism {

class UiFadeInstancer final : public Rml::DecoratorInstancer {
public:
    UiFadeInstancer();
    Rml::SharedPtr<Rml::Decorator> InstanceDecorator(const Rml::String&, const Rml::PropertyDictionary&,
                                                   const Rml::DecoratorInstancerInterface&) override;
private:
    Rml::PropertyId color_;
};

class UiGlassInstancer final : public Rml::DecoratorInstancer {
public:
    UiGlassInstancer();
    Rml::SharedPtr<Rml::Decorator> InstanceDecorator(const Rml::String&, const Rml::PropertyDictionary&,
                                                   const Rml::DecoratorInstancerInterface&) override;
private:
    Rml::PropertyId tint_, edge_, shadow_, softness_, offset_x_, offset_y_, blur_;
};

class UiRenderer final : public Rml::RenderInterface {
public:
    UiRenderer(nvrhi::IDevice* device, const nvrhi::FramebufferInfo& framebuffer, std::filesystem::path asset_root);
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;
    Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> pixels, Rml::Vector2i dimensions) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;
    void EnableScissorRegion(bool enabled) override;
    void SetScissorRegion(Rml::Rectanglei region) override;
    void EnableClipMask(bool enabled) override;
    void RenderToClipMask(Rml::ClipMaskOperation operation, Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation) override;
    void SetTransform(const Rml::Matrix4f* transform) override;
    Rml::CompiledShaderHandle CompileShader(const Rml::String& name, const Rml::Dictionary& parameters) override;
    void RenderShader(Rml::CompiledShaderHandle shader, Rml::CompiledGeometryHandle geometry,
                      Rml::Vector2f translation, Rml::TextureHandle texture) override;
    void ReleaseShader(Rml::CompiledShaderHandle shader) override;

    void begin(nvrhi::ICommandList* commands, nvrhi::IFramebuffer* framebuffer, unsigned width, unsigned height,
               nvrhi::ITexture* scene, nvrhi::ITimerQuery* blur_timer, bool blur_enabled, bool opaque, bool profile=false);
    void end();
    bool blurred() const { return blur_prepared_; }
    unsigned glass_draws() const { return glass_draws_; }
    unsigned draws() const { return draws_; }
    unsigned geometry_allocations() const {return geometry_allocations_;}
    unsigned geometry_reuses() const {return geometry_reuses_;}
    std::uint64_t geometry_pool_bytes() const {return geometry_pool_bytes_;}
    std::size_t geometry_pool_budget() const {return geometry_pool_limit;}
    double geometry_upload_ms() const {return geometry_upload_ms_;}
    std::size_t geometry_upload_bytes() const {return uploaded_;}
    std::uint64_t blur_bytes() const { return blurred_ ? std::uint64_t(blur_width_)*blur_height_*16 : 0; }
    bool valid_image(const std::filesystem::path& path) const;
    // Pictures made while running (tiles, portraits, thumbnails), shown by <img src="name">. Removing one, or setting
    // a different picture under its name, also frees the texture RmlUi cached for it.
    void set_avatar_image(const std::string& name, std::shared_ptr<const texture::Image> image);
    void clear_avatar_images();
    void remove_avatar_image(const std::string& name);
    std::size_t texture_bytes() const {return texture_bytes_;}
    std::size_t texture_budget() const {return texture_limit;}
    // Exact transparency's lists for the frame drawn next, which dim world-placed text behind blended faces. projection:
    // the camera projection's x and y scales and its two depth terms (camera_projection); scale: list pixels per window pixel.
    void set_world_lists(nvrhi::ITexture* heads, nvrhi::IBuffer* nodes, const std::array<float,4>& projection, const std::array<float,2>& scale);

private:
    std::array<float,4> transform_axes_{1.f,0.f,0.f,1.f};
    Rml::Vector2f transform_translation_{};
    float transform_depth_=0;
    // Mirrors shaders/ui.hlsl's WorldLists.
    struct WorldLists { float projection[4]{}; float scale[2]{}; float unused[2]{}; };
    WorldLists world_{};
    nvrhi::ITexture* world_heads_=nullptr;
    nvrhi::IBuffer* world_nodes_=nullptr;
    const void* bound_heads_=nullptr;
    const void* bound_nodes_=nullptr;
    bool no_heads_written_=false;
    struct Glass {
        std::array<float,4> bounds, radii, tint, edge;
        float opacity, density, shadow, softness;
        Rml::Vector2f shadow_offset;
        bool wide = false; // the wider blur (blur 2 in the decorator)
    };
    void prepare_blur(bool wide);
    void blur_half();
    void blur_wide();
    struct Geometry {
        std::vector<Rml::Vertex> vertices;
        std::vector<int> indices;
        nvrhi::BufferHandle vertex_buffer, index_buffer;
        std::size_t bytes = 0;
        std::size_t hash = 0, references = 1;
        bool cached = false, uploaded = false;
    };
    struct Texture {
        std::vector<Rml::byte> pixels;
        nvrhi::TextureHandle texture;
        nvrhi::BindingSetHandle binding;
        unsigned width = 0, height = 0, mip_levels = 1;
        std::size_t bytes = 0;
    };
    void draw_geometry(Geometry& geometry, Texture& texture, Rml::Vector2f translation,
                       nvrhi::IGraphicsPipeline* pipeline, const nvrhi::Rect& clip, uint8_t stencil_ref);
    bool upload(Geometry& geometry);
    bool upload(Texture& texture);
    void build_mips(Texture& texture);
    bool decode_image(const std::filesystem::path& path, std::vector<Rml::byte>& pixels, Rml::Vector2i& dimensions) const;
    Rml::TextureHandle create_texture(Rml::Span<const Rml::byte> pixels, Rml::Vector2i dimensions, bool budgeted);
    Rml::TextureHandle empty_texture(Rml::Vector2i& dimensions, const std::string& name, const Rml::String& source);
    void remember_picture(const std::string& name, const Rml::String& source);
    void release_pictures(const std::string& name);
    std::unordered_multimap<std::size_t,Geometry*> geometry_cache_;
    std::vector<std::unique_ptr<Geometry>> geometry_pool_;
    std::uint64_t geometry_pool_bytes_=0;
    unsigned geometry_allocations_=0,geometry_reuses_=0;
    double geometry_upload_ms_=0;
    bool profile_=false;

    nvrhi::IDevice* device_;
    std::filesystem::path asset_root_;
    std::unordered_map<std::string,std::shared_ptr<const texture::Image>> avatar_images_;
    // The sources RmlUi caches each named picture's texture under: the document's folder joined with the name, or the
    // name alone for src="/name". Rml::ReleaseTexture frees nothing unless it is given exactly that.
    std::unordered_multimap<std::string,std::string> picture_sources_;
    nvrhi::ShaderHandle vs_, ps_, world_ps_;
    nvrhi::BindingLayoutHandle world_layout_;
    nvrhi::BufferHandle world_constants_, no_nodes_;
    nvrhi::TextureHandle no_heads_;
    nvrhi::BindingSetHandle world_binding_;
    nvrhi::InputLayoutHandle input_;
    nvrhi::BindingLayoutHandle layout_;
    nvrhi::GraphicsPipelineHandle pipeline_, depth_pipeline_, clipped_pipeline_, clipped_depth_pipeline_;
    nvrhi::GraphicsPipelineHandle set_mask_pipeline_, intersect_mask_pipeline_;
    bool clip_mask_enabled_ = false;
    uint8_t stencil_ref_ = 0;
    nvrhi::ShaderHandle down_cs_, blur_h_cs_, blur_v_cs_, glass_vs_, glass_ps_;
    nvrhi::BindingLayoutHandle blur_layout_, glass_layout_;
    nvrhi::ComputePipelineHandle down_pipeline_, blur_h_pipeline_, blur_v_pipeline_;
    nvrhi::GraphicsPipelineHandle glass_pipeline_, clipped_glass_pipeline_;
    nvrhi::TextureHandle blurred_, blur_temp_;
    nvrhi::BindingSetHandle down_binding_, blur_h_binding_, blur_v_binding_, glass_binding_;
    // The wider blur, made only when glass asks for it: the half-size blur halved again and blurred once more, at a
    // quarter of the window's size, about twice as wide.
    nvrhi::TextureHandle wide_, wide_temp_;
    nvrhi::BindingSetHandle wide_down_binding_, wide_h_binding_, wide_v_binding_, wide_glass_binding_;
    bool wide_prepared_ = false;
    nvrhi::ITexture* blur_source_ = nullptr;
    unsigned blur_width_ = 0, blur_height_ = 0;
    nvrhi::SamplerHandle sampler_;
    Texture white_;
    nvrhi::ICommandList* commands_ = nullptr;
    nvrhi::IFramebuffer* framebuffer_ = nullptr;
    nvrhi::ITexture* scene_ = nullptr;
    nvrhi::ITimerQuery* blur_timer_ = nullptr;
    bool blur_enabled_ = true, opaque_ = false, blur_prepared_ = false;
    unsigned glass_draws_ = 0;
    unsigned width_ = 0, height_ = 0, draws_ = 0;
    std::size_t geometry_bytes_ = 0, texture_bytes_ = 0, uploaded_ = 0;
    memory::Account memory_{memory::Pool::ui};
    std::size_t geometry_limit=0,geometry_pool_limit=0,texture_limit=0,frame_upload_limit=0;
    void refresh_limits();
    bool scissor_enabled_ = false;
    Rml::Rectanglei scissor_;
};

}
