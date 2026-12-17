#pragma once

#include "scene.h"
#include "world_protocol.h"

namespace prism::world {

enum class GeometryKind { prim, mesh, sculpt, avatar, attachment, flexible, unsupported };
struct Geometry {
    GeometryKind kind = GeometryKind::unsupported;
    MeshData mesh;
};

// A prim whose path is flexible (0x80) is bent by the viewer each frame (flexible.h). As in the reference
// viewer, the path type alone decides it: a flexible parameter block on a straight path changes nothing.
inline bool flexible_shape(const Shape& shape) {return shape.path==0x80;}
// The sections a flexible prim is drawn with: the reference viewer's most (1<<FLEXIBLE_OBJECT_MAX_SECTIONS),
// which it uses when the prim is near. Its rings, one more, are the joints its mesh is skinned to.
inline constexpr unsigned flexible_sections=8,flexible_rings=flexible_sections+1;

// Generates local geometry in Prism's Y-up coordinates. Only parameter
// combinations documented in doc/m3/implementation.md are admitted.
// A flexible prim (kind flexible) is built straight, in metres (its scale is in the mesh, so it is drawn at
// unit scale), with flexible_sections steps along its length: ring i stands at y = (i/flexible_sections-.5)*z.
// Path cut and shear do not apply to a flexible path, as in the reference viewer.
Geometry make_geometry(const FullObject& object);

}
