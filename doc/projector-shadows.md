# Projector shadows

Status: steps 1–5 implemented 2026-11-13, awaiting the in-world check (step 6). Sun shadows are described in [dynamic-shadows.md](dynamic-shadows.md); this builds on them. "Where things stand" below is the current state; the rest of the document is the design it follows.

## Where things stand

- **Built:**
  - `src/projector_shadows.h/.cpp`: selection, fades, tile sizes, fitting, packing and matrices.
  - Renderer: `Renderer::ProjectorShadowState`, `make_projector_atlas`, the projector part of `Renderer::draw`.
  - Shaders: `shaders/projector_shadows.hlsli`, and `local_light()` in scene.hlsl.
  - Settings: two sliders on the Shadows page. `--projector-shadows N` overrides the count for one run.
  - Capture fields (captures.md, "Projector shadows") and a manifest block.
- **Tested offline:**
  - `projector_shadow_math` (unit) covers matrix agreement with `lighting::project`, tile requests, fitting, packing, selection, hysteresis, fades and settings bounds.
  - `shadow_renderer` / `shadow_renderer_indirect` gained a night scene: a projector over a floor with a cube under it. They check:
    - the shadow appears and only darkens;
    - casters are counted;
    - the light's own prim casts nothing;
    - the image is repeatable and agrees across atlas qualities;
    - in the indexed renderer the GPU-scene path matches the CPU-list path pixel for pixel, with no fallbacks;
    - turning projector shadows off leaves no stale shadow.
  - The UI smoke test covers the new sliders.
- **Not yet checked:** the in-world look (hair on a face from an attached side light, crowds, many projectors), cost in a live capture, and the validation (debug layer) build.
- **Ranking changed 2026-11-28, not yet checked in-world:** lights rank by coverage, an estimate of how much of the picture their light falls on, in place of the size of their lit volume on screen ("Selection").
  - **What was wrong:** the old measure is infinite whenever the camera is inside a light's reach, which indoors is every light in the room. Those lights tied, the 1.25× for holding a slot did nothing to an infinite score, and slots went by id. World lights come before worn ones (an avatar's ids are above every object's), older objects before newly rezzed ones, and a lamp behind the camera before a light on the avatar in view. The captures of 2026-11-27 and 28 have 8 to 43 candidates for five slots, so a worn or newly rezzed projector got a shadow only from camera positions that left enough other lights' reach.
  - **Comparing:** agent switch `debug.projector_coverage` set to false ranks as before.
  - **Checked offline only**, with a scratch program over made-up scenes at 3440 × 1369 and five slots. In a room with six ceiling lamps, a worn face light and a rezzed photo light, the old ranking shadows the five lowest ids from every camera position, two of them lamps behind the camera. The new one shadows the worn light and the photo light with the camera 4 m behind the avatar or closer, and gives the worn light's slot to the lamps at 12 m. Under twelve club spots the worn light ranks first at 4 m.
  - **Cost:** `Selector::update` with 43 projectors took 31 µs a frame against 10 µs in that program, about half a microsecond more a light. Not measured in the viewer.
  - **Not measured:** depth time where slots are short. The lights chosen are now the ones in view, whose tiles may hold more casters or fewer than the ones chosen by id.
- **Contact shadows added 2026-11-29:** the pass that finds the sun's contact shadows in the depth buffer also marches toward each projector that holds a slot ("Contact shadows" under Design).
- **Differences from the design below, as built:**
  - **Skin light through thin parts:** for a projector, this uses the shadow at the lit side, not a second lookup at the far side.
  - **Atlas allocation:** the atlas is allocated when a projector first casts, not as soon as the count is above zero. It goes back to a 16 × 16 placeholder when the count is set to 0.
  - **Sun pipelines reused:** depth bias is the sun's raster bias (1 unit, 1.5 slope) plus a receiver bias of 1.5 texels at the receiver's distance and a normal offset of 0.5 + 1.5 × (1 − n·l) texels. The fixture shows no acne on a floor lit straight down or on a cube's top; grazing light on real content is unchecked.
  - **Shadow lookups use the shading normal:** that is the `local_light` fallback normal (normal-mapped where there is a map), not the face's geometric normal.
  - **Impostor captures:** these receive projector shadows as they were at capture time. Reflection probe captures do not receive them.

