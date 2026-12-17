#pragma once
#include "shape_editor.h"

namespace prism::avatar {
// The reference viewer's physics editor, as data (LLEditWearableDictionary, panel_edit_physics.xml): its
// sections in order, each listing the avatar_lad.xml edit group's sliders. The breast sections are for
// female shapes only. Sliders are the shape editor's (shape_sliders), without pictures.
struct PhysicsSubpart {std::string_view id,label,edit_group,help;bool female=false;};
inline constexpr std::array<PhysicsSubpart,7> physics_subparts{{
    {"breasts-updown","Breasts Bounce","physics_breasts_updown","Up and down.",true},
    {"breasts-inout","Breasts Cleavage","physics_breasts_inout","Together and apart.",true},
    {"breasts-leftright","Breasts Sway","physics_breasts_leftright","Side to side.",true},
    {"belly","Belly Bounce","physics_belly_updown","Up and down.",false},
    {"butt-updown","Butt Bounce","physics_butt_updown","Up and down.",false},
    {"butt-leftright","Butt Sway","physics_butt_leftright","Side to side.",false},
    {"advanced","Advanced","physics_advanced",
     "Shared by every direction of a part. Mass makes it slower and less damped, Gravity makes it sag, Drag settles it a little sooner.",false}}};
// What each direction's sliders do in Prism's simulation (avatar_physics.h).
inline constexpr std::string_view physics_direction_help=
    "Gain sets how far it moves, Max Effect how far it can ever go (0 turns it off), Spring how fast and long it jiggles, "
    "and Damping how soon it settles.";
// The reference viewer's names for these sliders (strings.xml): "Breast Physics UpDown Gain" is "Gain",
// "Breast Physics Mass" is "Breast Mass". Other labels are returned as they are.
std::string physics_label(std::string_view label);
// The sliders of one section for one sex, labelled as the reference viewer labels them.
std::vector<ShapeSlider> physics_sliders(const AvatarDefinition&,const PhysicsSubpart&,bool male);
// Whether transmitted slot `slot` belongs to the Physics wearable (any physics_* edit group).
bool physics_slot(const AvatarDefinition&,unsigned slot);
// True when no Max Effect slider that applies to the shape's sex is above zero: nothing moves.
bool physics_still(const AvatarDefinition&,std::span<const std::uint8_t> values);
}
