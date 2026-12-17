#pragma once
#include "scene.h"
#include "scene_lighting.h"
#include <nvrhi/nvrhi.h>
#include <optional>
#include <span>

namespace prism {
inline constexpr unsigned max_reflection_probes=16,probe_resolution=128,probe_mips=8;
struct GpuProbe {
    DirectX::XMFLOAT4 position_radius,axis_x,axis_y,axis_z,params;
};
// One face per frame, with a private staging cube. As in SL, a probe is captured in two passes of
// six faces: the first, lit by direct light only, gives its irradiance; the second, lit as the main
// view is (including that irradiance), gives its radiance. The probe becomes visible after both.
class ReflectionProbes {
public:
    struct Capture {SceneProbe probe; unsigned slot,face; std::optional<std::uint64_t> revision; bool radiance=false;};
    explicit ReflectionProbes(nvrhi::IDevice* device);
    std::optional<Capture> begin(std::span<const SceneProbe>,const DirectX::XMFLOAT3& camera,
                                 std::uint64_t epoch,bool automatic,double seconds,std::optional<std::uint64_t> revision = {},float draw_distance=default_draw_distance,float dynamic_interval=.1f);
    // The ready probes. `capturing` adds the probe in its radiance pass, whose irradiance is new.
    // `sky_ambiance`: the sky's reflection_probe_ambiance, which every probe's ambient light takes at least.
    unsigned constants(std::span<GpuProbe> output,float sky_ambiance,bool capturing=false) const;
    // `physical` holds the physical sky's lookup values (scene.hlsl's physicalSun, physicalMoon,
    // physicalSunSource, physicalMoonSource, physicalRayleigh) when the environment's sky is physical.
    void sky(nvrhi::ICommandList*,const Capture&,const lighting::Environment&,std::span<const DirectX::XMFLOAT4,5> physical);
    // The physical sky's sky-view table and summary (physical_sky.hlsl), read by the sky pass; before any capture.
    void set_physical_sky(nvrhi::ITexture* view,nvrhi::IBuffer* summary) {physical_view_=view;physical_summary_=summary;}
    void finish_face(nvrhi::ICommandList*,const Capture&);
    nvrhi::ITexture* radiance() const {return radiance_;}
    nvrhi::ITexture* irradiance() const {return irradiance_;}
    nvrhi::ITexture* depth() const {return depth_;}
    nvrhi::IFramebuffer* framebuffer(unsigned face) const {return faces_[face];}
    unsigned ready_count() const;
    std::uint64_t completed_captures() const {return completed_captures_;}
    static DirectX::XMMATRIX view(const Capture&);
    static DirectX::XMFLOAT3 direction(unsigned face);
private:
    void allocate();
    nvrhi::IDevice* device_;
    // `moved` is where the automatic probe is to be captured next, once the camera has left it behind;
    // `probe` stays where the capture it shows was taken until that one is done.
    struct Slot {std::optional<SceneProbe> probe,moved; bool ready=false; double updated=-1e30; std::optional<std::uint64_t> revision;};
    std::array<Slot,max_reflection_probes> slots_;
    std::optional<Capture> capture_;
    std::uint64_t epoch_=0;
    float draw_distance_=default_draw_distance;
    std::uint64_t completed_captures_=0;
    double now_=0;
    double dynamic_started_=-1e30; // When the last capture of a ready probe that holds avatars began (begin).
    nvrhi::TextureHandle radiance_,irradiance_,staging_,depth_;
    std::array<nvrhi::FramebufferHandle,6> faces_;
    nvrhi::BindingLayoutHandle filter_layout_,sky_layout_;
    nvrhi::BufferHandle constants_;
    nvrhi::SamplerHandle sampler_;
    nvrhi::ComputePipelineHandle filter_;
    nvrhi::GraphicsPipelineHandle sky_;
    nvrhi::BindingSetHandle sky_binding_;
    nvrhi::TextureHandle physical_view_;
    nvrhi::BufferHandle physical_summary_;
    std::array<nvrhi::BindingSetHandle,probe_mips+1> filter_bindings_;
    std::array<nvrhi::BindingSetHandle,probe_mips-1> downsample_bindings_;
};
}