### Notes for the performance pass

- **CPU per frame with projectors shadowed:**
  - one sphere-against-frustum test per instance per tile, in the pooled bounds pass;
  - in the GPU scene, one pass over instances that appends each caster's kept ranges to its tiles (see "Submission");
  - elsewhere (direct renderer, CPU visibility, meshes without an index page), one pass over this frame's caster faces and a sort per tile.
- **Measured 2026-11-13** on the crowd replay (rendering review, "Graphics features and the GPU"), GPU scene:
  - List building (`shadow_submission_prepare_ms`) was 0.89 ms at two shadows (3,604 casters) and 1.40 ms at eight (6,086): about half in the per-face walk with its `RetainedTable::value` read, a third in the sort, whose comparison follows three pointers. With ranges kept per object it is 0.26 and 0.33 ms, with the same draws, triangles and batches.
  - The depth pass (`gpu_projector_shadow_depth_ms`) is 1.1 to 1.3 ms at two shadows (23 to 28 M triangles) and 2.1 ms at eight (46 M). That is the rate the sun's near cascade draws the same crowd at (35 M in 1.7 ms), so it follows triangles and nothing else. Not changed.
  - In the live capture of that day (no rigged casters in any tile, 1.3 M triangles in eight tiles) the depth pass was 0.27 ms.
- **Small casters are left out (2026-11-22):** a caster whose bounds are narrower than `ShadowSettings::small_casters` texels of a tile (Shadows → Smallest caster, default 4) is not drawn into it, tested in the pooled bounds pass beside the frustum test. In a club under eight projectors that was a quarter of the tiles' triangles (rendering review, "Shadow casters too small to show", which also has what the tiles held: three quarters avatars, two tiles with most of it). The same setting applies to the sun's maps.
- **Skinning in every tile:** each tile re-skins every rigged mesh in it, as each sun cascade does (rendering review C3). Two projectors over a crowd cost two thirds of a cascade.
- **Object records unchanged:** projector membership is never written to the GPU object records (see "Casters and culling"), so tiles changing do not re-upload the object table.
- **Probe captures:** each probe capture face rewrites the projector constants twice (off, then back on), as it does the sun's. That is negligible.

## What this is

Today only the sun (or moon) casts shadows. Every local light, projectors included, lights everything inside its range with no visibility test (`local_light()` in [scene.hlsl](../shaders/scene.hlsl)). A projector on the side of an avatar lights the face through the hair.

In Second Life a light becomes a projector when its projector texture is set to anything but none, and every projector is a shadow caster. There is no separate "cast shadows" switch on the object. Point lights never cast shadows. Prism already treats a light as a projector exactly when the texture is set (`WorldScene::lights`, [world_scene.cpp](../src/world_scene.cpp)), so every `SelectedLight` with a `projector` frame is a shadow candidate.

## Second Life reference behaviour

From the Firestorm/LL source kept beside `E:\BoxxyViewer` (`pipeline.cpp`, `llvovolume.cpp`, the deferred spot light and shadow shaders), read for behaviour only:

