#pragma once
// A material ball: a sphere drawn on the CPU showing a PBR material under a fixed studio light, for the material picker
// and the Build window's Texture tab. Pure: the material's textures are handed in already decoded (the base level of
// texture::Image, RGBA8). It is a preview, not the world's renderer: no reflection probes, sky or shadows.
#include "material.h"
#include "texture_decode.h"
#include <array>
#include <memory>

namespace prism::material {
// The material's textures by slot: none where it has none, or where one could not be loaded.
using BallTextures=std::array<std::shared_ptr<const texture::Image>,slot_count>;
// A size by size picture (RGBA8, sRGB, alpha premultiplied as the UI takes its images), transparent around the ball. A
// blended or masked material shows over a checker.
std::shared_ptr<texture::Image> draw_ball(const Pbr&,const BallTextures&,unsigned size=192);
}
