#pragma once
// The Create tool's preview: a translucent copy of the prim it would make, drawn through the build overlay where the
// pointer meets the world, resting on the surface as the simulator places a new prim.
#include "manipulator.h"
#include "session_messages.h"
#include <DirectXMath.h>
#include <vector>

namespace prism::build {

// The prim's triangles at unit size in its own frame (Y up, as the renderer's prim geometry is made); empty when the
// shape cannot be made.
std::vector<DirectX::XMFLOAT3> ghost_triangles(const session::ObjectCreate&);
// Appends the ghost: `triangles` sized and turned as `prim` is, its base on the surface at `surface` (renderer space).
void draw_ghost(std::vector<OverlayVertex>&,const std::vector<DirectX::XMFLOAT3>& triangles,const session::ObjectCreate& prim,
                const DirectX::XMFLOAT3& surface,bool allowed);

}