- **Who casts.** Every projector is a candidate when shadow detail is "Sun/Moon + Projectors" (`RenderShadowDetail` 2). It must be among the deferred local lights, have its range box inside the camera frustum and not be negligibly dim. There is no per-object flag. Point lights have no shadow path at all.
- **Two slots, hard-coded.** The count is fixed at two throughout the pipeline; only the shadow detail level turns them on or off.
- **Ranking.** Each frame every visible projector's priority is the screen area of an r × r × r box (r = light radius) moved along the beam and toward the camera, the same value that drives the projector texture's streaming. The top two by that area are the targets. Intensity, receivers and occlusion play no part, there is no tie-break and no hysteresis, and targets chosen in one frame are drawn in the next.
- **Fade.** A slot whose owner is no longer a target fades its shadow out (it still draws its map while it does). Only at zero does the next target take the slot and fade in from zero. The step is the frame time × the camera's speed (at least 1), so about one second when standing still. The fade is the only thing that keeps selection stable.
- **Map.** A square map as wide as the screen. Perspective from the projector's apex behind the prim (the same frustum Prism's `ProjectorFrame` describes), far plane at 1.5 × radius past the apex. Occlusion culling is off for the pass.
- **Receiving.** Five hardware comparison taps, a small normal offset and bias. Only the projector's direct diffuse and specular (and, in the legacy path, its projected reflection) are shadowed. **Ambiance is left unshadowed** on purpose in both the PBR and legacy paths.
- **Casters.** Everything the sun's pass draws: opaque, masked, rigged, avatars and attachments, and alpha-blended faces above an alpha of about 0.6. Impostored, jellydolled, too-complex or invisible avatars do not cast. The emitting prim is meant to be excluded, though not its linkset. Upstream the exclusion misses prims in static draw groups, so a projector can shadow its own light.
- **Quirk not to copy.** Projector shadows fade out at the sun's shadow distance and return lit past it, so their reach depends on directional shadow settings.

BoxxyViewer later generalised this to a configurable count. It is useful as evidence of what worked, not as code to copy:
- A count setting from 0 to 8, default 2.
- A 1.25× score bonus for a light that already holds a slot, ties broken by id.
- Resolution chosen from a memory budget: one or two maps at 2048², four at about 1400², eight at 1024².
- An optional score by receiver benefit (coverage × attenuation × brightness) instead of plain screen area.
- Map caching was tried there and measured slower.

## What Prism has to build on

| Piece | Where | Use for projector shadows |
| --- | --- | --- |
| Projector frame: origin, right/up/forward, near and far distance, tangent, aspect | `lighting::projector_frame` ([scene_lighting.cpp](../src/scene_lighting.cpp)) | Already a perspective frustum. The shadow view and projection come straight from it, so the shadow covers exactly what the projector lights. |
| Light selection: 128 lights nearest first, projector textures resident | `lighting::select` | Shadow slots are chosen from its projectors, so a light that is not lit is never shadowed. |
| Depth pipelines: opaque, masked, skinned and morphed casters, avatar blended faces as cutouts (`SkinSettings::hair_shadows`) | `Renderer::make_shadow_pipelines`, `ps_shadow` in scene.hlsl | Reused unchanged. The caster vertex shader already takes any `shadowViewProjection` relative to the camera; a perspective matrix works as an orthographic one does. |
| Caster faces and kinds, shared skin palettes and morphs | `face_caster`, `shadow_draws`, `PreparedInstance::shadow_mask` in [renderer.cpp](../src/renderer.cpp) | One pose per frame for every view. A projector's casters join the same union. |
| CPU-built indirect argument streams for shadow maps | the `!gpu_scene` branch that builds `shadow_ranges` / `shadow_operations` | The projector submission path (see "Submission" below). |
| Shadow settings page and `ShadowSettings` / `shadow_controls` | [shadow_settings.h](../src/shadow_settings.h), ui.cpp | The count and quality controls go here. |

## Goals

- A projector's light is blocked by what stands between it and the surface: hair on a face, a lamp shade, a window frame, an avatar on a dance floor.
- More than two at once where the hardware allows it, with the count chosen by the user. The default matches Second Life (two) until measurements say otherwise.
- The cost of each shadowed projector is measured and visible in captures.

Not in the first version: soft (PCSS) projector shadows, point-light shadows, shadows of local lights inside reflection probe captures, shadow caching across frames, and a separate shadow LOD for avatars. Each is listed under "Later" with what would trigger it.

## How many shadowed projectors

Second Life's limit of two comes from its fixed shadow map slots in the deferred GL renderer, not from what a projector shadow inherently costs. In Prism the cost of a projector shadow is two things:

