#include "agent_settings.h"
#include "graphics_presets.h"
#include <cmath>
#include <stdexcept>

namespace prism {
namespace {
using json=nlohmann::json;
[[noreturn]] void invalid(const std::string& key,const std::string& what) {throw std::invalid_argument(key+" must be "+what);}
float number(const json& value,const std::string& key,float minimum,float maximum) {
    if(!value.is_number() || !std::isfinite(value.get<double>()))invalid(key,"a number");
    const float v=float(value.get<double>()); // as the setting holds it: 0.1 is inside a range that starts at 0.1f
    if(v<minimum || v>maximum)invalid(key,"from "+json(minimum).dump()+" to "+json(maximum).dump());
    return v;
}
// One group's sliders, from the table the Settings window builds them from.
template<class Group,class Controls> void sliders(std::vector<AgentSetting>& out,Group GraphicsSettings::*group,const Controls& controls) {
    for(const auto& control:controls) {
        const auto member=control.member;const float low=control.minimum,high=control.maximum;bool whole=false;
        if constexpr(requires {control.whole;})whole=control.whole;
        const std::string key=control.key;
        out.push_back({key,"number",low,high,nullptr,true,false,
            [group,member](const GraphicsSettings& s) {return json((s.*group).*member);},
            [group,member,low,high,whole,key](GraphicsSettings& s,const json& v) {
                const float value=number(v,key,low,high);(s.*group).*member=whole ? std::round(value) : value;
            }});
    }
}
std::vector<AgentSetting> make() {
    std::vector<AgentSetting> out;
    // Settings > Graphics > Preset: reads as the preset the settings match, or custom; setting one sets all its values.
    // Not saved itself: the person's preset is the values it set.
    json presets=json::array();for(const auto& preset:graphics_presets())presets.push_back(preset.name);presets.push_back("custom");
    out.push_back({"graphics.preset","choice",nullptr,nullptr,presets,false,false,
        [](const GraphicsSettings& s) {const auto* preset=matching_graphics_preset(s);return json(preset ? preset->name : std::string("custom"));},
        [presets](GraphicsSettings& s,const json& v) {
            if(v=="custom")return;
            const auto* preset=v.is_string() ? graphics_preset(v.get<std::string>()) : nullptr;
            if(!preset)invalid("graphics.preset","one of "+presets.dump());
            apply_graphics_preset(s,*preset);
        }});
    for(const auto& choice:graphics_choices) {
        json values=json::array();for(const float v:choice.choices)values.push_back(v);
        const auto member=choice.member;const auto allowed=choice.choices;const std::string key=choice.key;
        out.push_back({key,"choice",nullptr,nullptr,values,true,false,
            [member](const GraphicsSettings& s) {return json(s.*member);},
            [member,allowed,key,values](GraphicsSettings& s,const json& v) {
                if(!v.is_number() || std::find(allowed.begin(),allowed.end(),v.get<float>())==allowed.end())invalid(key,"one of "+values.dump());
                s.*member=v.get<float>();
            }});
    }
    // field returns the setting's bool inside the settings, const or not.
    const auto flag=[&](const char* key,auto field) {
        out.push_back({key,"bool",nullptr,nullptr,nullptr,true,false,
            [field](const GraphicsSettings& s) {return json(bool(field(s)));},
            [field,key=std::string(key)](GraphicsSettings& s,const json& v) {
                if(!v.is_boolean())invalid(key,"true or false");
                field(s)=v.get<bool>();
            }});
    };
    flag("graphics.vsync",[](auto& s) -> auto& {return s.vsync;});
    flag("graphics.sun_shadows",[](auto& s) -> auto& {return s.sun_shadows;});
    flag("graphics.contact_shadows",[](auto& s) -> auto& {return s.shadows.contact;});
    flag("graphics.shadows.projector_soft",[](auto& s) -> auto& {return s.shadows.projector_soft;});
    flag("graphics.shadows.cache_middle",[](auto& s) -> auto& {return s.shadows.cache_middle;});
    flag("graphics.shadows.projector_contact",[](auto& s) -> auto& {return s.shadows.projector_contact;});
    flag("graphics.reflection_probes",[](auto& s) -> auto& {return s.reflection_probes;});
    flag("graphics.automatic_exposure",[](auto& s) -> auto& {return s.automatic_exposure;});
    flag("graphics.temporal_aa",[](auto& s) -> auto& {return s.temporal_aa;});
    flag("graphics.resolution_scaling",[](auto& s) -> auto& {return s.resolution_scaling;});
    flag("graphics.frame_generation",[](auto& s) -> auto& {return s.frame_generation;});
    flag("graphics.dlss",[](auto& s) -> auto& {return s.dlss;});
    flag("graphics.variable_rate_shading",[](auto& s) -> auto& {return s.variable_rate_shading;});
    flag("graphics.ambient_occlusion.enabled",[](auto& s) -> auto& {return s.ambient_occlusion.enabled;});
    flag("graphics.ssgi.enabled",[](auto& s) -> auto& {return s.screen_gi.enabled;});
    flag("graphics.ssr.enabled",[](auto& s) -> auto& {return s.screen_reflections.enabled;});
    flag("graphics.skin.enabled",[](auto& s) -> auto& {return s.skin.enabled;});
    flag("graphics.skin.outfit",[](auto& s) -> auto& {return s.skin.outfit;});
    flag("graphics.skin.hair_shadows",[](auto& s) -> auto& {return s.skin.hair_shadows;});
    flag("graphics.skin.show",[](auto& s) -> auto& {return s.skin.show;});
    flag("graphics.hair.enabled",[](auto& s) -> auto& {return s.hair.enabled;});
    flag("graphics.hair.show",[](auto& s) -> auto& {return s.hair.show;});
    flag("graphics.hair.styled",[](auto& s) -> auto& {return s.hair.styled;});
    flag("graphics.avatar_physics.enabled",[](auto& s) -> auto& {return s.avatar_physics.enabled;});
    flag("graphics.avatar_physics.others",[](auto& s) -> auto& {return s.avatar_physics.others;});
    flag("graphics.volumetric_fog.enabled",[](auto& s) -> auto& {return s.volumetric_fog.enabled;});
    flag("graphics.motion_blur.enabled",[](auto& s) -> auto& {return s.motion_blur.enabled;});
    flag("graphics.motion_blur.camera",[](auto& s) -> auto& {return s.motion_blur.camera;});
    flag("graphics.motion_blur.objects",[](auto& s) -> auto& {return s.motion_blur.objects;});
    flag("graphics.sun_flare.enabled",[](auto& s) -> auto& {return s.sun_flare.enabled;});
    flag("graphics.physical_sky",[](auto& s) -> auto& {return s.physical_sky;});
    flag("graphics.physical_sky.matched",[](auto& s) -> auto& {return s.physical_sky_look.matched;});
    flag("graphics.bloom.automatic",[](auto& s) -> auto& {return s.bloom.automatic;});
    flag("graphics.hdr.enabled",[](auto& s) -> auto& {return s.hdr.enabled;});
    flag("graphics.water.nearby_reflections",[](auto& s) -> auto& {return s.water.nearby_reflections;});
    flag("graphics.water.planar_reflections",[](auto& s) -> auto& {return s.water.planar_reflections;});
    flag("graphics.water.cloud_reflections",[](auto& s) -> auto& {return s.water.cloud_reflections;});
    out.push_back({"graphics.taa_sharpen","number",0.f,1.f,nullptr,true,false,
        [](const GraphicsSettings& s) {return json(s.taa_sharpen);},
        [](GraphicsSettings& s,const json& v) {s.taa_sharpen=number(v,"graphics.taa_sharpen",0,1);}});
    out.push_back({"graphics.shading_rate_threshold","number",.01f,.1f,nullptr,true,false,
        [](const GraphicsSettings& s) {return json(s.shading_rate_threshold);},
        [](GraphicsSettings& s,const json& v) {s.shading_rate_threshold=number(v,"graphics.shading_rate_threshold",.01f,.1f);}});
    const auto names=[](const auto& list) {json values=json::array();for(const auto name:list)values.push_back(std::string(name));return values;};
    out.push_back({"graphics.clouds.mode","choice",nullptr,nullptr,names(cloud_mode_names),true,false,
        [](const GraphicsSettings& s) {return json(std::string(cloud_mode_names[unsigned(s.clouds.mode)]));},
        [names](GraphicsSettings& s,const json& v) {
            const auto mode=v.is_string() ? cloud_mode(v.get<std::string>()) : std::nullopt;
            if(!mode)invalid("graphics.clouds.mode","one of "+names(cloud_mode_names).dump());
            s.clouds.mode=*mode;
        }});
    out.push_back({"graphics.clouds.quality","choice",nullptr,nullptr,names(cloud_quality_names),true,false,
        [](const GraphicsSettings& s) {return json(std::string(cloud_quality_names[unsigned(s.clouds.quality)]));},
        [names](GraphicsSettings& s,const json& v) {
            const auto quality=v.is_string() ? cloud_quality(v.get<std::string>()) : std::nullopt;
            if(!quality)invalid("graphics.clouds.quality","one of "+names(cloud_quality_names).dump());
            s.clouds.quality=*quality;
        }});
    out.push_back({"graphics.rez.style","choice",nullptr,nullptr,names(rez_style_names),true,false,
        [](const GraphicsSettings& s) {return json(std::string(rez_style_names[unsigned(s.rez.style)]));},
        [names](GraphicsSettings& s,const json& v) {
            const auto style=v.is_string() ? rez_style(v.get<std::string>()) : std::nullopt;
            if(!style)invalid("graphics.rez.style","one of "+names(rez_style_names).dump());
            s.rez.style=*style;
        }});
    // The World menu's time of day and time slider: lighting held still for pictures and comparisons. Not saved.
    json times=json::array({"region"});for(const auto preset:lighting::presets)times.push_back(std::string(lighting::preset_name(preset)));
    out.push_back({"graphics.time_of_day","choice",nullptr,nullptr,times,false,false,
        [](const GraphicsSettings& s) {return json(s.time_of_day ? std::string(lighting::preset_name(*s.time_of_day)) : std::string("region"));},
        [times](GraphicsSettings& s,const json& v) {
            if(v.is_string() && v.get<std::string>()=="region") {s.time_of_day.reset();return;}
            const auto preset=v.is_string() ? lighting::preset_from_name(v.get<std::string>()) : std::nullopt;
            if(!preset)invalid("graphics.time_of_day","one of "+times.dump());
            s.time_of_day=*preset;
        }});
    out.push_back({"graphics.day_position","number",0.f,1.f,nullptr,false,true,
        [](const GraphicsSettings& s) {return s.day_position ? json(*s.day_position) : json();},
        [](GraphicsSettings& s,const json& v) {
            if(v.is_null()) s.day_position.reset();
            else s.day_position=number(v,"graphics.day_position",0,1);
        }});
    // The sun pinned where a test wants it (graphics_settings.h); null follows the sky. Not saved.
    out.push_back({"graphics.sun_heading","number",0.f,360.f,nullptr,false,true,
        [](const GraphicsSettings& s) {return s.sun_heading ? json(*s.sun_heading) : json();},
        [](GraphicsSettings& s,const json& v) {
            if(v.is_null()) s.sun_heading.reset();
            else s.sun_heading=number(v,"graphics.sun_heading",0,360);
        }});
    out.push_back({"graphics.sun_elevation","number",-10.f,90.f,nullptr,false,true,
        [](const GraphicsSettings& s) {return s.sun_elevation ? json(*s.sun_elevation) : json();},
        [](GraphicsSettings& s,const json& v) {
            if(v.is_null()) s.sun_elevation.reset();
            else s.sun_elevation=number(v,"graphics.sun_elevation",-10,90);
        }});
    sliders(out,&GraphicsSettings::shadows,shadow_controls);
    sliders(out,&GraphicsSettings::probes,probe_controls);
    sliders(out,&GraphicsSettings::ambient_occlusion,ambient_occlusion_controls);
    sliders(out,&GraphicsSettings::screen_gi,screen_gi_controls);
    sliders(out,&GraphicsSettings::screen_reflections,screen_reflection_controls);
    sliders(out,&GraphicsSettings::bloom,bloom_controls);
    sliders(out,&GraphicsSettings::hdr,hdr_controls);
    sliders(out,&GraphicsSettings::depth_of_field,depth_of_field_controls);
    sliders(out,&GraphicsSettings::transparency,transparency_diagnostics);
    sliders(out,&GraphicsSettings::water,water_controls);
    sliders(out,&GraphicsSettings::skin,skin_controls);
    sliders(out,&GraphicsSettings::hair,hair_controls);
    sliders(out,&GraphicsSettings::avatar_physics,avatar_physics_controls);
    sliders(out,&GraphicsSettings::volumetric_fog,volumetric_fog_controls);
    sliders(out,&GraphicsSettings::motion_blur,motion_blur_controls);
    sliders(out,&GraphicsSettings::sun_flare,sun_flare_controls);
    sliders(out,&GraphicsSettings::post,post_controls);
    sliders(out,&GraphicsSettings::clouds,cloud_controls);
    sliders(out,&GraphicsSettings::physical_sky_look,physical_sky_controls);
    sliders(out,&GraphicsSettings::rez,rez_controls);
    return out;
}
}

const std::vector<AgentSetting>& agent_settings() {
    static const std::vector<AgentSetting> settings=make();
    return settings;
}
const AgentSetting* agent_setting(std::string_view key) {
    for(const auto& setting:agent_settings())if(setting.key==key)return &setting;
    return nullptr;
}
}
