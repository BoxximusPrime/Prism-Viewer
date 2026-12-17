#include "physics_editor.h"

namespace prism::avatar {
std::string physics_label(std::string_view label) {
    const auto at=label.find(" Physics ");
    if(at==label.npos)return std::string(label);
    auto rest=label.substr(at+9);
    for(const std::string_view direction:{"UpDown ","InOut ","LeftRight "})
        if(rest.starts_with(direction))return std::string(rest.substr(direction.size()));
    return std::string(label.substr(0,at))+" "+std::string(rest);
}
std::vector<ShapeSlider> physics_sliders(const AvatarDefinition& definition,const PhysicsSubpart& part,bool male) {
    if(part.female && male)return {};
    auto sliders=shape_sliders(definition,part.edit_group,male);
    for(auto& slider:sliders)slider.label=physics_label(slider.label);
    return sliders;
}
bool physics_slot(const AvatarDefinition& definition,unsigned slot) {
    return slot<definition.transmitted.size() && definition.parameters[definition.transmitted[slot]].edit_group.starts_with("physics_");
}
bool physics_still(const AvatarDefinition& definition,std::span<const std::uint8_t> values) {
    const unsigned sex=shape_male(definition,values) ? 2u : 1u;
    for(unsigned slot=0;slot<definition.transmitted.size() && slot<values.size();++slot) {
        const auto& p=definition.parameters[definition.transmitted[slot]];
        if((p.sex&sex) && p.edit_group.starts_with("physics_") && p.name.ends_with("_Max_Effect") && values[slot]>0)return false;
    }
    return true;
}
}