1. **Depth drawing.** Proportional to the triangles inside the projector's cone, and mostly to the skinned triangles: every pass skins every vertex again (finding C3 in the [rendering review](performance/2026-11-10-rendering-review.md)). In the crowd capture `20261111-084354` cascade 0 drew 37.8 M triangles in about 4.9 ms on the RTX 5090, about 0.13 ms per million. A projector's far distance is at most 1.5 × 20 m radius plus its near distance, so a cone holds a room, not a region. A lamp in a house might hold a few hundred thousand triangles (well under 0.1 ms). A projector over a dance floor with 20 avatars at 0.5–0.7 M triangles each holds 10–14 M (1.3–1.8 ms on a 5090, several times that on a 4070-class card).
2. **Receiving.** A few comparison samples per pixel inside each shadowed cone. Cheap next to depth drawing, but it adds up where many cones overlap the same pixels.

So the count alone is the wrong budget: two projectors over a crowd cost more than eight lamps in an empty house. The plan is:

- **A count setting**, `ShadowSettings::projector_shadows`, from 0 (off) to 8, default 2. Eight is a first ceiling: the High atlas holds eight full-size tiles (see "Atlas"). Raise it if measurements show headroom.
- **A quality setting** that fixes the memory: the size of one shared shadow atlas. Each projector gets a tile of it sized by how much of the screen its light covers (see "Atlas"). Resolution costs memory and sharpness, hardly time: depth drawing is dominated by vertices, so the count is the speed control and quality is the memory control.
- **Measured per-map cost** in captures (casters, triangles, skinned triangles, GPU time), so the default and any triangle budget come from data.
- If measurement shows crowds make a count-only setting unsafe, add a **triangle budget**: projectors are admitted in priority order until their caster triangles would exceed it, and the rest stay unshadowed. Decided after step 5, not built up front.

## Design

### Selection

From the projectors `lighting::select` keeps for this frame, pick up to `projector_shadows`:

- **Eligible:** a valid projector frame whose cone intersects the main view frustum (a projector lighting only things off screen gets no slot), resident projector texture, nonzero colour.
- **Priority:** coverage, an estimate of how much of the picture the light falls on and how strongly (`projector_shadows::coverage`, since 2026-11-28).
  - The beam is cut into twenty cells: five directions (its axis and one toward each corner) by four steps of its range. Each cell is taken as a sphere of its own volume.
  - A cell counts three things multiplied: the share of the picture it covers; the chance that the surface seen there lies inside it; and the light's strength at that distance (its attenuation times its colour's strongest channel).
  - The chance comes from taking surfaces to be about 8 m from the eye (`typical_depth`): a surface is nearer than z with chance z / (z + 8). Without it a large light would count the same screen area once for every cell along the line of sight.
  - A worn light also counts its wearer, a sphere of 1 m radius at the light, who is certainly there. That is what puts a face light ahead of room lamps while its avatar fills a good part of the view.
  - Lights with no cell in view tie at zero and rank by the lit volume's size on screen, then by id.
  - The value is eased over about half a second, less while the camera moves, so a beam that sweeps through the view ranks by its average and does not win and lose a slot on every pass.
  - Before, this was Second Life's measure: the screen area of the lit volume's sphere, infinite with the camera inside it. "Where things stand" has why it was replaced. A tile's requested size still comes from that sphere.
- **Hysteresis:** a light that holds a slot scores 1.25× while it competes, so two similar lights do not swap back and forth.
- **Selected in the frame it is drawn,** not one frame late as in the reference.
- **Fade:** as the reference: a slot whose owner drops out fades its shadow to nothing, still drawing its map, before the next light takes the slot and fades in. Fade time is about one second standing still and shorter while the camera moves (frame time × camera speed, at least 1). The fade is a per-slot strength in the shadow constants. A light that disappears or becomes ineligible frees its slot at once.

Selection is pure CPU logic over a few dozen lights and goes in a small testable module next to `lighting::select`, not in `Renderer::draw`.

### Atlas

All projector shadows share one D32 texture, separate from the sun's array. Each shadowed projector draws into a square tile of it. This is the conventional-map form of what current engines do: Unity's HDRP and URP put local-light shadows in a fixed-size atlas with per-light tile sizes, and Unreal 4 sized each local light's map by its screen size. Memory is fixed by the quality setting, and the pixels go where the screen needs them. A projector lighting a face from a metre away fills the screen and gets the largest tile; a lamp across the room covering a few hundred pixels gets a small one.

