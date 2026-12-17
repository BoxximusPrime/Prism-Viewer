#pragma once
// The lighting a Second Life sky gives (doc/environment-settings.md, sections 3.7
// and 16): the light's direction and colour, the atmosphere the shaders use for
// the sky, ambient light and haze, and a sky gradient for reflection probes.
#include "environment.h"
#include "lighting_preset.h"
#include "scene_lighting.h"
#include "physical_sky_settings.h"
#include <filesystem>
#include <memory>

namespace prism::lighting {
// The experimental physical sky (section 21): off, sky_environment is Second Life's exactly. `altitude`
// is the camera's height above the water, in metres.
struct PhysicalSkyOptions { bool enabled=false,absolute=false; float altitude=0; PhysicalSkySettings look{}; };
Environment sky_environment(const environment::Sky&,const PhysicalSkyOptions& physical={});
// The physical atmosphere a sky maps to (section 21), sun and moon included.
PhysicalAtmosphere physical_atmosphere(const environment::Sky&);
// Optical depth from `altitude` metres above the ground toward `direction` (render space, unit length)
// to the top of the atmosphere; infinite where the ground is in the way. physical_optical_depth is the
// sky's tables' (shaders/physical_sky.hlsl's transmittance table); physical_surface_depth is the light on
// surfaces': Second Life's own optical depths, untinted, with physical_surface_mie_share of the haze.
DirectX::XMFLOAT3 physical_optical_depth(const PhysicalAtmosphere&,float altitude,const DirectX::XMFLOAT3& direction);
DirectX::XMFLOAT3 physical_surface_depth(const PhysicalAtmosphere&,float altitude,const DirectX::XMFLOAT3& direction);
// The haze's forward scattering (Henyey-Greenstein g) for a sky's glow size and focus: the g whose ratio
// between 5 and 60 degrees from the sun matches the glow's, shifted so the default glow gives Earth's 0.8.
float glow_phase(float size,float focus);
// CPU copy of the shader's sky (section 16.3): linear radiance seen in a
// render-space direction, with `light` the direction toward the sun or moon.
DirectX::XMFLOAT3 sky_radiance(const Atmosphere&,const DirectX::XMFLOAT3& light,const DirectX::XMFLOAT3& view);
// Second Life's sRGB-to-linear curve, which continues above 1.
float from_srgb(float);
// Where a World menu preset sits in Second Life's standard default day ("3 hr day / 1 hr night #4"):
// its sunrise, noon, sunset and midnight keyframes.
float default_day_position(Preset);
// That default day as shipped with the viewer (data/environment/default-day.llsd, the settings
// asset the grid serves); null when the file is missing or does not decode to a usable day.
std::shared_ptr<const environment::DayCycle> load_default_day(const std::filesystem::path&);
}
