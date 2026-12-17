#include "wearable_editor.h"
#include <algorithm>
#include <cmath>

namespace prism::avatar {
namespace {
bool tweakable(const VisualParameter& p) {return p.group==0 || p.group==2;}
// Set from other parameters, never by a slider of their own.
bool driven(const VisualParameter& p) {return p.edit_group=="driven" || p.edit_group=="colorpicker_driven" || p.edit_group=="dummy";}
}
std::vector<WearablePanel> wearable_panels(unsigned type) {
    switch(type) {
    case 1: return {{"Skin color","skin_color"},{"Face detail","skin_facedetail"},{"Makeup","skin_makeup"},{"Body detail","skin_bodydetail"}};
    case 2: return {{"Color","hair_color"},{"Style","hair_style"},{"Eyebrows","hair_eyebrows"},{"Facial","hair_facial"}};
    case 3: return {{"Eyes","eyes"}};
    case 4: return {{"Shirt","shirt"}};
    case 5: return {{"Pants","pants"}};
    case 6: return {{"Shoes","shoes"}};
    case 7: return {{"Socks","socks"}};
    case 8: return {{"Jacket","jacket"}};
    case 9: return {{"Gloves","gloves"}};
    case 10: return {{"Undershirt","undershirt"}};
    case 11: return {{"Underpants","underpants"}};
    case 12: return {{"Skirt","skirt"}};
    default: return {};
    }
}
std::vector<WearableSlider> wearable_sliders(const AvatarDefinition& definition,std::string_view wearable,std::string_view edit_group,bool male) {
    std::vector<WearableSlider> result;
    for(unsigned i=0;i<definition.parameters.size();++i) {
        const auto& p=definition.parameters[i];
        if(p.master!=i || p.wearable!=wearable || p.edit_group!=edit_group || !tweakable(p) || !(p.sex&(male ? 2u : 1u)))continue;
        WearableSlider slider;slider.id=p.id;slider.parameter=i;
        slider.label=p.label.empty() ? p.name : p.label;slider.label_min=p.label_min;slider.label_max=p.label_max;
        result.push_back(std::move(slider));
    }
    std::stable_sort(result.begin(),result.end(),[&](const WearableSlider& a,const WearableSlider& b) {
        return definition.parameters[a.parameter].edit_order<definition.parameters[b.parameter].edit_order;
    });
    return result;
}
std::optional<std::array<unsigned,3>> wearable_color(const AvatarDefinition& definition,std::string_view wearable) {
    std::array<unsigned,3> ids{};std::array<bool,3> found{};
    for(const auto& p:definition.parameters) {
        if(p.wearable!=wearable || p.edit_group!="colorpicker")continue;
        const auto channel=p.name.ends_with("_red") ? 0 : p.name.ends_with("_green") ? 1 : p.name.ends_with("_blue") ? 2 : -1;
        if(channel>=0 && !found[channel]){ids[channel]=p.id;found[channel]=true;}
    }
    if(!found[0] || !found[1] || !found[2])return std::nullopt;
    return ids;
}
std::string_view texture_entry_label(unsigned entry) {
    switch(entry) {
    case 0: return "Head";
    case 1: case 2: case 7: case 12: case 15: case 16: case 17: case 18: return "Fabric";
    case 3: return "Iris";
    case 4: return "Texture";
    case 5: return "Upper body";
    case 6: return "Lower body";
    case 13: return "Upper fabric";
    case 14: return "Lower fabric";
    case 21: return "Lower body alpha";
    case 22: return "Upper body alpha";
    case 23: return "Head alpha";
    case 24: return "Eye alpha";
    case 25: return "Hair alpha";
    case 26: return "Head tattoo";
    case 27: return "Upper body tattoo";
    case 28: return "Lower body tattoo";
    case 29: return "Head";
    case 30: return "Upper body";
    case 31: return "Lower body";
    case 32: return "Skirt";
    case 33: return "Hair";
    case 34: return "Eyes";
    case 35: return "Left arm";
    case 36: return "Left leg";
    case 37: return "Aux 1";
    case 38: return "Aux 2";
    case 39: return "Aux 3";
    default: return "Texture";
    }
}
float slider_weight(const VisualParameter& p,double value) {
    return float(p.minimum+(p.maximum-p.minimum)*std::clamp(value,0.,100.)/100.);
}
double weight_slider(const VisualParameter& p,float weight) {
    if(p.maximum==p.minimum)return 0;
    return std::clamp(double(weight-p.minimum)/double(p.maximum-p.minimum)*100.,0.,100.);
}
std::map<unsigned,float> wearable_weights(const AvatarDefinition& definition,std::string_view wearable,const std::map<unsigned,float>& asset) {
    std::map<unsigned,float> weights;
    for(unsigned i=0;i<definition.parameters.size();++i) {
        const auto& p=definition.parameters[i];
        if(p.master!=i || p.wearable!=wearable || !tweakable(p) || p.edit_group.empty() || driven(p))continue;
        const auto found=asset.find(p.id);weights[p.id]=found==asset.end() ? p.initial : found->second;
    }
    return weights;
}
std::map<unsigned,float> with_driven(const AvatarDefinition& definition,std::string_view wearable,std::map<unsigned,float> weights) {
    for(const auto index:definition.driver_order) {
        const auto& p=definition.parameters[index];
        if(p.wearable!=wearable)continue;
        const auto found=weights.find(p.id);if(found==weights.end())continue;
        const auto weight=found->second;
        for(const auto& d:p.driven) {
            const auto& target=definition.parameters[d.target];
            if(target.wearable==wearable)weights[target.id]=driven_weight(weight,p,target,d);
        }
    }
    return weights;
}
std::map<unsigned,float> changed_wearable_weights(const AvatarDefinition& definition,std::string_view wearable,const std::map<unsigned,float>& base,const std::map<unsigned,float>& weights) {
    std::map<unsigned,float> changed;
    for(const auto& [id,weight]:weights){const auto found=base.find(id);if(found==base.end() || std::abs(found->second-weight)>1e-4f)changed[id]=weight;}
    return changed.empty() ? changed : with_driven(definition,wearable,std::move(changed));
}
}