**Sizes.**

| Quality | Atlas | Memory | Holds, for example |
| --- | --- | --- | --- |
| Low | 2048² | 16 MiB | one 2048 tile, or four at 1024 |
| Medium (default) | 4096² | 64 MiB | four at 2048, or sixteen at 1024 |
| High | 8192 × 4096 | 128 MiB | eight at 2048: every slot at full size |

Tiles are powers of two from 256 to 2048. Changing quality reallocates the atlas at the next frame start. Captures report the allocation as the sun maps do. These sizes are first choices, to be confirmed at step 5.

**Requested size.** Each selected projector asks for a tile from the screen size of its lit volume: the projected diameter in pixels of the light's 1.5 × radius sphere, moved along the beam (the same volume as its priority), times a texels-per-pixel factor of about 1.25. That is rounded up to a power of two and clamped to 256–2048. A camera inside the lit volume asks for 2048.

**Fitting.** Tile areas are summed. While the sum exceeds the atlas, the lowest-priority tile still above 256 is halved. If every tile is at 256 and they still do not fit, the lowest-priority light loses its shadow for the frame (counted). The most important lights stay sharpest and the least important shrink first. With square power-of-two tiles in a power-of-two atlas, placing them largest first in a quadtree order always succeeds once the areas fit, so packing cannot fail after fitting. Every map is redrawn every frame in this version, so tiles are packed afresh each frame and their positions do not need to be stable.

**Size hysteresis.** A light's requested size changes only after the new request has held for about half a second, so a light near a size boundary does not switch resolution back and forth. Shrinking to fit is immediate.

**Edges.** A tile's neighbours hold other lights' depths. Receivers clamp their filter taps to their own tile, inset by the filter's reach, so no tap reads a neighbour. Each frame the atlas is cleared once as a whole before tiles are drawn.

### Projection and bias

- **View and projection** from `ProjectorFrame`: looking along `forward` from `origin`, vertical half-angle from `tangent`, horizontal from `tangent × aspect`, near and far from the frame. The tile is square; a non-square projector gets non-square texels, which is accepted. Positions are relative to the camera, as in the sun maps, for depth precision far from the region origin. Each tile is drawn with its own viewport and scissor; the receiver's matrix maps into the tile's rectangle of the atlas.
- **Depth bias.** A perspective map's texel grows with distance from the light. Receivers offset along the geometric normal by a fraction of the texel size at their own depth (`2 × depth × tangent / tile size`) and compare against linearised depth. Raster bias gets its own pipeline state if the sun's (1 unit + 1.5 slope) does not suit; that is tuned on the fixture, not guessed.
- **The light's own prim is not a caster.** The frame's origin sits behind the prim, so the prim is inside its own cone and would otherwise shadow everything the light reaches. Only the light's own instance is excluded (match on `SceneLight::id`). The rest of the linkset and the avatar wearing it still cast, which is what puts hair shadow on a face lit by an attached projector.

### Casters and culling

- Same caster policy as the sun: opaque and masked faces; avatar blended faces as cutouts when `hair_shadows` is on; no HUDs, impostors or capture-only instances. This reuses `face_caster` and the caster kinds unchanged.
- In the pooled bounds pass (`prepare_bounds`), each instance's sphere is tested against each shadowed projector's six frustum planes. Membership goes in new bits of `PreparedInstance::shadow_mask` above the sun's three. That mask already drives "prepare this instance even though the main view does not see it", so shadow-only casters get poses, palettes and morphs with no further change.
- **Projector bits are not written to the GPU object record.** The retained object table's visibility word holds the main, cascade and probe bits; per-projector bits would change whenever an attached light moves, re-uploading object records every frame (the same fragmentation the probe faces cause today, "Probe faces dirty the object table" in the rendering review).
- Capacity failures follow the sun's rule: if a projector's casters cannot all be represented (palette or face capacity), that projector is unshadowed for the frame and the failure is counted, never drawn with a partial caster set.

### Submission

Projector maps use CPU-built indirect argument streams, in both the direct and indexed-indirect renderers, including when GPU visibility drives the main view:

