#pragma once
// The wearable editor's data (ui_wearable_editor.cpp): for each wearable type the reference viewer's panels
// (LLEditWearableDictionary), the sliders on each from avatar_lad.xml, the type's colour and its texture slots.
// Shape and physics have editors of their own (shape_editor.h, physics_editor.h).
#include "avatar_definition.h"
#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace prism::avatar {
struct WearablePanel {std::string_view label,edit_group;};
// In the reference viewer's order; empty for types with no sliders (alpha, tattoo, universal).
std::vector<WearablePanel> wearable_panels(unsigned type);
struct WearableSlider {unsigned id=0,parameter=0;std::string label,label_min,label_max;};
// The tweakable parameters of `wearable` on panel `edit_group` for one sex, by edit_group_order.
std::vector<WearableSlider> wearable_sliders(const AvatarDefinition&,std::string_view wearable,std::string_view edit_group,bool male);
// The type's colour: its red, green and blue parameters (edit_group "colorpicker"), each 0..1.
std::optional<std::array<unsigned,3>> wearable_color(const AvatarDefinition&,std::string_view wearable);
// What a texture entry (LLAvatarAppearanceDefines ETextureIndex) is called in the editor.
std::string_view texture_entry_label(unsigned entry);
// The alpha wearable's invisible image (IMG_INVISIBLE): the region is not drawn.
inline constexpr char invisible_texture[]="3a367d1c-bef1-6d43-7595-e88c1e3aadb3";
// A slider's 0..100 against the parameter's weight, linear over minimum..maximum.
float slider_weight(const VisualParameter&,double value);
double weight_slider(const VisualParameter&,float weight);
// Every tweakable parameter of `wearable`: the asset's weight, else the parameter's default.
std::map<unsigned,float> wearable_weights(const AvatarDefinition&,std::string_view wearable,const std::map<unsigned,float>& asset);
// `weights` with the parameters they drive set as the reference viewer sets them (only those of `wearable`).
std::map<unsigned,float> with_driven(const AvatarDefinition&,std::string_view wearable,std::map<unsigned,float> weights);
// What a save writes: the weights that differ from `base`, and the parameters those drive.
std::map<unsigned,float> changed_wearable_weights(const AvatarDefinition&,std::string_view wearable,const std::map<unsigned,float>& base,const std::map<unsigned,float>& weights);
}
