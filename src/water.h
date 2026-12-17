#pragma once
#include "scene.h"
#include "camera.h"
#include "water_settings.h"
#include <nvrhi/nvrhi.h>
#include <array>
#include <filesystem>
#include <span>
namespace prism {
// Flat region water. Simulation textures affect optics only.
class WaterRenderer {
public:
    explicit WaterRenderer(nvrhi::IDevice*);
    void clear_terrain();
    void terrain(const MeshData&);
    // `wakes`: what stands in the surface this frame (at most water_wake_limit are taken). `look`: what the region's own
    // water makes of `settings` and of the surface (water_look).
    void prepare(nvrhi::ICommandList*,const Camera&,DirectX::FXMMATRIX view_projection,double seconds,float height,
                 nvrhi::IFramebuffer*,nvrhi::IBindingLayout* lighting,nvrhi::IBindingLayout* shadows,const WaterSettings& settings = {},
                 std::span<const WaterWake> wakes = {},const WaterLook& look = {});
    void sky(nvrhi::ICommandList*,nvrhi::IFramebuffer*,nvrhi::IBindingSet* lighting,nvrhi::IBindingSet* shadows);
    // The planar reflection: `picture` holds the scene mirrored in the water plane, as `view_projection`
    // (world to its clip space) saw it; null when there is none. Before prepare().
    void reflection(nvrhi::ITexture* picture,DirectX::FXMMATRIX view_projection);
    // The sky behind that mirrored scene, drawn into `area` of its target ahead of the scene. `scene` is
    // the main view's target, for the pipelines; `eye` is the mirrored eye.
    void reflection_sky(nvrhi::ICommandList*,nvrhi::IFramebuffer* target,nvrhi::IFramebuffer* scene,const nvrhi::Rect& area,DirectX::FXMMATRIX view_projection,
                        const DirectX::XMFLOAT3& eye,float height,nvrhi::IBindingLayout* lighting_layout,nvrhi::IBindingLayout* shadows_layout,
                        nvrhi::IBindingSet* lighting,nvrhi::IBindingSet* shadows);
    // Before that sky: where in the target nothing need be drawn. Its depth is brought to the front wherever
    // the main view, as drawn so far into `scene`, shows no water at or near the matching place on the screen
    // (the picture is the main view `margin` times wider; water past `reach` metres reflects nothing).
    void reflection_mask(nvrhi::ICommandList*,nvrhi::IFramebuffer* target,nvrhi::IFramebuffer* scene,const nvrhi::Rect& area,DirectX::FXMMATRIX main_view_projection,
                         const DirectX::XMFLOAT3& main_eye,float height,float margin,float reach,nvrhi::IBindingLayout* lighting_layout,nvrhi::IBindingLayout* shadows_layout,
                         nvrhi::IBindingSet* lighting,nvrhi::IBindingSet* shadows);
    // The picture is drawn: the surface reads it from here on. After prepare(), whose values the two passes above replaced.
    void reflection_done(nvrhi::ICommandList*,nvrhi::IFramebuffer* scene,nvrhi::ITexture* picture,DirectX::FXMMATRIX view_projection);
    void surface(nvrhi::ICommandList*,nvrhi::IFramebuffer*,nvrhi::IBindingSet* lighting,nvrhi::IBindingSet* shadows);
    // After surface(): draws nothing, and passes a pixel wherever water near enough to reflect the scene
    // was in view before the surface was drawn, for the caller's query to count.
    void showing(nvrhi::ICommandList*,nvrhi::IFramebuffer*,nvrhi::IBindingSet* lighting,nvrhi::IBindingSet* shadows);
    // Where the waves gather the sun's light at the depth they focus it best, with mips for the blur of greater
    // depths. Remade by prepare(); red, about 1 on average. A tile 16 m a side at caustic size 1, whatever the
    // waves' scale: tied to it, small waves drew the net in cells of a hand's width.
    nvrhi::ITexture* caustics() const {return caustics_;}
    // The main view's depth as it was before surface() drew the water (the exposure meter's, exposure.hlsl).
    nvrhi::ITexture* scene_depth() const {return depth_;}
    static float caustic_tile(const WaterSettings& settings) {return 16*bounded_water_settings(settings).caustic_size;}
    // Builds the pipelines the passes above make on first use, for targets of these formats.
    void warm(nvrhi::IFramebuffer* scene,nvrhi::IFramebuffer* temporal,nvrhi::IBindingLayout* lighting,nvrhi::IBindingLayout* shadows);
private:
    void targets(nvrhi::IFramebuffer*);
    void pipelines(nvrhi::IFramebuffer*,nvrhi::IBindingLayout* lighting,nvrhi::IBindingLayout* shadows);
    void reflection_pipelines(nvrhi::IFramebuffer*,nvrhi::IBindingLayout* lighting,nvrhi::IBindingLayout* shadows);
    void temporal_pipeline(nvrhi::IFramebuffer*);
    nvrhi::IGraphicsPipeline* showing_pipeline(nvrhi::IFramebuffer*);
    // The frame's constants (water.hlsl WaterFrame), kept so that they can be written again.
    // region and turn last, so that older code under newer shaders leaves turn.z zero: Prism's own surface.
    struct Frame {DirectX::XMFLOAT4X4 inverse,view_projection;DirectX::XMFLOAT4 eye,viewport,waves,optics,effects;DirectX::XMFLOAT4X4 reflection;DirectX::XMFLOAT4 reflection_state,wake,wake_look,region,turn;};
    Frame frame_{};
    // The wakes (water_wake.hlsl): a square of the surface wake_side metres across, a little ahead of the eye,
    // stepped on the water's clock from one state texture into the other. It runs only while something stands
    // in the surface near the eye and for a while after, and starts from still water each time.
    static constexpr unsigned wake_texels=1024,wake_mips=6;
    static constexpr float wake_side=64;
    // Fills the frame's wake values; `elapsed` is the water clock's seconds since the last frame.
    void step_wakes(nvrhi::ICommandList*,const Camera&,float height,double elapsed,const WaterSettings&,std::span<const WaterWake>,Frame&);
    nvrhi::TextureHandle wake_[2],wake_surface_;
    nvrhi::BufferHandle wake_constants_;
    nvrhi::BindingLayoutHandle wake_layout_;
    nvrhi::BindingSetHandle wake_bindings_[2];
    std::array<nvrhi::BindingSetHandle,wake_mips-1> wake_mip_bindings_;
    nvrhi::ComputePipelineHandle wake_step_;
    int wake_origin_[2]{};unsigned wake_target_=0;
    double wake_quiet_=0;float wake_height_=0;
    bool wake_live_=false,wake_fresh_=true;
    nvrhi::IDevice* device_;
    std::array<float,512*512> heights_;
    bool terrain_dirty_=true;
    double wave_time_=0,caustic_time_=0,last_seconds_=-1; // the waves' and the caustics' clocks, which wrap at 1200 s
    unsigned width_=0,height_=0;
    nvrhi::TextureHandle color_,depth_,terrain_,waves_,ripples_,fft_[2],caustics_;
    nvrhi::BufferHandle constants_;
    nvrhi::SamplerHandle clamp_,wrap_;
    nvrhi::BindingLayoutHandle layout_,fft_layout_;
    nvrhi::BindingSetHandle binding_,fft_bindings_[2],resolve_binding_,ripple_binding_;
    // The planar reflection's picture and its matrix; capture_binding_ is binding_ without the picture,
    // for drawing into it.
    nvrhi::TextureHandle reflection_;nvrhi::ITexture* bound_reflection_=nullptr;
    DirectX::XMFLOAT4X4 reflection_view_projection_{};
    nvrhi::BindingSetHandle capture_binding_;
    std::array<nvrhi::BindingSetHandle,8> mip_bindings_,ripple_mip_bindings_;
    std::array<nvrhi::BindingSetHandle,9> caustic_mip_bindings_;
    nvrhi::BindingSetHandle caustic_binding_;
    nvrhi::ComputePipelineHandle spectrum_,transform_,resolve_,mip_,caustic_;
    nvrhi::GraphicsPipelineHandle sky_,surface_,temporal_surface_,mask_,reflection_sky_,showing_,temporal_showing_;
};
}