- GPU visibility runs a full select, sort and compact over the whole retained table for each view. That costs 0.07–0.15 ms of GPU per view in recent captures (`gpu_visibility_shadow0_ms`) whatever the view holds. Eight small cones would spend about 1 ms sorting tables that are almost entirely outside them.
- A cone holds tens to hundreds of objects, so building its ranges on the CPU from `shadow_draws` (sorted by kind and index page, adjacent opaque ranges merged, as the sun path does when GPU visibility is off) is cheap, and the draws index the same shared draw records.
- Faces without a draw record fall back to direct draws, as they do for the sun.
- **In the GPU scene nothing is sorted and no face is visited** (2026-11-13). A retained object keeps its caster faces as ranges: by kind, then in index order, adjacent opaque faces merged (`CachedObject::projector_casters` in renderer.cpp). The list is made on first use and dropped when the object's faces are released or one of its scene records is rewritten, which are the only times a face's caster kind or record can change. A tile appends the ranges of each object in it, in list order, to one list per kind, and the lists become the tile's arguments as they are. Batches that may cross index pages (the default) need no page order; with page-bound batches each kind's list is ordered by page first. The first version read every face's record and sorted every tile's ranges on each frame, which cost 0.9 ms for two tiles over a crowd.

The shadow argument slot grows to hold the sun's and all projectors' arguments in one upload per frame.

If a capture later shows CPU range building for projectors is significant, a GPU path can test object spheres against the cone planes in the visibility compute shader instead. That needs no per-frame record change, because the sphere is already in the object record.

### Receiving

- Shadow constants for projectors go in their own constant buffer: per slot a matrix into its atlas tile, the tile's rectangle for clamping, depth parameters, texel size and fade strength, and per selected light a slot index (or none). They are **not** in the `Lighting` buffer, because a change of that buffer's bytes invalidates reflection probe captures (`probe_lighting_state_` in `Renderer::draw`). A slot change must not cause a probe refresh.
- `local_light()` gains a visibility factor that multiplies the projector's direct light (diffuse and specular), raised toward 1 by the slot's fade. Ambiance stays unshadowed, as in both of the reference's paths. Projector shadows have their own reach (the cone) and do not depend on the sun's shadow distance.
- Filtering: four-tap bilinear comparison, as the sun's plain filter. The projector's focus already blurs its image; a soft filter driven by focus or light size is a later step.
- Every lit branch that calls `local_light` receives: legacy, PBR, terrain, the lit fixture path, blended faces and skin. For skin subsurface light the first version uses the lit side's shadow (see "Where things stand"); a far-side lookup as the sun's is a later refinement.
- Reflection probe captures do not receive projector shadows, as they first did not receive the sun's. Probe-captured lighting from a shadowed projector is therefore brighter in shadowed areas; this is the same known limit the sun had.

### Contact shadows

Added 2026-11-29. A tile's texel and the bias that goes with it (1.5 texels and a normal offset) leave the last centimetres where something meets a surface unshadowed. The sun's maps have the same gap, closed in screen space by the contact pass; that pass now does the same for projectors.

