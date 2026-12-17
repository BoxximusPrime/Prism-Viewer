# Flexible prims

A prim whose path is flexible (path type `0x80`, "Flexible path" in the Build window's Features tab) is bent by the viewer each frame as a chain of sections pulled by gravity, the script's force, its own stiffness and drag. The simulation is the reference viewer's `LLVolumeImplFlexible` (`llflexibleobject.cpp`), reimplemented. Status: built and unit tested; not yet checked in-world.

## Path

| Stage | Where | What |
| --- | --- | --- |
| Wire | `world_protocol.cpp` | The flexible extra parameter (`0x10`): tension, drag, gravity and wind bytes, and the script's force when the block carries it (4 or 16 bytes, as `LLFlexibleObjectData::unpack`). |
| Settings | `src/flexible.{h,cpp}` (`flexible_settings`) | Tension and drag in tenths; gravity in tenths less ten; softness (the simulated section count, `1<<softness`) from the top bits of the tension and drag bytes. With no block, the reference viewer's defaults. |
| Mesh | `src/prim_geometry.cpp` (`make_geometry`, kind `flexible`) | The prim built straight, in metres (its size is in the mesh, so it is drawn at unit scale), with 8 steps along its length. Twist, taper, hollow and profile cut apply; path cut and shear do not, as in the reference viewer. Its mesh key includes its size. |
| Skin | `flexible_influences`, `flexible_rest` | Every vertex is skinned, weight one, to the ring it stands on (9 rings). The straight pose is nine identity matrices. |
| World prims | `world_worker.cpp` | Emitted with the mesh, the influences, the straight skin and a `FlexiblePrim` (settings and size), at unit scale. |
| Worn prims | `avatar_frame.cpp` | The same, as an avatar component: the part's `rigid` mesh is the straight flexible mesh, published with its straight skin. Left out of the outfit depth measurement; measured straight for shoe height. |
| Simulation | `WorldScene::step_flexible` (`world_scene.cpp`), `FlexibleBody::step` | Each frame, after the avatars are published and world prims are moved, every flexible prim but those on a HUD is stepped from the pose its instance stands at, and its skin replaced. Each ring's transform takes the straight mesh to where the simulation has that ring, in the prim's own frame. |

## Behaviour carried over

- Gravity, the script's force, tension toward continuing the previous section's line, inertia with drag, length held per section, the bend at each joint held under `atan(2 × section length)`, half of each turn shared with the joint before it, velocity limited to one metre a step.
- The drawn rings are a cubic in position and a slerp in rotation between the simulated sections (`remapSections`), with the slopes the reference viewer computes.
- At most 60 steps a second (`SEC_PER_FLEXI_FRAME`); no step longer than 0.2 s.
- A flexible block on a straight path changes nothing; the path type alone makes a prim flexible.
- Particle sources and floating text on a worn flexible prim stand at the prim, not at its avatar's root.

## Differences from the reference viewer

- Always drawn with 8 sections, the reference viewer's count for a prim near the camera. It uses fewer for distant prims and steps them less often by their size on screen.
- Prism has no region wind yet, so wind sensitivity moves nothing.
- A prim that jumps more than four metres plus four lengths in a step (a teleport, a crossing) starts straight again; the reference viewer shifts its sections with the region instead.
- Changing softness starts the prim straight; the reference viewer remaps its sections.
- Normals turn with each ring; the reference viewer rebuilds them from the bent mesh.
- HUD flexible prims are drawn straight.
- Prims are stepped whether or not they are in view.

## Not done

- An in-world check against the reference viewer, and a renderer smoke test that draws a flexible prim.
- Wind, once regions have it.
