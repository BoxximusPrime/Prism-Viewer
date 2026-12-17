#pragma once
#include "scene.h"
#include <memory>
#include <stop_token>
#include <vector>

namespace prism::mesh {
// How far behind a vertex skin is measured, in metres. Skin this thick lets no visible light through.
inline constexpr float skin_reach_metres=.06f;
// How much of a mesh lies behind each of its vertices, in mesh units: the length of the parts of
// the mesh crossed by a line that leaves the vertex against its normal, as far as `reach`. A
// vertex on an ear gets the ear's thickness where only air is behind it and close to `reach`
// where the head is. Next to such thin parts, where that line is not soon out of the mesh, four
// more that lean away from it are tried, so that a thin part's rim also counts as thin. Values are averaged with
// those of neighbouring vertices and are the same for vertices that share a position, so texture
// seams do not show. Skin shading lets light through thin parts by them (shaders/scene.hlsl,
// skin_transmittance). One value per vertex, each positive and at most `reach`; empty when the
// mesh has no usable triangles.
std::vector<float> skin_thickness(const MeshData& mesh,float reach);
// The same thickness, and how open the space is that each thin part's light comes out into.
// Where the line from a vertex leaves the far side of something thin, a spread of lines from that
// point is tried: `open` is the share that leaves the mesh's neighbourhood without meeting it
// again. Behind an ear or a finger most do. Behind a lip they meet the inside of the head, which
// surrounds the mouth, and inside a nostril the nose: little light reaches those far sides, so
// little comes through. Both vectors have one value per vertex; `open` is 0 to 1, and 1 where the
// mesh is too thick for it to matter. Empty when the mesh has no usable triangles.
struct SkinDepth {std::vector<float> thickness,open;};
// Faces that block the light arriving behind thin parts, built once and shared by several
// measurements: an avatar's whole outfit, the skin meshes themselves included.
struct SkinSurroundings;
// Both stop early and return nothing once `stop` is requested.
std::shared_ptr<const SkinSurroundings> skin_surroundings(const MeshData& faces,std::stop_token stop={});
// With `surroundings`, the lines that measure openness test those faces instead of the mesh's
// own, so they must include the mesh where it should block itself. Thickness is still the mesh's
// own: hair over an ear is not skin the light passes through. Both share the mesh's units.
SkinDepth skin_depth(const MeshData& mesh,float reach,const SkinSurroundings* surroundings=nullptr,std::stop_token stop={});
}