- **Finding.** After the opaque pass, `shaders/contact_shadows.hlsl` marches the depth buffer from each pixel toward the sun, and then toward every projector that drew a tile this frame and whose frustum holds the pixel. The march is the sun's, with the same Contact length (0.3 m), thickness and samples. It ends where the projector's shadow map begins, since nothing nearer the light casts. A surface turned from the light is skipped.
- **Storing.** One RGBA8 target the size of the scene: four bits for each of up to eight projectors, the share of its light that arrives in fifteenths. The value is rounded up or down by the march's noise, so that temporal antialiasing averages the steps away.
- **Reading.** `local_light()` multiplies the projector's shadow by its contact shadow on the main view's opaque faces (`projector_contact` in scene.hlsl). It is found at the place the surface had in that frame and taken from the texels at the surface's own depth, as the sun's is. The renderer keeps the ids of the projectors a frame marched toward, and `projectorShadowFlags.w` tells each of the next frame's shadows which four bits were its own, so a slot that changes hands reads nothing stale. A light that took its slot this frame has no contact shadow until the next.
- **Settings.** **Settings > Shadows > Projector contact shadows** (`graphics.shadows.projector_contact`, on by default). It does not depend on the sun's Contact shadows: the pass and its two targets exist while either is on, and with the sun down or its contact shadows off only the projectors are marched.
- **Limits**, as the sun's: only what is on screen casts, something thinner than a pixel or deeper than the thickness setting is missed, and blended faces, reflections and probe captures get none. The value is a frame old, so a moving projector's contact shadow trails it by a frame.
- **Cost**, in the shading benchmark (captures.md, "Sun shadows") at 3440 by 1369 with eight shadowed projectors on an RTX 5090: four alternating pairs, with and without `--shading-off projector-contact`, medians of about 560 frames each. `gpu_contact_shadows_ms` went from 0.104 to 0.145 in every pair. `gpu_opaque_ms` (2.78 to 2.83) and `gpu_renderer_ms` (4.14 to 4.38) showed no consistent change: their differences ran from -0.02 to +0.06 and from 0.00 to +0.20, within what two runs of one side differ by. Not controlled: both sides presented at about 113 frames a second, so the GPU was not saturated; the scene is cubes on a floor with no avatars. Not measured in world. It is one more march per shadowed projector whose frustum holds the pixel and one lookup per such light in the opaque pass, so it grows where shadowed projectors overlap; the setting is there for that.
- **Checked offline only**, in that benchmark: with them on the picture only darkens (0.035% of pixels by more than 8 of 255, none brighter), in thin strips at the foot of cubes a projector lights, and two runs of either side differ nowhere by more than 16. Not checked: avatars and furniture in world, a night scene or one with the sun's contact shadows off, a moving projector, and the validation (debug layer) build.

### Settings and controls

- `ShadowSettings` gains `projector_shadows` (whole number 0–8, default 2) and `projector_quality` (Low, Medium or High: the atlas size; default Medium), with entries in `shadow_controls`, preferences `graphics.shadows.projectors` and `graphics.shadows.projector_quality`, and controls on the **Shadows** settings page.
- Independent of the Sun shadows toggle: projector shadows work at night with the sun off, and turning sun shadows off does not turn them off.
- `--projector-shadows N` on the command line overrides the count for a run without saving it, for captures.

### Diagnostics

Added to frame metrics and captures, with field definitions in [captures.md](performance/captures.md):

- Per frame: projector candidates, shadowed projectors, slot changes, capacity failures, atlas allocation bytes, share of the atlas in use, tiles shrunk to fit, lights dropped for lack of space.
- Per slot: requested and granted tile size, casters, draws, triangles, skinned and masked draws, indirect batches.
- GPU stage `projector_shadow_depth` (not nested in `shadow_depth`), and CPU `projector_shadow_cull_ms` / `projector_shadow_prepare_ms`.
- Manifest: count, quality and atlas size, texels-per-pixel factor, bias values and filter.

## Order of work

| Step | Files | Done when |
| --- | --- | --- |
| 1. Math, selection and atlas fitting | new `src/projector_shadows.h/.cpp`; `tests/` unit tests | Projector shadow matrix projects points to the same UV as `lighting::project`; frustum planes agree with it; selection ranks, caps, holds slots with hysteresis and fades; own-prim exclusion by id; requested tile sizes follow screen size; fitting shrinks lowest priority first, then drops; packed tiles never overlap and stay inside the atlas; size hysteresis. Unit tests pass. |
| 2. Atlas and depth (direct path) | renderer.h/.cpp, shader build entries if a new depth variant is needed | A fixture with one projector, an opaque, a masked and a skinned caster draws correct depth in its tile; off-screen casters inside the cone are drawn; two projectors draw into separate tiles. |
| 3. Receiving | scene.hlsl, a `projector_shadows.hlsli`, renderer bindings | Shadow on the fixture's wall in every lit branch; ambiance unshadowed; fullbright unchanged; no tap reads a neighbouring tile; no probe refresh on a slot change. |
| 4. Indexed-indirect and settings | renderer.cpp submission, shadow_settings.h, ui.cpp, main.cpp | Direct and indexed-indirect fixture images match; count and quality change at runtime; 0 skips all projector work. |
| 5. Diagnostics and measurement | frame_metrics.h, performance_capture.cpp, captures.md | Captures at 0, 2, 4 and 8 projectors and each quality, in a house with lamps and at a club with a crowd under projectors; per-tile sizes, triangles and GPU time recorded here. Decide the default count, the atlas sizes and texels-per-pixel factor, and whether a triangle budget is needed. |
| 6. Acceptance | `tests/renderer_shadow_smoke.cpp` or a projector variant, CMake registration | Release and validation runs pass; the in-world check the user started this from (attached side light, hair shadow on the face) looks right. |

