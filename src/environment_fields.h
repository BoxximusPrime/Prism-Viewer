#pragma once
// The values a person edits in a sky and in water (doc/environment-ui.md): what each is called, its range and
// step as shown, and how a shown value becomes the stored one. Ranges and conversions are the old viewer's (its
// Personal Lighting and its fixed sky and water editors), so a value reads the same in both.
#include "environment.h"
#include <array>
#include <span>
#include <string>
#include <string_view>

namespace prism::environment::fields {
enum class Control : std::uint8_t {
    slider,    // one number from min to max
    color,     // a colour: the picker edits stored/max per channel (0-1); max is the brightest a channel can be
    direction, // the sun or the moon: azimuth 0-360 and elevation -90..90, in degrees
    pad,       // two numbers on a square pad, each from min to max (cloud scroll, wave directions)
    texture,   // a texture asset
};
// Sky pages: atmosphere, light (sun, moon, stars, glow), clouds. Water has one page.
enum class Group : std::uint8_t { atmosphere, light, clouds, water };

struct Field {
    std::string_view id;      // stable: element ids are built from it
    std::string_view label;
    Group group=Group::atmosphere;
    std::string_view section; // rows sharing a section sit together under it ("Haze", "Sun", "Fog", "Waves")
    Control control=Control::slider;
    float min=0,max=1,step=.01f;
    int digits=2;             // decimals shown
    bool personal=false;      // also on the Environment window's Adjust tab
    bool logarithmic=false;   // the slider moves on a log scale around 0 (cloud scroll)
};
std::span<const Field> sky_fields();
std::span<const Field> water_fields();
const Field* find(std::string_view id);

// Shown values: slider [0]; pad [0] x, [1] y; direction [0] azimuth, [1] elevation; color the stored channels
// (each 0..max). set clamps to the field's range.
using Values=std::array<float,3>;
Values get(const Field&,const Sky&);
void set(const Field&,Sky&,const Values&);
Values get(const Field&,const Water&);
void set(const Field&,Water&,const Values&);
Uuid texture(const Field&,const Sky&);
void set_texture(const Field&,Sky&,const Uuid&);
Uuid texture(const Field&,const Water&);
void set_texture(const Field&,Water&,const Uuid&);
// The label to show for this sky (Brightness reads differently once the sky has probe ambiance, as in the old viewer).
std::string_view label(const Field&,const Sky&);
// A shown value as the text beside its control.
std::string format(const Field&,float value);
}
