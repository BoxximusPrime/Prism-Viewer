#pragma once
#include "view_distance.h"
#include "water_settings.h"
#include "bloom_settings.h"
#include "hdr_settings.h"
#include "probe_settings.h"
#include "depth_of_field_settings.h"
#include "motion_blur_settings.h"
#include "sun_flare_settings.h"
#include "post_settings.h"
#include "ambient_occlusion_settings.h"
#include "screen_space_settings.h"
#include "shadow_settings.h"
#include "skin_settings.h"
#include "hair_settings.h"
#include "avatar_physics_settings.h"
#include "volumetric_fog_settings.h"
#include "cloud_settings.h"
#include "physical_sky_settings.h"
#include "rez_settings.h"
#include "transparency_settings.h"
#include "lighting_preset.h"
#include <array>
#include <algorithm>
#include <span>

namespace prism {
inline constexpr std::array<float,9> draw_distance_choices{32,64,96,128,192,256,320,384,512};
inline constexpr std::array<float,4> detail_choices{.5f,1,2,4};
inline constexpr std::array<float,9> full_avatar_choices{0,1,4,8,12,16,24,32,64};
// Milliseconds between the frames that take objects joining and leaving the scene (WorldScene::membership_cadence).
inline constexpr std::array<float,4> scene_batch_choices{0,50,100,200};
// GiB the asset cache on disk may hold.
inline constexpr std::array<float,6> asset_cache_choices{2,4,8,16,32,64};
// Settings > Graphics > Resolution: the share of the window's width and height the scene is drawn at.
inline constexpr std::array<float,4> resolution_scale_choices{.75f,.67f,.58f,.5f};
// Settings > Graphics > Resolution: frame generation's maker. 0 AMD FSR; 2 to 6 NVIDIA DLSS at that many frames shown per drawn.
inline constexpr std::array<float,5> frame_generator_choices{0,2,3,4,6};
// Settings > Performance > Frame: the most frames a second drawn with the window in front, and behind other windows. Zero is no limit.
inline constexpr std::array<float,8> foreground_fps_choices{0,30,60,90,120,144,165,240};
inline constexpr std::array<float,6> background_fps_choices{0,5,10,15,30,60};
// What this GPU can run of the NVIDIA and optional features Settings offers (Renderer::graphics_support). DLSS counts as
// available on NVIDIA until its runtime has been tried and refused; dlss_frames_max is how many frames DLSS frame
// generation can add to each drawn one (0: none).
struct GraphicsSupport {bool dlss=false;unsigned dlss_frames_max=0;bool variable_rate_shading=false;bool operator==(const GraphicsSupport&) const=default;};
struct GraphicsSettings {
    float draw_distance=default_draw_distance,object_detail=4,avatar_detail=4;
    WaterSettings water;
    BloomSettings bloom;
    HdrSettings hdr; // Settings > Graphics > HDR
    float max_full_avatars=12; // Zero means unlimited; self is always full geometry.
    float scene_batch_ms=100; // Zero takes every arrival and departure in the frame it comes.
    float foreground_fps=0,background_fps=15;
    float asset_cache_gib=16; // The most the asset cache on disk may hold (streaming::set_asset_cache_limit).
    bool sun_shadows=true,reflection_probes=true,automatic_exposure=true,vsync=true;
    ShadowSettings shadows; // Filtering and contact shadows; only with sun shadows on.
    ProbeSettings probes; // What reflection probes draw and how often; only with reflection probes on.
    AmbientOcclusionSettings ambient_occlusion;
    // Light found on screen: bounced between nearby surfaces (off by default), and reflected by smooth ones (on).
    ScreenGISettings screen_gi;
    ScreenReflectionSettings screen_reflections;
    SkinSettings skin; // Light scattering inside avatar skin.
    HairSettings hair; // Highlights along avatar hair, and light through it.
    AvatarPhysicsSettings avatar_physics; // Body physics on avatars.
    VolumetricFogSettings volumetric_fog; // The region's haze shadowed by the sun's shadows.
    // The experimental physical sky in place of Second Life's, from the sky's own values (doc/environment-settings.md,
    // section 21).
    bool physical_sky=true;
    // Clouds from the sky's own cloud values: off, Second Life's flat layer or volumetric (the default).
    CloudSettings clouds;
    PhysicalSkySettings physical_sky_look; // how the physical sky looks; Settings > Graphics > Physical sky
    RezSettings rez; // how faces look while their textures load, and how the textures arrive
    DepthOfFieldSettings depth_of_field; // how photo mode's depth of field is drawn; Settings > Graphics > Depth of field
    MotionBlurSettings motion_blur; // Settings > Graphics > Motion blur; turns temporal antialiasing on for its motion
    SunFlareSettings sun_flare; // Settings > Graphics > Post processing
    PostSettings post; // chromatic aberration and vignette, in the same place
    TransparencySettings transparency; // a diagnostic: classes of blended face the main view leaves out
    bool temporal_aa=false;
    // NVIDIA DLSS in place of temporal antialiasing's resolve (Renderer::set_dlss), at the scene's resolution scale (DLAA
    // without scaling). Temporal antialiasing runs where the GPU has no DLSS.
    bool dlss=true;
    float taa_sharpen=1.f; // Strength of the sharpening after temporal antialiasing, 0 to 1.
    // The scene drawn at resolution_scale of the window's size and brought back up by temporal antialiasing,
    // which runs whenever this is on.
    bool resolution_scaling=false;
    float resolution_scale=.75f;
    // AMD FSR frame generation (Renderer::set_frame_generation): a generated frame shown between each two drawn. Only
    // with temporal antialiasing or resolution scaling.
    bool frame_generation=false;
    // Which (frame_generator_choices); DLSS falls back to FSR where it cannot run.
    float frame_generator=2;
    // Variable-rate shading of the opaque faces (Renderer::set_variable_rate_shading): a tile is shaded at half rate
    // across or down where the last frame's neighbouring pixels differed on average by less than the threshold, in
    // shown brightness from 0 to 1.
    bool variable_rate_shading=false;
    float shading_rate_threshold=.02f;
    // World menu. Empty follows the region's environment; a preset shows a moment of the default day.
    std::optional<lighting::Preset> time_of_day;
    // The World menu's time slider: a point of the day cycle, 0 to 1, in place of the time of day. Not saved.
    std::optional<float> day_position;
    // The sun held at this compass heading (0 north, 90 east) and elevation, in degrees, whatever the sky; both or
    // neither. For agents and test scenes (doc/test-scenes.md); not in Settings, not saved.
    std::optional<float> sun_heading,sun_elevation;
    bool operator==(const GraphicsSettings&) const = default;
};
// The Graphics settings chosen from a list (Settings > Graphics), with the preference key each is saved under.
struct GraphicsChoice {const char* control;const char* key;float GraphicsSettings::*member;float fallback;std::span<const float> choices;};
inline constexpr GraphicsChoice graphics_choices[]{
    {"draw-distance","graphics.draw_distance",&GraphicsSettings::draw_distance,default_draw_distance,draw_distance_choices},
    {"object-detail","graphics.object_detail",&GraphicsSettings::object_detail,4,detail_choices},
    {"avatar-detail","graphics.avatar_detail",&GraphicsSettings::avatar_detail,4,detail_choices},
    {"max-full-avatars","graphics.max_full_avatars",&GraphicsSettings::max_full_avatars,12,full_avatar_choices},
    {"scene-batch","graphics.scene_batch_ms",&GraphicsSettings::scene_batch_ms,100,scene_batch_choices},
    {"asset-cache","graphics.asset_cache_gib",&GraphicsSettings::asset_cache_gib,16,asset_cache_choices},
    {"foreground-fps","graphics.foreground_fps",&GraphicsSettings::foreground_fps,0,foreground_fps_choices},
    {"background-fps","graphics.background_fps",&GraphicsSettings::background_fps,15,background_fps_choices},
    {"resolution-scale","graphics.resolution_scale",&GraphicsSettings::resolution_scale,.75f,resolution_scale_choices},
    {"frame-generator","graphics.frame_generator",&GraphicsSettings::frame_generator,2,frame_generator_choices}
};
inline float graphics_choice(const GraphicsChoice& choice,float value) {
    return std::find(choice.choices.begin(),choice.choices.end(),value)!=choice.choices.end() ? value : choice.fallback;
}
}
