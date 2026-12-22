#include "graphics_presets.h"
#include "agent_settings.h"
#include <cmath>

namespace prism {
namespace {
using json=nlohmann::json;
using Values=std::vector<std::pair<std::string,json>>;
// Ultra: Prism's defaults: every value here is also the setting's own default, what a first run and Reset give. Every
// preset sets every key here. Raised on 2026-12-17 (avatar detail 4, 8 projector shadows, 48 contact steps, 192 m sun
// shadows with a 2 m detail map) after the measurements below, which were against the Ultra before it.
const Values ultra{
    {"graphics.draw_distance",192},{"graphics.object_detail",4},{"graphics.avatar_detail",4},{"graphics.max_full_avatars",12},
    {"graphics.sun_shadows",true},{"graphics.shadow_softness",.9f},{"graphics.shadows.detail_range",2},
    {"graphics.shadows.distance",192},{"graphics.shadows.ring_interval",4},
    {"graphics.shadows.cache_middle",true},
    {"graphics.contact_shadows",true},{"graphics.shadows.contact_steps",48},
    {"graphics.shadows.projectors",8},{"graphics.shadows.projector_quality",1},{"graphics.shadows.projector_soft",true},{"graphics.shadows.projector_contact",true},
    {"graphics.reflection_probes",true},{"graphics.probes.distance",64},{"graphics.probes.small_objects",2},{"graphics.probes.dynamic_interval",.5f},
    {"graphics.ssr.enabled",true},{"graphics.ssr.steps",24},{"graphics.ssr.distance",16},
    {"graphics.water.nearby_reflections",true},{"graphics.water.planar_reflections",true},{"graphics.water.cloud_reflections",true},{"graphics.water.planar_resolution",1},{"graphics.water.planar_minimum",2},
    {"graphics.ambient_occlusion.enabled",true},{"graphics.ssgi.enabled",false},{"graphics.volumetric_fog.enabled",true},
    {"graphics.clouds.mode","volumetric"},{"graphics.clouds.quality","high"},{"graphics.clouds.reflections",1},
    {"graphics.skin.enabled",true},{"graphics.skin.samples",3},{"graphics.skin.range",24},{"graphics.skin.outfit",true},{"graphics.skin.hair_shadows",true},
    {"graphics.hair.enabled",true},{"graphics.hair.range",24},{"graphics.hair.lights",8},
    {"graphics.avatar_physics.enabled",true},{"graphics.avatar_physics.others",true},
};
// Each lower preset is the one above it with these changed.
struct Step {const char* name;const char* label;Values changes;};
// High, measured 2026-12-08 against Ultra: Mirromere (GPU-bound) 14.96 to 11.42 ms a frame, Mystic Harbor with 60
// avatars (CPU-bound) 7.93 to 7.40. The water's mirrored scene is sized to the window, so at 1 it had four times the
// pixels of a scene drawn at half scale; at 0.5 it looked the same. Shadow filtering and distance saved nothing worth
// their look and stay as in Ultra.
const std::vector<Step> steps{
    {"high","High",{{"graphics.draw_distance",128},{"graphics.object_detail",2},{"graphics.avatar_detail",2},{"graphics.max_full_avatars",8},
        {"graphics.shadows.projectors",2},{"graphics.water.planar_resolution",.5f},{"graphics.clouds.quality","medium"},{"graphics.hair.lights",4}}},
};
std::vector<GraphicsPreset> make() {
    std::vector<GraphicsPreset> out{{"ultra","Ultra",ultra}};
    for(const auto& step:steps) {
        auto values=out.back().values;
        for(const auto& [key,value]:step.changes)for(auto& v:values)if(v.first==key)v.second=value;
        out.push_back({step.name,step.label,std::move(values)});
    }
    return out;
}
bool same(const json& held,const json& wanted) {
    if(held.is_number() && wanted.is_number()) {
        const double a=held.get<double>(),b=wanted.get<double>();
        return std::abs(a-b)<=1e-4*std::max(1.,std::abs(b));
    }
    return held==wanted;
}
}

const std::vector<GraphicsPreset>& graphics_presets() {static const auto presets=make();return presets;}
const GraphicsPreset* graphics_preset(std::string_view name) {
    for(const auto& preset:graphics_presets())if(preset.name==name)return &preset;
    return nullptr;
}
void apply_graphics_preset(GraphicsSettings& settings,const GraphicsPreset& preset) {
    for(const auto& [key,value]:preset.values)if(const auto* setting=agent_setting(key))setting->set(settings,value);
}
const GraphicsPreset* matching_graphics_preset(const GraphicsSettings& settings) {
    for(const auto& preset:graphics_presets()) {
        bool all=true;
        for(const auto& [key,value]:preset.values) {
            const auto* setting=agent_setting(key);
            if(!setting || !same(setting->get(settings),value)) {all=false;break;}
        }
        if(all)return &preset;
    }
    return nullptr;
}
}
