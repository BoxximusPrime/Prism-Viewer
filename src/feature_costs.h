#pragma once
// Settings > Graphics > Feature cost (ui_feature_costs.cpp): what each graphics feature costs the graphics card. While
// the page is open the renderer times its passes every frame (the GpuStage timers of frame_metrics.h, without a
// capture's processor timers) and hands each finished frame to add(), which folds them into half-second means.
// Only the passes a feature adds are counted: what it adds to the shading of the opaque faces stays in `scene`.
#include "frame_metrics.h"
#include <array>
#include <cstdint>

namespace prism::feature_costs {
enum Feature : unsigned {
    // Switched in Settings.
    sun_shadows, projector_shadows, contact_shadows, ambient_occlusion, screen_gi, screen_reflections, reflection_probes, skin,
    volumetric_fog, physical_sky, clouds, water_reflections, temporal_aa, automatic_exposure,
    // Always drawn. `other` is the rest of the renderer's time on the graphics card.
    scene, transparent, water, particles, bloom, depth_of_field, hud, other, feature_count };
inline constexpr unsigned switched_count=scene;

struct Snapshot {
    std::array<float,feature_count> ms{}; // mean per frame, over frames the feature ran in or not
    float total_ms=0;                     // the renderer's whole time on the graphics card per frame
    unsigned frames=0;
    std::uint64_t serial=0;               // bumped by each new mean
};

// The page switches the timing on while it shows; switching clears what was gathered.
void set_active(bool);
bool active();
// Any thread; a finished frame whose passes were timed.
void add(const Metrics&);
Snapshot snapshot();
}
