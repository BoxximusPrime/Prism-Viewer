#include "feature_costs.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>

namespace prism::feature_costs {
namespace {
using Clock=std::chrono::steady_clock;
constexpr auto period=std::chrono::milliseconds(500);
std::atomic<bool> active_{false};
std::mutex mutex_;
std::array<double,feature_count> sums_{};
double total_=0;
unsigned frames_=0;
Clock::time_point started_{};
Snapshot published_;

// One frame's time by feature. Nested stages are taken out of their parents (doc/performance/captures.md).
std::array<double,feature_count> split(const Metrics& m) {
    const auto stage=[&](GpuStage s){return (m.gpu_stages_valid>>s)&1u ? std::max(0.,m.gpu_stages[s]) : 0.;};
    std::array<double,feature_count> f{};
    f[sun_shadows]=stage(prism::shadow_depth);
    f[projector_shadows]=stage(prism::projector_shadow_depth);
    f[contact_shadows]=stage(prism::contact_shadows);
    f[ambient_occlusion]=stage(prism::ambient_occlusion);
    f[screen_gi]=stage(prism::screen_space_gi);
    f[screen_reflections]=stage(prism::screen_space_reflections);
    f[reflection_probes]=stage(prism::probe_capture)+stage(prism::probe_filter);
    f[skin]=stage(prism::skin_diffusion);
    f[volumetric_fog]=stage(prism::volumetric_fog);
    f[physical_sky]=stage(prism::physical_sky);
    f[clouds]=stage(prism::cloud_march)+stage(prism::cloud_composite)+stage(prism::cloud_reflection);
    f[water_reflections]=stage(prism::water_reflection);
    f[temporal_aa]=std::max(0.,stage(prism::taa_resolve)-stage(prism::photo_depth_of_field));
    f[automatic_exposure]=stage(prism::exposure_meter);
    f[scene]=stage(prism::graphics_uploads)+stage(prism::light_culling)+stage(prism::skin_palette_expand)+stage(prism::visibility)+
             stage(prism::impostor_capture)+stage(prism::opaque);
    f[transparent]=std::max(0.,stage(prism::transparent)-stage(prism::water_surface)-stage(prism::cloud_composite));
    f[water]=stage(prism::water_simulation)+stage(prism::water_surface);
    f[particles]=stage(prism::particle_draw);
    f[bloom]=stage(prism::bloom);
    f[depth_of_field]=stage(prism::photo_depth_of_field);
    f[hud]=stage(prism::ui_copy)+(m.ui_gpu_sampled ? std::max(0.,m.ui_gpu_ms) : 0.);
    double known=0;for(unsigned i=0;i<other;++i)known+=f[i];
    f[other]=std::max(0.,m.gpu_renderer_ms-known);
    return f;
}
}

void set_active(bool on) {
    if(active_.exchange(on)==on)return;
    std::lock_guard lock(mutex_);
    sums_={};total_=0;frames_=0;
    const auto serial=published_.serial+1;published_={};published_.serial=serial;
}

bool active() {return active_.load(std::memory_order_relaxed);}

void add(const Metrics& m) {
    if(!active() || !(m.gpu_renderer_ms>0) || !m.gpu_stages_valid)return;
    const auto parts=split(m);
    const auto now=Clock::now();
    std::lock_guard lock(mutex_);
    if(!frames_)started_=now;
    for(unsigned i=0;i<feature_count;++i)sums_[i]+=parts[i];
    total_+=m.gpu_renderer_ms;++frames_;
    if(now-started_<period)return;
    Snapshot s;
    for(unsigned i=0;i<feature_count;++i)s.ms[i]=float(sums_[i]/frames_);
    s.total_ms=float(total_/frames_);s.frames=frames_;s.serial=published_.serial+1;
    published_=s;sums_={};total_=0;frames_=0;
}

Snapshot snapshot() {std::lock_guard lock(mutex_);return published_;}
}