## Tests

- Unit: matrix and plane agreement with `lighting::project`; selection cap, priority, stable ties, hysteresis, fade timing; tile requests from screen size, camera inside the volume, fitting order, dropping, non-overlapping packing for every quality, size hysteresis; settings bounds and rounding.
- Renderer smoke, direct and indexed-indirect: a caster between a projector and a wall shadows the wall; a caster outside the cone does not; a caster behind the camera inside the cone does; the light's own prim does not shadow; a skinned caster's shadow follows its pose; a fully blocked projector beside an unblocked one leaves the unblocked one's receivers lit right up to its cone edge (no neighbouring-tile reads); count 0 matches the image without the feature; changing count and quality leaves no stale shadow; capacity failure leaves the light unshadowed, not partly shadowed.
- Existing shadow, probe and capture tests still pass.

## Later

- **Soft projector shadows:** PCSS as the sun's, with the light's size taken from its prim. When hard edges look wrong on real content.
- **Caching:** keep a tile while its light, its size and every caster in it are unchanged. Most lamps are static; avatars are not. This needs stable tile placement (a cached tile keeps its place while the rest are repacked around it). When measured depth time for static lights matters. The change test must be cheaper than the probe shadow key, which costs 1.2 ms of CPU today.
- **D16 tiles:** half the memory per texel. A cone is at most about 30 m deep, so 16-bit depth may be enough. Only if the atlas's memory matters, and after checking acne and precision on the fixture.
- **Avatar shadow LOD:** a lower mesh LOD in shadow maps only. Applies to the sun as well (rendering review C3/C4).
- **Point-light shadows:** six faces per light. Second Life has none, so only as an option, and only if asked for.
- **Probe captures:** projector shadows in reflection captures, after the sun's probe map approach is settled.

**Not planned: virtual shadow maps.** Unreal 5 gives each light a 16k virtual map in 128-texel pages and draws only the pages the screen samples, caching them across frames. Two things make that fast there, and Prism has neither:
- **Clustered geometry (Nanite).** It makes drawing into hundreds of small pages cheap. Epic describes ordinary meshes as noticeably more costly under virtual shadow maps.
- **Page caching.** Animated casters invalidate their pages every frame, and Prism's heaviest content is crowds of rigged avatars.

A projector's cone is at most about 30 m deep, so a screen-sized atlas tile already comes close to the same sharpness. If virtual shadow maps are ever worth it, it is for the sun at long draw distances, after Prism splits meshes into clusters for its own reasons. [dynamic-shadows.md](dynamic-shadows.md) reached the same conclusion for the sun.

## Open questions

- **When.** The current work is the rendering performance pass ([review](performance/2026-11-10-rendering-review.md)). This adds GPU and some CPU work per frame, so it should follow the pass, or at least land after the measurements it would disturb.
- **Default count.** Two for parity with Second Life content until step 5 measures more. Content authored for SL assumes at most two shadowed projectors in view. More shadows are closer to what the light would really do, but a scene can look darker than its creator saw.
- **Atlas numbers.** The three atlas sizes, the 256–2048 tile range and the texels-per-pixel factor are first choices. Step 5 checks them on real content: a face-lighting projector up close should look sharp at Medium, and Low should still be usable on a 4070-class card.
- **Blended casters.** The reference casts every alpha-blended face above about 0.6 alpha. Prism's sun casts blended faces only from avatars (hair). The plan keeps the sun's policy so both kinds of shadow agree; changing it would change both.
