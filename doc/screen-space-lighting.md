# Screen-space lighting

Two effects that find light on screen: **global illumination** (SSGI), the light nearby surfaces bounce onto each other, and **reflections** (SSR), what smooth surfaces reflect of the scene around them. Both are off by default, under **Settings → Graphics → Global illumination** and **Reflections**; `--ssgi` and `--ssr` turn them on for a launch.

Source: `shaders/screen_space.hlsl` (the passes), `shaders/scene.hlsl` (`screen_place`, `screen_reflection`, and `bounce` in `shade`), `Renderer::ScreenSpace` and `Renderer::make_screen_space` in `src/renderer.cpp`, `src/screen_space_settings.h`.

## Cost

The renderer is forward: there is no G-buffer. These follow the pattern ambient occlusion and contact shadows already use. Once the opaque pass has drawn, compute passes read its depth and colour; the next frame's opaque faces read the results at the place they had in this frame.

- Nothing is drawn again and nothing is done per object. The CPU records one constant buffer write and up to eight dispatches a frame, whatever the scene holds.
- Everything runs at half the scene's size each way (a quarter of the pixels), and follows resolution scaling.
- A pixel being shaded pays one depth gather to find itself, then one filtered read for bounced light and one for reflections. Surfaces rougher than the reflections' limit skip theirs.
- With both off, no textures exist and the shader branches past the reads.

Check a claim about cost with a capture pair: `gpu_screen_space_gi_ms`, `gpu_screen_space_reflections_ms`, and `gpu_opaque_ms` for the reads (`doc/performance/captures.md`).

## Passes

1. **Prepare** (shared). Half-size view depth, colour and normal, each with three smaller levels. A texel takes the top-left of its four scene pixels' depth, so it is a real surface, that pixel's normal from its full-size neighbours, and the four's average colour, clamped so one glint cannot light a room. Smaller levels lean towards far surfaces, as ambient occlusion's do. With reflections on it also writes, at half size only, the normal the faces were lit with (below) and how much its four pixels' normals agree.
2. **Bounce** (SSGI). The horizon search of ambient occlusion: along a few directions on screen, each depth sample that rises above the horizon found so far hides a slice of the sky from the pixel. Here it also sends the pixel its colour over that slice, weighted by the cosine of the angle it arrives at, if its face turns towards the pixel. The screen holds the faces turned to the camera: from inside the gap between two slabs, the front of the next slab is seen edge on or from behind, and what the pixel really sees there is a face the camera does not, so it hides the sky and sends nothing. Far samples read smaller levels. The light is taken over what the same directions would give an open surface, which steadies it.
3. **Gather** (SSGI). Blends the trace with what earlier frames found at the same place, rejecting history whose depth does not match. It counts the frames each result holds: a surface just come into view takes each new frame as an equal share until it holds as many as Steadiness keeps, so it settles in a few frames instead of carrying its first frame's noise.
4. **Smooth** (SSGI), twice. A blur that stays on the pixel's surface: neighbours count by how near they lie to the plane through it and how nearly they face the same way, so light does not cross a corner. The second pass reaches twice as far.
5. **Mirror** (SSR). A ray along the reflection of the view about the normal the face was lit with, stepped across the screen with samples closer together near the surface. When it passes behind what is seen, five halvings find where, and it counts only if it is within the surface thickness there (how far behind the ray was a step later is not asked: that lost walls seen at a slant on some frames' noise, a speck of sky in the mirror image). The result is the colour found times a confidence, and the confidence, which fades towards screen edges, the end of the ray, and rays that turn back to the eye.
6. **Spread** (SSR). Four smaller levels of the result. The surface reads a smaller level the rougher it is.

**Lit normals** (added 2026-12-13). The main view's opaque faces write, beside their colour, the normal `shade` lit them with: smooth across a face from its vertices, bent by its normal map (`packed_normal` in `scene.hlsl`; `Renderer::shading_normal_`, 32 bits a pixel, an octahedral pair of 15 bits and a mark that a face wrote it, cleared every frame). It is the last target of every framebuffer those faces draw into: the scene target's own (`normal_framebuffer_`, `ps_opaque_normal`), temporal antialiasing's and skin's. Before, the mirror used the normal found from depth, which is the flat face of each triangle: a curved surface reflected as a mosaic of flat mirrors, one per facet, and a normal map bent nothing, while the probes' reflection beside it, which does use the lit normal, was smooth and bent. Prepare averages the lit normals of the four pixels under a texel that lie on the first's surface; where they disagree (detail finer than a texel) the average is shorter, and Mirror spreads its rays by that (Toksvig), a different direction each frame for temporal antialiasing to average. The ray still starts off, and must leave, the face found from depth. Where no face wrote a normal (avatar impostors, anything drawn outside those framebuffers) or the one written turns from that face, the face's own is used. Ambient occlusion, bounced light and their blurs keep the normals from depth: their horizon search is of the surface itself.

Bounced light joins ambient light after its occlusion. Ambient occlusion lifts bright surfaces (Jimenez's multi-bounce fit), which stands for the light their occluders bounce back; where the bounced light found on screen brings at least as much, the lift goes, and where it brings less (faces the camera does not see) the lift makes up the rest, so GI never makes a surface darker than it is without it. Under a classic sky, whose ambient light and sun are mixed in sRGB, that trade is made after the mix (`classic_mix` in `scene.hlsl`). Reflections replace the probes' or sky's reflection by their confidence; whatever the screen does not hold stays with the probes.

## Limits

- Only what is on screen can light or be reflected. Light from behind the camera or from hidden faces is missing, and both fade near screen edges.
- Opaque faces in the main view only. Blended faces, glass and water neither receive them nor appear in them; water keeps its own reflections.
- The results are a frame old. Fast motion shows a brief lag, most on moving avatars.
- Roughness only blurs the mirror image across the screen rather than along the ray. Bounced light's normals come from depth, so normal maps do not change it.
- Bounced light feeds the next frame's colour, which gives further bounces for free. At Strength above 1 with bright, pale surfaces in tight corners it can build up; lower Strength if it does.
- Every surface is taken as solid all the way back, as ambient occlusion takes it: a thin post hides the sky and the light of what stands behind it.

The lighting test scene (`doc/test-scenes.md`) shows each of these: the Cornell box for colour bleeding, Gaps for light inside narrow slots, Halo for what stands in front of a wall, Mirrors for reflections on curved shiny prims.
