#pragma once
// Clouds from a Second Life sky (doc/environment-settings.md, sections 3.3, 11 and 16.4, and "Status of
// the clouds"): the viewer's scroll offset, whether a sky can show any cloud, what the renderer gets each
// frame, and the noise the volumetric layer is shaped with. CPU only.
#include "cloud_settings.h"
#include "environment.h"
#include <cstdint>
#include <vector>

namespace prism::clouds {
// Section 11: the offset belongs to the viewer, not to a sky. Each frame it moves by the frame time times
// the sky's cloud_scroll_rate / 100 (times the drift setting); a rate of exactly (0, 0) puts it back to zero.
// Kept within 0-16 texture repeats, a whole period of everything that samples it.
struct Scroll {
    std::array<double,2> offset{};
    void advance(double seconds,const environment::Vec2& rate,float drift=1);
};
// Whether the sky can show any cloud at all, as Second Life's cloud formula reads it (cloudsF.glsl): it
// names a cloud texture, its density is above zero, and its cover, detail and variance can lift the
// noise over the threshold somewhere. A cover of 0 alone does not hide every cloud.
bool visible(const environment::Sky&,const CloudSettings& tuning={});
// Metres of the volumetric layer per repeat of the cloud texture: the same angular size overhead as
// Second Life's dome gives the texture, seen from the water up to the middle of the layer.
double period(float cloud_scale,float base,float top,float water_height);
// The frame's clouds for a sky. `origin` is the render-space origin's place on the grid (metres, x east
// and z south). Off when the settings say so or the sky shows none.
CloudFrame frame(const environment::Sky&,const CloudSettings&,const Scroll&,const std::array<double,2>& origin,float water_height);
// The volumetric layer's 3D noise, tiling in all three directions, `size` texels a side, RGBA8: red the
// billows (Perlin-Worley), green, blue and alpha finer Worley noise for wearing the edges away.
std::vector<std::uint8_t> shape_noise(unsigned size=64);
// The next mip of a cube of RGBA8 texels `size` a side: each texel the mean of the eight beneath it.
std::vector<std::uint8_t> half_volume(const std::vector<std::uint8_t>& texels,unsigned size);
// A tiling stand-in for a sky's cloud texture until it arrives (and offline, where none is recorded):
// smooth noise in the red channel, with its mips, largest first. RGBA8 per level.
std::vector<std::vector<std::uint8_t>> stand_in_weather(unsigned size=256);
}
