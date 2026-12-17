#pragma once

#include "scene.h"
#include <DirectXMath.h>
#include <cstdint>
#include <vector>

namespace prism {

// What the renderer draws of the particles in one frame (particle_simulation.h builds it; shaders/particles.hlsl
// draws it): camera-facing quads as triangle lists, back to front, in runs that share a texture and a blend.
struct ParticleVertex {
    DirectX::XMFLOAT3 position{}; // relative to the eye, scene axes
    DirectX::XMFLOAT2 uv{};
    std::uint32_t color=0xffffffff; // RGBA8 as the script gave it (sRGB), red in the low byte
    float glow=0;
    std::uint32_t flags=0; // particle_emissive: drawn at its own colour, not lit
};
inline constexpr std::uint32_t particle_emissive=1;
struct ParticleRun {
    std::uint32_t first=0,count=0; // vertices
    std::uint64_t texture=no_texture;
    // Second Life's blend factors (world::ParticleSystem::Blend) for the colour, applied to the scene's linear light.
    std::uint8_t blend_source=7,blend_dest=9;
};
struct ParticleFrame {
    std::vector<ParticleVertex> vertices;
    std::vector<ParticleRun> runs;
    // Particles left out because their image is not ready yet.
    std::uint32_t waiting=0;
    void clear() {vertices.clear();runs.clear();waiting=0;}
};

}
