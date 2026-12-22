#pragma once
#include "view_distance.h"

#include "lighting_preset.h"
#include "scene.h"
#include <functional>
#include <optional>
#include <span>

namespace prism::lighting {
inline constexpr std::size_t max_lights=128, max_projector_maps=32;

// The experimental physical sky (doc/environment-settings.md, section 21): an Earth-sized planet with
// Rayleigh, Mie and ozone layers whose strengths and colours come from the sky's own haze values
// (sky_lighting.cpp, physical_atmosphere). Metres throughout.
inline constexpr float physical_ground_radius=6360000,physical_top_radius=6460000,physical_rayleigh_height=8000,physical_mie_height=1200;
inline constexpr float physical_ozone_centre=25000,physical_ozone_half_width=15000;
inline constexpr DirectX::XMFLOAT3 physical_ozone{.650e-6f,1.881e-6f,.085e-6f}; // absorption per metre at the layer's peak
// haze_horizon at which the haze is all there: below it there is proportionally less haze in the sky.
inline constexpr float physical_colour_reference=.5f;
// The share of the haze's extinction that scatters; the Rayleigh layer scatters all of what it stops.
inline constexpr float physical_mie_albedo=.95f;
// Light on surfaces counts a quarter of the haze's extinction, as Second Life does: most of what the haze
// scatters goes forward and still lands near the beam. The sky's tables use all of it.
inline constexpr float physical_surface_mie_share=.25f;
// The moon as a source for the sky, relative to the sun: Second Life's 0.7 for moonlight in the sky, times
// about the ratio of full moonlight to sunlight.
inline constexpr float physical_moon_source=.7f*2.5e-6f;
// The gain on the physical sky in absolute mode: the matched gain the default day's midday asks for
// (32.25 with the camera 40 m above the water, 2026-11-14).
inline constexpr float physical_absolute_gain=32;
struct PhysicalAtmosphere {
    // The sky's tables, per metre at sea level: Rayleigh extinction (all of it scatters), tinted by
    // blue_horizon's hue; the haze's extinction, of which physical_mie_albedo scatters; and how strongly the
    // haze scatters forward (Henyey-Greenstein g, from the glow).
    DirectX::XMFLOAT3 rayleigh{};
    float mie=0,mie_g=.8f;
    // Light on surfaces: Second Life's own optical depths, untinted (Rayleigh, then the whole haze).
    DirectX::XMFLOAT3 surface_rayleigh{};
    float surface_mie=0;
    // Linear brightness of the sun and the moon as sources for the sky, per unit of what the tables hold.
    DirectX::XMFLOAT3 sun_source{},moon_source{};
    DirectX::XMFLOAT3 sun{},moon{}; // unit directions toward them in render space, whether or not they are up
    bool absolute=false; // a fixed gain instead of one matched to Second Life's sky
    // The look (physical_sky_settings.h, which has the meanings): applied on the GPU by the summary pass and the
    // lookup (shaders/physical_sky.hlsl, physical_sky.hlsli), and the share of the camera's height the sky uses.
    float colour_match=1,highlight_start=.47f,highlight_strength=.25f,highlight_whitening=1.4f;
    float sun_core=.2f,sun_core_g=.98f,glow_strength=1,altitude_effect=1;
    // Ozone's share of Earth's layer, from how blue the sky's air is: in the tables times the Ozone setting,
    // and as it is in the light on surfaces.
    float ozone=1,surface_ozone=1;
    // How many times the haze toward surfaces is thickened (scene.hlsl, physical_haze; the fog volume): at the
    // ground as thick as the region's own fog, by the share the Region's fog setting asks for.
    float fog_scale=1;
};
// A Second Life sky's own values, for the sky, ambient light and haze
// (doc/environment-settings.md, sections 3.7 and 16). Off by default, so
// renderer fixtures keep the gradient sky and plain lighting.
struct Atmosphere {
    bool enabled=false;
    // Pre-PBR sky: no reflection_probe_ambiance. Lit with Second Life's classic recombination.
    bool classic=false;
    float probe_ambiance=0; // the sky's reflection_probe_ambiance (zero for classic skies)
    float hdr_scale=1;      // sky_hdr_scale: 1 for classic skies, 2*sqrt(gamma) otherwise
    float gamma=1;          // the sky's gamma, which curves the final picture when legacy_gamma (tonemap.hlsl)
    // No probe ambiance, not even one fading out toward a pre-PBR sky: the final picture is curved by gamma
    // and has no tone curve (pipeline.cpp, legacy_gamma).
    bool legacy_gamma=false;
    // The light's colour as stored (sunlight_color, which the moon shares), for the sky and haze;
    // zero when neither body is up.
    DirectX::XMFLOAT3 light_color{};
    // The light as Second Life's surfaces get it, before conversion to linear: the colour divided
    // by its largest channel when that exceeds 1, then attenuated through the atmosphere.
    DirectX::XMFLOAT3 sunlit{};
    float glow_factor=0; // 1 with the sun up, moon_brightness/4 with only the moon, else 0
    bool sun_up=false;   // the light is the sun (the sky dims moonlight to 70%)
    DirectX::XMFLOAT3 ambient{},blue_density{},blue_horizon{};
    float haze_density=0,haze_horizon=0,density_multiplier=0,distance_multiplier=0,max_y=0;
    float glow_size=0,glow_focus=0,cloud_shadow=0;
    // Automatic exposure bounds (section 16.5): fixed at 1 for classic skies.
    float exposure_min=.5f,exposure_max=2;
    // The sun, moon and stars as drawn (section 16.4): unit directions toward the sun and the moon in
    // render space, whether or not they are up, and the sky's settings for them.
    DirectX::XMFLOAT3 sun_body{},moon_body{};
    float sun_scale=1,moon_scale=1,moon_brightness=0,star_brightness=0;
    // The experimental physical sky in place of Second Life's (section 21): when set, the sky comes from
    // the physical tables and `sunlit` from the physical transmittance toward the light.
    bool physical=false;
    PhysicalAtmosphere physical_values{};
};
struct Environment {
    // sun_direction points toward the one directional light: the sun, or the
    // moon while the sun is below the horizon (see light_direction).
    // sun_color is the directional irradiance divided by pi, matching the
    // renderer's direct-light convention; the sky fields are radiance.
    DirectX::XMFLOAT3 sun_direction, sun_color, horizon, zenith, ground;
    // A region's sky as the probes' irradiance pass sees it (no ambient light, blue_horizon and blue_density
    // grey), around the horizon, overhead and below it like the three above: a PBR-era sky's ambient light
    // where no probe capture reaches (scene.hlsl, diffuse_sky).
    DirectX::XMFLOAT3 irradiance_sky[3]{};
    // Sunlight on surfaces in the probes' irradiance pass (atmosphere sunlit and the linear sun colour): Second
    // Life's attenuation with blue_density grey, as it greys its blues for every shader in that pass.
    DirectX::XMFLOAT3 irradiance_sunlit{},irradiance_sun_color{};
    // Under the physical sky with the sun down: how much of the irradiance pass's sky is lit by the sun just below the
    // horizon and how much by the moon, and the sun's colour as stored (ReflectionProbes::sky).
    float twilight_sun=0,twilight_moon=1;
    DirectX::XMFLOAT3 twilight_light{};
    Atmosphere atmosphere{};
};
// Unit directions toward the sun and moon in render space (Y up).
struct SkyBodies { DirectX::XMFLOAT3 sun, moon; };
SkyBodies preset_bodies(Preset);
// Second Life's rule: the sun if it is at or above the horizon, otherwise the
// moon if it is, otherwise straight down. There is no blend at the switch.
DirectX::XMFLOAT3 light_direction(const SkyBodies&);
// Second Life directions (x east, y north, z up) in render space.
SkyBodies from_second_life(const std::array<float,3>& sun,const std::array<float,3>& moon);
// midday_environment() with the light moved to the sun or moon. Colour and sky
// radiance stay at midday until the sky's own values drive them.
Environment light_environment(const SkyBodies&);
// light_environment for a preset. Midday returns midday_environment() unchanged.
Environment preset_environment(Preset);
// Single Rayleigh scatter in a plane-parallel atmosphere. Solar input is the
// direct irradiance at the observer divided by pi, not the flux above the
// atmosphere. Direction cosines and optical depth must be positive and finite.
float rayleigh_sky(float sun_color,float sun_cos,float view_cos,float scatter_cos_squared,float optical_depth);
// Deterministic Midday 2 inputs. The renderer's sky illumination is an
// approximation of these inputs, not an atmospheric or reflection-probe model.
Environment midday_environment();
// CPU reference for SL's Schlick-GGX split-sum integration. Rows are perceptual roughness;
// columns are N dot V. Two channels hold the F0 scale and bias.
std::vector<DirectX::XMFLOAT2> integrate_ggx(unsigned dimension=64,unsigned samples=1024);

struct ProjectorFrame {
    DirectX::XMFLOAT3 origin, right, up, forward;
    float near_distance=0, far_distance=0, tangent=0, aspect=0, focus=0, ambiance=0;
};
std::optional<ProjectorFrame> projector_frame(const SceneLight& light);
std::optional<DirectX::XMFLOAT2> project(const ProjectorFrame& frame,const DirectX::XMFLOAT3& point);
// Conservative sphere/frustum check: off-screen lights whose radius can reach
// the visible volume remain eligible.
bool sphere_visible(const DirectX::XMFLOAT3& position,float radius,const DirectX::XMFLOAT3& camera,
                    float yaw,float pitch,float aspect,float far_distance=default_draw_distance,float roll=0);

// Local lights in a reflection probe capture are dimmed so that, after the capture is multiplied
// by the probe's ambiance, they count for at most `max_probe_light_ambiance` times their own
// strength (SL's RenderReflectionProbeMaxLocalLightAmbiance; 4 in the reference viewer).
inline constexpr float max_probe_light_ambiance=4;
float probe_light_scale(float ambiance);

struct SelectedLight { SceneLight light; std::optional<ProjectorFrame> projector; unsigned map=0; };
struct Selection {
    std::vector<SelectedLight> lights;
    std::vector<std::uint64_t> maps;
    std::size_t candidates=0, inactive=0, invalid=0, missing_maps=0, dropped=0;
};
Selection select(std::span<const SceneLight> lights,const DirectX::XMFLOAT3& camera,
                 const std::function<bool(std::uint64_t)>& texture_ready);
}
