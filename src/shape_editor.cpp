#include "shape_editor.h"
#include "avatar_placement.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace prism::avatar {
std::optional<unsigned> transmitted_slot(const AvatarDefinition& definition,unsigned id) {
    const auto found=definition.parameter_ids.find(id);if(found==definition.parameter_ids.end())return std::nullopt;
    const auto at=std::find(definition.transmitted.begin(),definition.transmitted.end(),found->second);
    if(at==definition.transmitted.end())return std::nullopt;
    return unsigned(at-definition.transmitted.begin());
}
std::vector<ShapeSlider> shape_sliders(const AvatarDefinition& definition,std::string_view edit_group,bool male) {
    std::vector<ShapeSlider> result;
    for(unsigned slot=0;slot<definition.transmitted.size();++slot) {
        const auto index=definition.transmitted[slot];const auto& p=definition.parameters[index];
        if(p.group!=0 || p.edit_group!=edit_group || !(p.sex&(male ? 2u : 1u)))continue;
        ShapeSlider slider;slider.id=p.id;slider.parameter=index;slider.slot=slot;
        slider.label=p.label.empty() ? p.name : p.label;slider.label_min=p.label_min;slider.label_max=p.label_max;
        slider.camera_distance=p.camera_distance;slider.camera_angle=p.camera_angle;slider.camera_elevation=p.camera_elevation;
        result.push_back(std::move(slider));
    }
    // Ties keep the definition's order.
    std::stable_sort(result.begin(),result.end(),[&](const ShapeSlider& a,const ShapeSlider& b) {
        return definition.parameters[a.parameter].edit_order<definition.parameters[b.parameter].edit_order;
    });
    return result;
}
std::vector<std::uint8_t> complete_parameters(const AvatarDefinition& definition,std::span<const std::uint8_t> values) {
    std::vector<std::uint8_t> result(definition.transmitted.size());
    for(std::size_t i=0;i<result.size();++i) {
        if(i<values.size()) {result[i]=values[i];continue;}
        const auto& p=definition.parameters[definition.transmitted[i]];
        result[i]=std::uint8_t(std::lround(std::clamp((p.initial-p.minimum)/(p.maximum-p.minimum),0.f,1.f)*255.f));
    }
    return result;
}
bool shape_male(const AvatarDefinition& definition,std::span<const std::uint8_t> values) {
    const auto slot=transmitted_slot(definition,male_parameter_id);
    return slot && *slot<values.size() && values[*slot]>127;
}
void set_shape_male(const AvatarDefinition& definition,std::vector<std::uint8_t>& values,bool male) {
    if(const auto slot=transmitted_slot(definition,male_parameter_id);slot && *slot<values.size())values[*slot]=male ? 255 : 0;
}
float shape_height(const AvatarDefinition& definition,std::span<const std::uint8_t> values) {
    const auto shape=evaluate_shape(definition,values);
    return body_dimensions(definition.skeleton,shape.joints).height;
}
bool wearable_slot(const AvatarDefinition& definition,unsigned slot,std::string_view wearable) {
    return slot<definition.transmitted.size() && definition.parameters[definition.transmitted[slot]].wearable==wearable;
}
float byte_weight(const VisualParameter& p,std::uint8_t byte) {
    const auto range=p.maximum-p.minimum;const auto weight=p.minimum+float(byte)/255.f*range;
    // Within one step of zero is zero, as the reference viewer reads it.
    return std::abs(weight)<range/255.f ? 0.f : weight;
}
std::uint8_t weight_byte(const VisualParameter& p,float weight) {
    const auto t=(std::clamp(weight,p.minimum,p.maximum)-p.minimum)/(p.maximum-p.minimum);
    return std::uint8_t(std::floor(255.f*t+.5f));
}
namespace {
void drive(const AvatarDefinition& definition,std::string_view wearable,const VisualParameter& p,float weight,std::map<unsigned,float>& weights) {
    for(const auto& d:p.driven) {
        const auto& target=definition.parameters[d.target];
        if(target.wearable==wearable)weights[target.id]=driven_weight(weight,p,target,d);
    }
}
}
std::map<unsigned,float> changed_weights(const AvatarDefinition& definition,std::string_view wearable,std::span<const std::uint8_t> base,std::span<const std::uint8_t> values) {
    std::map<unsigned,float> weights;
    for(unsigned slot=0;slot<definition.transmitted.size() && slot<base.size() && slot<values.size();++slot) {
        if(base[slot]==values[slot] || !wearable_slot(definition,slot,wearable))continue;
        const auto& p=definition.parameters[definition.transmitted[slot]];
        const auto weight=byte_weight(p,values[slot]);weights[p.id]=weight;drive(definition,wearable,p,weight,weights);
    }
    return weights;
}
std::map<unsigned,float> default_weights(const AvatarDefinition& definition,std::string_view wearable) {
    std::map<unsigned,float> weights;
    for(unsigned i=0;i<definition.parameters.size();++i) {
        const auto& p=definition.parameters[i];
        if(p.master==i && p.wearable==wearable)weights[p.id]=p.initial;
    }
    for(const auto index:definition.driver_order) {
        const auto& p=definition.parameters[index];
        if(p.wearable==wearable)drive(definition,wearable,p,p.initial,weights);
    }
    return weights;
}
std::vector<std::uint8_t> saved_values(const AvatarDefinition& definition,std::string_view wearable,std::span<const std::uint8_t> base,std::span<const std::uint8_t> values) {
    std::vector<std::uint8_t> result(values.begin(),values.end());
    for(unsigned slot=0;slot<definition.transmitted.size() && slot<base.size() && slot<result.size();++slot) {
        if(base[slot]==result[slot] || !wearable_slot(definition,slot,wearable))continue;
        const auto& p=definition.parameters[definition.transmitted[slot]];
        // The asset holds the weight to two decimals (terse_F32_to_string).
        char text[64];std::snprintf(text,sizeof text,"%.2f",double(byte_weight(p,result[slot])));
        result[slot]=weight_byte(p,std::strtof(text,nullptr));
    }
    return result;
}
}
