# Script particles

Particle systems set by scripts (`llParticleSystem`, `llLinkParticleSystem`, and the deprecated `llMakeExplosion`/`llMakeFire`/`llMakeFountain`/`llMakeSmoke`, which the simulator turns into the same data) are decoded, simulated and drawn as the reference viewer does. Status: written, not yet built or checked in-world.

## Path

| Stage | Where | What |
| --- | --- | --- |
| Wire | `src/particle_system.{h,cpp}`, `world_protocol.cpp` | `ObjectUpdate`'s `PSBlock`, and `ObjectUpdateCompressed`'s legacy 86-byte block (flag `0x08`) and sized system/particle blocks (flag `0x400`), into `FullObject::particles`. The layout and fixed-point quantization are the reference viewer's `LLPartSysData`/`LLPartData` (`llpartdata.cpp`). As there, a newer system layout, unknown trailing particle parameters or an unsupported blend factor mean "no source"; so does a zero CRC in an `ObjectUpdate`'s block, but not in a compressed update, whose flags say a system is there (the reference viewer reads that one whatever its CRC). A prim that named a system which could not be read is marked (`FullObject::particles_rejected`) and counted. |
| Worker | `world_worker.cpp`, `src/particle_source.h` | Every prim's system, published whole as a `ParticleSources` snapshot whenever one changes, as floating text is. The target key is resolved to a prim when the world knows one. Each item carries the prim's last full-update sequence. |
| Placement | `src/particle_scene.cpp` (`WorldScene::place_particle_sources`) | Each source at its prim as drawn this frame: world prims by their own entry, worn prims by the attachment drawing them (a rigged one by its avatar's root). HUD sources are left out, as the reference viewer leaves them by default (`RenderHUDParticles` off). Avatar targets come from the avatar frame's nameplate anchors, one metre down to approximate the avatar's root. A prim with nothing drawn (its mesh or sculpt not loaded, or failed) still emits, as in the reference viewer: a world prim from the pose the worker last saw (`ParticleSource::pose`), a worn one from where its attachment point puts it (`AvatarRenderFrame::emitters`). |
| Simulation | `src/particle_simulation.{h,cpp}` (library `prism_particles`) | A port of `LLViewerPartSim::updateSimulation`, `LLViewerPartSourceScript::update`, `LLViewerPartGroup::updateParticles` and `LLVOPartGroup::getGeometry`, in scene axes. |
| Images | `src/particle_textures.{h,cpp}` | Texture fetches for the ids in use, released 600 frames after the last use. The null id is a generated soft white dot standing in for the reference viewer's `pixiesmall.j2c`. An image that fails to load draws as that dot; one still loading draws nothing. |
| Drawing | `src/renderer_particles.cpp`, `shaders/particles.hlsl` | Camera-facing quads, back to front, after the transparency resolve, tested against the opaque depth and dimmed by the blended fragments in front of them. Under temporal antialiasing they are drawn after the resolve, at the window's size, onto a copy of the resolved image (`TemporalAA::canvas`), so they are neither jittered nor kept in the history. |

## Behaviour carried over

- Patterns drop, explode, angle and angle cone, with the old-angle correction when `PSYS_SRC_PATTERN` lacks the new-angle flag; burst radius, speed range, count and rate; angular velocity turning the pattern; source acceleration; source max age (the source dies when `start age + age + time due > max age`).
- A finished source starts again only from a later full update of its prim, as the reference viewer replaces a dead source on its next unpack. So a script that sets the same system again re-triggers it.
- A removed prim takes its source with it; its particles live out their age.
- Particle flags: colour and scale interpolation, glow interpolation, bounce off the source's height, follow source (with the SVC-193 burst radius reset), follow velocity orientation, target position homing, target linear, emissive, ribbon strips.
- Ribbons: each particle is a strip to the one made after it, the newest to its source, as wide as the x scale along the prim's z axis. The strip's far end takes its neighbour's colour and glow (the source end, the start colour and glow), so a ribbon fades along its length. A ribbon dropped by a source that does not move has no length, and one sent straight along the prim's z has no width, there as here.
- The reference viewer's throttling: no step longer than 0.1 s; no particles less than a pixel across at 25 cm; distant sources thinned by distance against particle age through the adaptive reference rate; bursts thinned by the burst rate that `updatePartBurstRate` adjusts every 16 frames to hold the count under `RenderMaxPartCount` (4096 here); never more than 8192.
- Blend functions (`PSYS_PART_BLEND_FUNC_SOURCE`/`DEST`) map to the matching D3D12 factors. Source alpha factors use the particle's coverage through dual-source blending, so that the HDR target's alpha keeps carrying glow as it does for faces.

## Differences from the reference viewer

- Lighting: non-emissive particles are lit as a card facing the eye by the sky's ambient light and the sun, with the region's haze, and no local lights or shadows. The reference viewer's deferred alpha pass also adds local lights.
- Sorting: particles are sorted by their source's distance, then by their own, and drawn after all blended faces. With exact transparency each particle pixel walks its pixel's list and is dimmed by the fragments nearer than it (`oit_transmittance` in `shaders/oit.hlsli`), so a blended face in front of a particle covers it as much as the face is opaque. That is exact for additive particles; for alpha-blended ones the face in front is darkened a little by the particle behind it. The particles are not in the lists themselves. Without exact transparency a blended face in front of a particle does not cover it.
- Wind: Prism has no region wind yet, so `PSYS_PART_WIND_MASK` only slows particles toward still air.
- The initial burst rate is 1, not the reference viewer's start-up value, so systems are not thinned while the count is low.
- Acceleration and wind are applied before the move, as far as the reference code could be reconstructed; the order may differ slightly.
- Ribbons: a ribbon particle whose newer neighbour died joins the source instead of the next live particle.
- Beam (`PSYS_PART_BEAM_MASK` from viewer effects), viewer-side effects (selection beams, chat and spiral sources) and HUD particles are not drawn. The owner mute list is not consulted.
- Replays do not record particle systems.
- A world prim with nothing drawn emits from its last update's pose: it does not follow predicted motion or `llTargetOmega` between updates. A target prim is aimed at only where it is drawn.
- A worn emitter with nothing drawn on an avatar drawn as an impostor moves when the avatar's pose is next refreshed.

## Readout

The asset streaming window (F5) has a Particles section (`ParticleReadout`, `src/particle_readout.h`), refreshed four times a second, that follows the systems stage by stage. A system that is expected and not seen shows there where it stopped:

| Row | Meaning |
| --- | --- |
| Systems received | Sources in the worker's snapshot; of those, on worn prims, and making ribbons. |
| Systems not readable | Prims whose update named a system that could not be read (a newer layout, unknown parameters, an unsupported blend factor). |
| Placed | Sources given a place this frame; of those, at a prim with nothing drawn. |
| Not placed | Sources with no place: worn (no component and no pose from the avatar), in world (no scene entry and no pose), or on a HUD (left out on purpose). |
| Emitting | Sources placed and alive in the simulation. A source past its `PSYS_SRC_MAX_AGE` is not. |
| Particles alive, Drawn, Waiting for image | The simulation's count; the quads built; particles left out because their image is not ready. |
| Burst rate | Below 100%, bursts are being thinned to hold the count under the limit. |

## Not done

- A Graphics setting for the particle count (`RenderMaxPartCount`) and for attached and HUD particles.
- Particle counts in performance captures.
- Local lights on particles; including particles in exact transparency.
- An in-world check against the reference viewer, and a renderer smoke test.
