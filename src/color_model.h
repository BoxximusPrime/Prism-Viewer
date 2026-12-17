#pragma once
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace prism::color {
// sRGB-encoded components in 0..1, the way Second Life stores colours and scripts write them.
struct Rgb {float r=1,g=1,b=1;bool operator==(const Rgb&) const = default;};
// Hue in degrees (0..360); the other components 0..1.
struct Hsv {float h=0,s=0,v=1;};
struct Hsl {float h=0,s=0,l=1;};

Rgb clamp(const Rgb&);
Rgb from_hsv(const Hsv&);
Rgb from_hsl(const Hsl&);
Rgb from_bytes(int r,int g,int b);
std::array<int,3> bytes(const Rgb&);
// WCAG relative luminance, for choosing readable text over a swatch.
float luminance(const Rgb&);

// The picker's colour. A grey has no hue and black has no saturation, so the hue and both saturations are kept
// from the last edit where the colour leaves them undefined; dragging into a corner and back does not jump.
class State {
public:
    State() = default;
    explicit State(const Rgb& rgb) {set_rgb(rgb);}
    const Rgb& rgb() const {return rgb_;}
    Hsv hsv() const;
    Hsl hsl() const;
    void set_rgb(const Rgb&);
    void set_hsv(const Hsv&);
    void set_hsl(const Hsl&);
private:
    void learn(bool hue,bool hsv_saturation,bool hsl_saturation);
    Rgb rgb_{};
    float hue_=0,hsv_saturation_=0,hsl_saturation_=0;
};

std::string format_hex(const Rgb&);             // #FF8040
std::string format_bytes(const Rgb&);           // 255, 128, 64
std::string format_unit(float);                 // 0.502
std::string format_normalized(const Rgb&);      // 1.000, 0.502, 0.251
std::string format_vector(const Rgb&);          // <1.000, 0.502, 0.251>

// Each parser trims surrounding space and rejects anything out of range.
std::optional<float> parse_number(std::string_view,float low,float high);
std::optional<int> parse_byte(std::string_view);                 // 0..255
std::optional<Rgb> parse_hex(std::string_view);                  // RGB or RRGGBB, with or without # or 0x
std::optional<Rgb> parse_vector(std::string_view);               // <r, g, b> or r, g, b, each 0..1
// Text from anywhere (the clipboard): hex, a vector, normalized components, or 0..255 components. Three whole
// numbers that are all 0 or 1 read as normalized, so <1, 0, 0> is red.
std::optional<Rgb> parse_any(std::string_view);
}
