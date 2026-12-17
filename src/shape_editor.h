#pragma once
#include "avatar_definition.h"
#include <array>
#include <map>
#include <optional>

namespace prism::avatar {
// The reference viewer's shape editor, as data: its panels in order, each with the avatar_lad.xml edit
// group it lists and the joint its min/max preview pictures look at (LLEditWearableDictionary).
struct ShapeSubpart {std::string_view id,label,edit_group,joint;};
inline constexpr std::array<ShapeSubpart,9> shape_subparts{{
    {"body","Body","shape_body","mPelvis"},{"head","Head","shape_head","mHead"},{"eyes","Eyes","shape_eyes","mHead"},
    {"ears","Ears","shape_ears","mHead"},{"nose","Nose","shape_nose","mHead"},{"mouth","Mouth","shape_mouth","mHead"},
    {"chin","Chin","shape_chin","mHead"},{"torso","Torso","shape_torso","mTorso"},{"legs","Legs","shape_legs","mPelvis"}}};
inline constexpr unsigned male_parameter_id=80;
struct ShapeSlider {
    unsigned id=0,parameter=0,slot=0; // parameter ID; index in definition.parameters; index in the transmitted bytes
    std::string label,label_min,label_max;
    float camera_distance=.5f,camera_angle=0,camera_elevation=0;
};
// The sliders of one panel for one sex, in the panel's order: the tweakable (transmitted, group 0)
// parameters of `edit_group`, by edit_group_order, as the reference viewer lists them.
std::vector<ShapeSlider> shape_sliders(const AvatarDefinition&,std::string_view edit_group,bool male);
// Where parameter `id` sits in the transmitted bytes, if it is transmitted.
std::optional<unsigned> transmitted_slot(const AvatarDefinition&,unsigned id);
// A full transmitted list: `values` as far as they go, every missing one at its parameter's default.
std::vector<std::uint8_t> complete_parameters(const AvatarDefinition&,std::span<const std::uint8_t> values);
bool shape_male(const AvatarDefinition&,std::span<const std::uint8_t> values);
void set_shape_male(const AvatarDefinition&,std::vector<std::uint8_t>& values,bool male);
// The editor's 0-100 slider against a transmitted byte (256 steps across value_min..value_max). Every
// slider value survives the round trip.
constexpr std::uint8_t slider_byte(int value) {
    value=value<0 ? 0 : value>100 ? 100 : value;return std::uint8_t((value*255+50)/100);
}
constexpr int byte_slider(std::uint8_t value) {return (int(value)*100+127)/255;}
// Standing height in metres as the reference viewer computes it (LLVOAvatar::computeBodySize).
float shape_height(const AvatarDefinition&,std::span<const std::uint8_t> values);
// Saving a shape or physics: the reference viewer's numbers for those wearable types (LLWearableType).
inline constexpr unsigned shape_wearable=0,physics_wearable=15;
// Whether transmitted slot `slot` holds a parameter of `wearable` ("shape", "physics").
bool wearable_slot(const AvatarDefinition&,unsigned slot,std::string_view wearable);
// A transmitted byte as the weight it stands for, and back (U8_to_F32 and F32_to_U8).
float byte_weight(const VisualParameter&,std::uint8_t);
std::uint8_t weight_byte(const VisualParameter&,float);
// What a save writes into the wearable: each parameter of `wearable` whose byte differs between `base` and
// `values`, as that byte's weight, and the parameters it drives, as moving its slider sets them.
std::map<unsigned,float> changed_weights(const AvatarDefinition&,std::string_view wearable,std::span<const std::uint8_t> base,std::span<const std::uint8_t> values);
// A new wearable's parameters: every one of `wearable` at its default, driven ones as their drivers set them.
std::map<unsigned,float> default_weights(const AvatarDefinition&,std::string_view wearable);
// `values` as the simulator sends them back once a save is baked: each changed byte of `wearable` through
// the two-decimal weight the asset stores.
std::vector<std::uint8_t> saved_values(const AvatarDefinition&,std::string_view wearable,std::span<const std::uint8_t> base,std::span<const std::uint8_t> values);
}
