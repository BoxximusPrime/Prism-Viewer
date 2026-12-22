# Dynamic sun shadows

Status: implemented November 6, 2026, in both direct and indexed-indirect renderers. The design and initial renderer findings below explain the implementation; hardware and content acceptance limits remain explicit.

Sun shadows are enabled by default when directional lighting is present. **Settings → Graphics → Performance → Sun shadows** toggles generation and receiving immediately and saves the preference across launches. Turning it off skips shadow-map rendering; the allocated maps remain reusable for re-enabling. `--no-shadows` starts with the control off without changing the saved preference; `--shadow-depth-only` generates maps with receiving disabled for profiling. Both switches work with `--indexed-indirect`. [Measured results](performance/2026-11-06-sun-shadows.json) and [profiler field definitions](performance/captures.md#sun-shadows) accompany this implementation.

The implemented preset uses two 2048² D32 layers, 64 m receiver distance, 128 m upstream caster extension, four bilinear comparison samples, 14–16 m cascade blending, and a 56–64 m distance fade. Maps update every frame. Raster bias is 1 depth unit plus 1.5 slope scale; receiver depth bias is 0.05 world texels and geometric-normal offset is up to 0.35 world texels. These values are recorded in capture manifests. A third 2048� map covers all six probe capture directions around the active probe, independently of the main camera, and renders only while a probe is being captured. A fourth, the detail map, is fitted to the first metres of the view ("Detail map" below). The array consumes 64 MiB logical storage even with shadows disabled; actual D3D12 allocation and retained argument capacity are reported separately.

`src/shadows.cpp` owns pure fitting/culling math. `Renderer::ShadowState` owns maps, framebuffers, pipelines and frame-slot arguments. `shaders/shadows.hlsli` owns receiving and the PCSS depth contract. Six compiled depth-shader variants share scene deformation and alpha coverage. Direct opaque ranges merge adjacent compatible sections; indirect ranges additionally batch by index page and pipeline. Main-camera visibility never supplies shadow visibility. Probe capture receives from its dedicated map; the main view uses the two camera cascades and the detail map. Static probes exclude avatar casters, matching their capture policy. Changing shadow mode invalidates cached probe lighting.

The probe map is drawn for the first face of a capture and shared by the other
eleven (a capture has two passes of six faces), for static and dynamic probes alike,
with the cascade it was drawn with. Nothing is compared per face: a caster that moves
during a capture keeps its first shadow until the next one. A sun that moves more than
a quarter of a degree (a new time of day, not a day cycle) and an epoch change draw it
again. Until 2026-11-13 a static probe compared a key of every caster on each face,
which cost about 1.2 ms a frame and never matched under a day cycle, whose sun moves
on every frame. Sharing skips depth draws, probe-shadow GPU visibility dispatches and
the casters' preparation for that map.
`--no-probe-shadow-reuse` provides a profiling baseline. Main cascades still update
every frame. `probe_shadow_reused` records reuse; shadow map/draw/triangle counts
record submitted work, while caster counts still describe the prepared view.

Resource creation currently follows the renderer's existing fail-fast initialization policy: a failed shadow texture/pipeline allocation stops renderer creation with an error. This does not provide an out-of-memory recovery mode. Per-frame invalid coverage and face/palette capacity exhaustion disable affected cascades and return lit; indirect table/page availability uses direct fallback. Missing mask textures omit those faces and count the omission. No shadow-only streaming requests are added.

## Local results

Twenty-two Release captures on an i9-13900K / RTX 5090 at 2560×1440 produced 130,175 complete samples, no invalid GPU stage timings, no dropped draws, and no shadow capacity failures. The executable fingerprint matched across all captures. These are hidden, uncapped, shared-desktop runs; background compilation/testing overlapped parts of the batches. The ranges below are differences between matched per-run on/off medians, not isolated hardware guarantees.

| Workload | Renderer | Added CPU before Present | Added GPU renderer time |
| --- | --- | --- | --- |
| 7,201-draw opaque submission fixture | Direct | 0.69–0.73 ms | 0.027–0.028 ms |
| Same fixture | Indexed indirect | 0.37–0.66 ms | 0.037–0.039 ms |
| Saved SL room / avatars | Direct | 0.22–0.25 ms | 0.19–0.22 ms |
| Same replay | Indexed indirect | 0.23–0.25 ms | 0.253–0.255 ms |

The synthetic scene contains only 14,402 main triangles; it is a submission test. Opaque range merging reduces its shadow work to 1 near and 1,201 far ranges, submitted in two indirect calls. The replay has 342 main draws / 998,974 candidate triangles, and 252 shadow ranges / 2,061,650 triangles per cascade, including 31 masked and 23 skinned ranges. Each cascade uses 142 indirect submissions. Resources were settled at 451 meshes and 544 textures, with the bundle's four existing unavailable-resource observations and zero pending resources. Both paths therefore render substantial off-camera caster geometry even in this smaller room.

The raw report includes all per-run medians, p95/p99, counters, paths, commands and hashes, including the single depth-only diagnostic run per renderer. Mean per-run GPU renderer p99 increased from 2.06 to 2.25 ms in the direct replay and from 2.06 to 2.42 ms in the indirect replay. CPU/GPU wall times overlap; these values are not added to predict FPS. Crowded live scenes, moving-camera/streaming stress, visible-window pacing and 4070/4060 hardware remain unmeasured.

Twenty-one selected Release regressions and twelve D3D12/NVRHI validation regressions passed. The final four-test shadow/capture suite passed again in both builds. Tests cover independent off-camera/occluded casters, opaque merging, masked UV/cutoff behavior, missing textures, skinned updates, lit receiver branches, fullbright preservation, resize/disable/sun changes, raw-depth reconstruction and capture accounting. Direct and indirect shadow fixture screenshots are byte-identical. The saved room screenshots were also inspected; its animated replay is not an exact-pixel parity fixture.

Build sun shadows with conventional cascaded shadow maps, a dedicated depth pass, independent caster visibility, and a small percentage closer filter (PCF). Start with two cascades covering 64 m and update both every frame. Keep the depth maps usable by percentage closer soft shadows (PCSS) so that adding contact hardening later does not require replacing shadow generation.

Confirmed scope: sun first; local lights later. Target hardware is NVIDIA RTX 40 series or newer, with attractive visuals and reasonable performance. Cascade count, distance, resolution and the timing targets below are initial engineering choices to measure, not established performance results. The first implementation should remain small enough to revise from those measurements.

## What modern engines suggest

| Approach | Relevant industry practice | Decision for Prism |
| --- | --- | --- |
| Conventional shadow maps | Unity HDRP uses a map per directional cascade, one for a spot light, and six for a point light. It limits shadow maps and scales punctual shadow resolution with screen coverage. | Use cascades for the sun. Later give local shadows their own selection and work budget; lighting up to 128 local lights does not imply shadowing 128 lights. |
| Virtual shadow maps | Epic's Fortnite implementation couples virtual shadow pages tightly to Nanite. Animated geometry and moving sunlight undermined caching; its Chapter 4 implementation budgeted uncached sun shadows. Non-Nanite geometry was a particular cost concern. | The useful lesson is to budget the changing scene. Virtual page allocation, invalidation and geometry virtualization would be a separate renderer project here. |
| Cached maps | Unity HDRP defaults to updating every frame and supports less frequent updates. | Begin with fresh maps. Add reuse only after profiling shows a benefit and the relevant scene changes can be tracked correctly. |
| Soft shadow filtering | PCSS extends ordinary shadow mapping with a blocker search, a penumbra estimate, and a variable PCF filter. | Implement PCF now; preserve raw depth and projection metadata for PCSS. |

Sources: [Unity HDRP shadow resolution and limits](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/Shadows-in-HDRP.html), [Epic's Fortnite shadow implementation](https://www.unrealengine.com/tech-blog/virtual-shadow-maps-in-fortnite-battle-royale-chapter-4), [Unity HDRP update modes](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/shadow-update-mode.html), and [NVIDIA's PCSS paper](https://developer.download.nvidia.com/shaderlibrary/docs/shadow_PCSS.pdf).

These comparisons favor cascades for Prism's current conventional meshes and forward material shading. They do not imply that Prism needs a deferred renderer, ray tracing, a render graph, virtual geometry, or temporal reconstruction before it can have useful dynamic shadows. PCSS itself is an approximation; it will not fix missing casters or inadequate shadow-map resolution.

## Renderer findings before implementation

| Current code | What exists | Shadow integration |
| --- | --- | --- |
| [Renderer::draw](../src/renderer.cpp) | D3D12 through NVRHI; CPU preparation, optional GPU indirect visibility, reflection capture/filtering, opaque, transparent, tone mapping, UI. No world shadow pass. | Insert depth rendering before the main opaque and transparent passes. Keep existing queue and frame ownership. |
| [PreparedInstance and draw lists](../src/renderer.cpp) | World transforms and bounds are computed before main-camera occlusion. Later preparation accepts only main/probe survivors. | Add per-cascade caster membership before main occlusion. Prepare the union of required views, including shadow-only skins. |
| [IndirectState](../src/renderer.cpp), [indirect ABI](../src/indirect_abi.h) | Shared object/material tables, bindless geometry/textures, immutable index pages. Records are built from the main opaque list; only adjacent records on the same page currently form a batch. | Reuse this machinery, but extend its input and lifetime rules. Existing main arguments are not a shadow list. |
| [indirect_cull.hlsl](../shaders/indirect_cull.hlsl) | Perspective camera sphere test; rejected records get zero index counts. | Do not dispatch this camera culler for orthographic cascades. Initial shadow culling stays on the CPU. |
| [scene.hlsl](../shaders/scene.hlsl) | Direct and indirect variants share material shading, skin/morph deformation, and separate sun, sky, probe and local-light contributions. | Share deformation and coverage logic with depth shaders. Multiply only the direct sun terms by shadow visibility. |
| [camera.cpp](../src/camera.cpp), [view_distance.h](../src/view_distance.h) | Right-handed view, 60-degree vertical FOV, 0.1 m near plane, 128 m draw distance; conventional depth cleared to 1. | Keep these conventions. Shadow receiver distance can be shorter than the scene draw distance. |
| [WorldScene](../src/world_scene.cpp), [avatar frame](../src/avatar_frame.cpp) | World instance publication includes off-camera objects. Texture residency and avatar detail already depend on camera demand. | Resident off-camera casters are available, but their texture/LOD quality is not guaranteed to match visible objects. |
| [FrameLighting](../src/renderer.h), [main.cpp](../src/main.cpp) | Environment sun direction/color, up to 128 selected local lights, reflection-probe epoch/revision handling. Normal viewing currently supplies the deterministic midday environment. | Consume the existing sun inputs; this feature does not add time-of-day/environment protocol support. |
| [Metrics](../src/frame_metrics.h), [performance captures](performance/captures.md) | Optional CPU/GPU pass timing, workload counters, asynchronous completion and capture manifests. | Add shadow cost and coverage to this profiler instead of creating another system. |

Two existing measurements illustrate the workload, without predicting shadow performance:

- The [November 6 wall-facing capture](performance/2026-11-06-live-occlusion-audit.json) submitted 1,069 main draws after rejecting 1,157 potential draws by occlusion. Many rejected objects can still be shadow casters. Its 2.44 seconds of stationary-camera data cannot establish moving-camera or shadow cost.
- The later capture in the [UI cleanup audit](performance/2026-11-06-live-round4-audit.json) had 4,309 main direct draws, including 2,449 transparent draws, on an RTX 5090 at 3440 by 1369. It is a different camera/workload, not an on/off comparison. Total main draws are neither an opaque caster count nor a shadow-pass count.

For the requested 5,000–9,000-draw scenes, simply repeating the main draw loop for every cascade would multiply CPU submission and vertex work. Lowering map resolution mainly reduces raster work; it does not remove those submissions or the vertices being transformed.

The implemented view split keeps camera occlusion out of shadow visibility:

```mermaid
flowchart TD
    A[Ready instances and current poses] --> B[World transforms and bounds]
    B --> C[Camera frustum and occlusion]
    B --> D[Sun caster volumes]
    B --> E[Probe frustum]
    C --> F[Shared preparation for required views]
    D --> F
    E --> F
    F --> G[Shadow depth maps]
    G --> H[Main opaque and transparent shading]
    F --> I[Probe capture with sun shadows disabled]
```

## Initial shadow settings

| Item | Starting choice |
| --- | --- |
| Light | Existing environment sun only |
| Receiver coverage | Two camera-depth intervals: 0.1–16 m and 14–64 m |
| Transition | Blend visibility across 14–16 m; fade to unshadowed sunlight across 56–64 m |
| Storage | One 2048 by 2048, two-layer, single-mip D32 texture array with typeless backing and depth/SRV views |
| Logical depth memory | 32 MiB, calculated as `2 * 2048 * 2048 * 4`; report actual allocation separately |
| Updates | Clear and redraw both active layers every rendered frame |
| Filtering | Four fixed bilinear comparison samples per selected cascade; eight in the overlap band |
| Casters | Resident opaque and alpha-masked scenery, terrain, avatars and attachments; blended faces on avatars as cutouts, while the setting is on |
| Receivers | Lit opaque, masked and blended surfaces using the existing sun term |
| Reflection captures | Sun remains unshadowed in probes initially |
| Missing or disabled coverage | Visibility 1; never sample a stale or uninitialized map |

Two cascades are the first measured preset, not a quality ceiling. If near detail or distance transitions fail visual acceptance, compare three/four cascades and longer coverage against this baseline. More cascades improve resolution distribution but also repeat overlapping geometry. Do not automatically solve distant aliasing by increasing every map to 4096.

The existing 128 m draw distance remains unchanged. The 64 m shadow distance and unshadowed reflection captures are visible quality limits. Blend surfaces receive shadows but do not cast, with one exception: glass and blended foliage lack their own shadows. Do not silently turn them into cutouts.

The exception is blended faces on avatars, such as hair, while **Hair casts shadows** on the Skin settings page is on (`SkinSettings::hair_shadows`, preference `graphics.skin.hair_shadows`, on by default; it reaches the renderer each frame with the frame's skin settings and is independent of skin shading itself). They cast through the masked caster pipeline, keeping what is at least half opaque: their base map's alpha times the base colour's alpha, as the main view blends them (`blendShadowCutoff` in `ps_shadow`). Without it, hair shades neither the head and shoulders under it nor the ears it covers, and sunlight through thin skin ([skin shading](skin-shading.md)) comes through ears under hair. Only faces of instances that belong to an avatar cast this way; HUD attachments and impostors do not. The cost is the hair's triangles drawn into each cascade that holds the avatar, with an alpha test; it has not been measured on a crowd, and the setting is there to turn it off if it costs too much. Changing the setting rebuilds every retained object's caster list once and invalidates reused probe shadows. Captures record it as `sun_shadows.avatar_blend_casters` in the manifest.

## Cascade fitting and caster visibility

Compute each receiver slice from the actual camera FOV/aspect and its depth interval, including the overlap. Use a stable enclosing sphere to obtain a square light-space XY footprint. For a fixed FOV/aspect/split, its extent should not shrink and grow as the camera rotates. Snap its light-space center to world units per shadow texel and pad for snapping plus the filter footprint. This trades a little resolution for stable motion. Texel snapping and carefully fitted depth bounds address common shadow-map artifacts. [Microsoft's shadow-depth guidance](https://learn.microsoft.com/en-us/windows/win32/dxtecharts/common-techniques-to-improve-shadow-depth-maps).

Use `sun_direction` as the direction from a receiver toward the light; the light camera looks along its negative. Choose a nonparallel up vector, validate finite inputs, and use one consistent right-handed matrix convention. Degenerate direction or no directional illumination disables the pass for that frame.

For each cascade, extend the receiver volume **toward the sun** to find possible casters. Start with a finite 128 m upstream extension as an explicit coverage limit, independently of the 64 m receiver distance. Transform existing conservative instance spheres into the common light basis and test against the padded XY footprint and extended depth interval. Include the full sphere extent when fitting the final depth range of accepted casters and receivers. An object behind or outside the camera can still intersect this volume; a camera-hidden roof can shadow the room below it.

The first culler is one scan over ready instances, testing both cascades and storing a membership bitmask. Do not build a new spatial index yet. Do not use camera occlusion, the camera-visible flag, or the existing perspective compute culler to reject shadow casters. Culling must remain conservative within the declared casting volume. Very distant upstream casters and unloaded geometry remain outside this version's guarantees.

After main occlusion, prepare transforms, validated skin palettes and morph parameters once for the union of main, probe and shadow views. Reuse the same evaluated pose in all passes. The current early-out for objects invisible to main/probe views must include the shadow bitmask. A cascade that has no valid casters still gets a clear map.

Keep main/probe admission priority at the existing face and palette limits. Shadow-only candidates must not consume capacity that previously rendered visible scenery. If a bounded union/table/palette allocation cannot represent a cascade completely, disable that cascade and count the overflow; never leave an arbitrary partial caster set or silently remove main-view content. During overlap, use whichever valid cascade covers the receiver. If neither does, return visibility 1.

## Depth rendering and material coverage

Use a dedicated shadow vertex path and two coverage paths:

1. **Opaque depth:** transform position, apply the existing morph/skin deformation when needed, and write depth with no material pixel shader. No lighting, texture sampling, full material upload, or transparent sorting. Merge contiguous sections within an instance when they share opaque coverage, sidedness and deformation; skip hidden sections and keep incompatible ranges separate.
2. **Masked depth:** run a small coverage pixel shader that samples only what determines alpha rejection. Reuse the scene's UV transformations, planar mapping, cutoff rules and skin/morph UV changes. PBR masks use factored base alpha; legacy masks currently test texture alpha. Fixture and terrain paths also need their own existing coverage semantics preserved.

Extract the shared deformation/coverage helpers from `scene.hlsl` where needed; do not fork an independently maintained copy. PBR terrain needs the same layer weights, triplanar base-alpha samples and weighted cutoff as `terrain_pbr.hlsli`, without its normal, ORM and emission work. Fully opaque terrain can use the cheap path.

Match the visible renderer's single/double-sided material policy, including fixture/terrain behavior and mirrored transforms. Use separate raster states where needed. Do not globally render only back surfaces as an acne workaround: thin walls and foliage would lose shadows. Opaque fullbright/emissive objects still block sunlight, even though their own unlit/emissive contribution is not darkened.

For a required mask texture that is not resident, initially omit that face from casting and report it. Treating the white fallback as opaque would create large false blockers. This permits temporary light leaks while streaming; use existing texture requests and bounded demand if this proves common. No new asset cache or shadow-only mesh downloads in the first version. Existing off-camera avatar LODs may produce coarse silhouettes; measure this before adding shadow demand to avatar quality selection.

### Submission in both renderer modes

Implement the direct depth path first as a correctness reference. It must already avoid the full `draw_face` material/lighting setup. Direct mode remains supported; do not change the default renderer merely to make shadow measurements look better.

For indexed indirect mode, extend the existing record builder to cover the accepted main/shadow union. A concrete small extension is to retain the main opaque records as a prefix, append shadow-only records, and retain a per-face mapping to its record. Keep main operations and the main compute limit restricted to the prefix. This preserves main visibility and transparent ordering.

Build separate CPU-culled argument streams for each cascade, grouped by shadow raster/coverage pipeline and index page. Each argument's `firstInstance` selects the corresponding shared draw record through the existing draw-record index buffer. Derive opaque merged ranges from the same geometry; masked draws retain the appropriate face record. The shadow vertex shader uses the object's world matrix and the current cascade matrix, not its camera WVP.

Share object/material records, vertex/texture descriptors, skin palettes and morph buffers across views. Mark material slots used by shadow-only records before the current reclamation pass. Retain their meshes, textures and index pages through the frame fence. Include shadow-only resources in descriptor population and frame references. Keep a direct fallback for an index page that is still being built or for existing indirect capacity limits.

There is no need for a new GPU culling pipeline initially: the CPU has already determined caster membership. Separate shadow argument buffers prevent main visibility dispatch from overwriting them. Count actual indirect submissions separately from logical draws; batching reduces API work but does not eliminate geometry processing.

## Resource and shading integration

Add a small shadow state owned by `Renderer`: the array, one depth framebuffer per layer, pipelines, binding layouts, comparison sampler and frame constants/arguments. Keep pure cascade math in a small testable module. Add a shared `shadows.hlsli` receiving function, conceptually `sun_visibility(world_position, geometric_normal, camera_depth)`, returning a value in `[0,1]`. No general light scheduler or pass framework is needed.

NVRHI is pinned at `bf0bbd9b666a7297492beb1999a4ddc0dfded143` in [CMakeLists.txt](../CMakeLists.txt). Its D3D12 backend maps D32 to an R32 typeless resource, an R32 float SRV, and a D32 float DSV when typeless backing is requested. Its comparison sampler is hardcoded to **LESS**. Use conventional depth, clear 1, a comparison reduction sampler, linear min/mag filtering, no mip filtering, and a lit border. Explicitly reject receiver coordinates outside valid XY/depth coverage. Verify this with the pinned backend rather than assuming a configurable `LessOrEqual` sampler.

Keep depth generation on the existing graphics queue. Transition the array from depth writes to shader reads before receiving passes and back on the next frame. Do not bind the receiving SRV while writing that resource. One shared array is sufficient because generation and sampling are ordered on this queue; three CPU frame slots do not require three copies of the depth maps. Constants, descriptor mutations, argument uploads and retained resource references must still follow frame-slot/fence rules. Retire resized/replaced resources safely; ordinary window resizing only changes fitting/aspect, not the chosen map resolution.

Start with small slope-scaled raster bias and a clamped receiver offset based on geometric normal and world units per texel. Keep comparison depth bias scaled to the fitted light-depth range. Tune against contact gaps and acne on terrain, thin walls and clothing; do not use normal-map detail to move the receiver. Record bias settings in captures. Do not migrate the main renderer to reversed Z for this feature.

Select cascades using positive camera-forward depth and blend the two visibility results only in the overlap. PCF averages depth comparisons rather than blurred depth values. [Microsoft's cascade filtering guidance](https://learn.microsoft.com/en-us/windows/win32/dxtecharts/cascaded-shadow-maps).

Apply visibility to **direct sun diffuse and specular** in all lit shader branches: legacy, PBR, classic terrain, PBR terrain and the lit fixture path. Leave sky/probe ambient, local lighting and emission unchanged. Preserve fullbright behavior. Blended receivers use the same function while retaining their existing blending/depth-write policy. Evaluate no sun shadow samples when the contribution is absent.

Reflection captures must explicitly disable sun-shadow sampling. Camera-fitted cascades cannot consistently cover all probe faces, and baking their moving coverage into cached probes would produce view-dependent lighting. This leaves indirect light/reflections too bright in some shaded areas; proper probe shadow coverage is separate follow-up work. The existing camera-picking depth buffer remains independent.

Handle first frame, enable/disable, logout, region epoch changes, sun changes, resize and failed allocation explicitly. Rebuild current maps before use; bind a valid lit fallback when unavailable. No synchronous GPU readback or new per-frame CPU/GPU wait belongs in normal shadow rendering.

## Keeping PCSS inexpensive to add

Preserve the ordinary sampled depth texture alongside hardware comparison access. PCSS needs raw blocker depths; a comparison-only abstraction or a blurred/moment-only texture would obstruct it. D32 with an R32 SRV supports both uses. [NVIDIA's PCSS integration guidance](https://developer.download.nvidia.com/whitepapers/2008/PCSS_Integration.pdf).

Keep these values with each cascade: world-to-light/clip transform, light-depth minimum and span in meters, world-space XY extent, inverse resolution, split/overlap distances and validity. They already help fitting, bias and debug views; avoid adding an unused PCSS subsystem now.

The later PCSS filter will point-sample blocker depths, average only blockers, estimate softness, then use comparison filtering with that radius. A search with no blockers returns fully lit. It reuses the depth pass and caster lists; the extra cost is primarily receiver sampling, including blended overdraw. [PCSS algorithm](https://developer.download.nvidia.com/shaderlibrary/docs/shadow_PCSS.pdf).

For Prism's directional sun, use angular radius and blocker/receiver separation. Reconstruct light-forward distance with `d = depth_min + stored_depth * depth_span`. The origin is arbitrary, so `depth_min` may be negative; blocker/receiver differences are in meters. The proposed directional-light approximation is:

```text
separation_m = max(receiver_d - average_blocker_d, 0)
filter_radius_m = tan(sun_angular_radius) * separation_m
filter_radius_uv = filter_radius_m / cascade_xy_extent_m
```

This is the directional geometry to implement and test; do not copy a perspective spotlight's depth-ratio formula onto normalized orthographic depth. Use an unbiased receiver depth for physical separation and a separately biased comparison depth. Raster bias also shifts stored depths, so validate contact hardening against bias settings.

Keep search/filter radii and sample counts bounded. Increase cascade padding with the maximum supported footprint; arrays prevent cross-layer reads but do not supply missing edge casters. Use a consistent sun angular radius across cascades and blend visibility, so softness is expressed in world units. Start PCSS experimentation on the near cascade with a fixed sample pattern. Prism has no temporal shadow reconstruction in this path, so randomizing a sparse filter every frame would introduce visible noise. Wider filters may require receiver-plane bias; leave that work with PCSS rather than guessing its final kernel now.

## Soft shadows as implemented

`cascade_soft` in [shadows.hlsli](../shaders/shadows.hlsli) is the soft path. It runs for opaque faces in the main view, on the detail map and the near cascade, and on the far one when Soft far is on; softness 0 goes back to `cascade_visibility`, the plain four-sample filter. Its header comment carries the reasoning for each part. The parts, in order:

1. **Per-texel comparison.** Every depth is read with `Gather` and compared at its own texel centre: against the receiver's plane (from the screen-derivative face normal) where that plane is nearer the sun than the receiver, and against the receiver's own depth where it is not. The bias is a twentieth of a texel and does not grow with slope; the plane's slope is clamped at 32.
2. **Blocker search.** `shadowSamples.x` gathers on a spiral that is denser toward the receiver. A texel counts only from inside a cone three times the sun's angular radius, so the ground around a receiver is never one of its blockers. The mean height of what counted gives the penumbra, `height * tan(radius)`, up to the Penumbra setting. Where every search sample is nearer the sun (cone or not) the result is 0 and nothing else runs.
3. **Near filter** (`shadow_near`). The sixteen texels around the receiver under a cubic B-spline, in four gathers. It has everything where the search found nothing or a penumbra under 1.5 texels.
4. **Wide filter.** `shadowSamples.y` gathers over a disc as wide as the penumbra, counting every blocker. Between 1.5 and 3 texels of penumbra the two filters are blended, so there is no line where one takes over. Beyond that the result is the darker of the wide filter and the near filter's share for low blockers (under a third of the height the penumbra was measured from, fading out by two thirds), which keeps a sharp shadow for something low inside the soft shadow of something high.
5. **Faces turned away from the sun.** The near filter alone, against the receiver's own depth, then faded to no light over the first seven degrees past edge-on. Faces whose shading normal is far from the face normal (foliage, hair) skip the fade.
6. **Noise.** One direction and one radial shift per pixel (interleaved gradient noise and a hash), each stepped by its own irrational amount per frame while temporal antialiasing is on.

### Findings of 2026-11-28

Reported: with soft shadows on, a hard edge down an avatar's neck and legs that no slider changed and that softness 0 did not have; ragged streaks along the shadow edges of a large statue.

- **The hard edge was not the filter.** The soft path gave every face turned away from the sun no light, and faded the light out ahead of the first such face by the angle between each face and its smooth normal. On anything round that drew a hard, scalloped terminator. Softness 0 never did either, which is why it looked softer. Both are gone; the smooth normal's falloff is the terminator again.
- **Softness cannot act at avatar scale with these maps.** The near cascade's texel is 2 to 2.6 cm (16:9 to ultrawide), and a penumbra has to pass 1.5 texels before the wide filter does anything: a blocker has to stand about 2.2 m above the receiver at 1 degree, 0.75 m at 3 degrees. A chin over a neck is a few centimetres. Until the near texel is several times smaller (a third, tighter cascade around the camera's subject would do it), the softness and sample sliders change nothing on an avatar's own shadows, and the edge there is the near filter's, about two texels wide. The detail map, below, is that cascade.
- **The streaks were the noise.** It slid across the screen 5.588238 pixels a frame, which turns it three fifths of a turn each time, and two pixels across and one up is a fifth: every pixel on such a line kept to the same five rotations, and the lines showed along shadow edges.
- **The filter bias grew with the receiver's slope**, on top of the raster bias, and lifted the shadow of whatever touched a steep face off it by a different amount per face. The plane comparison needs none of it.
- **The switch between hard and soft was a line**: a penumbra under 1.5 texels took a different filter with nothing between.
- **The search was blind near the receiver** (few samples there, uniform spacing) and counted the receiver's own surroundings as blockers on a slope.

Tried during this pass and dropped:

- Comparing a turned-away face against its own plane. What shadows it is the front of the same object, barely nearer the sun and well under that plane, so the texels that hid it stopped counting and the face came out striped at the map's texel rows.
- Giving each blocker to one filter by its height and adding the two results. A depth map holds only what is nearest the sun: just inside the edge of a high blocker's shadow, the low blocker behind it is missing from the texels around the receiver and present further out, where only the wide filter looks, and it was not counting low blockers. Light came in beside anything standing in a longer shadow.
- Ending early when the cone-weighted blocker count was full. Low blockers leave the cone a few centimetres out, so the count was almost never full and the wide filter ran across every umbra.

Still true:

- Under a low sun (14 degrees from the face, in full under 7) a filter that hides half hides all (`full` in `cascade_soft`), since 2026-12-21. Second Life's sun term on legacy materials, the lesser of N·L and the shadow, makes full light there of the 4% a filter still lets through, so every shadow edge lay about a texel inside its caster's: at 3.6 degrees a lit strip of up to 33 cm (cascade 0) or 1.3 m (the 64 m ring) at the foot of a wall, a shadow that ended too soon, and none from a thin post. The filters also lie up to 0.4 texels further from the sun along the face than the receiver, which stays what they compare against, so no phase of the texel grid leaves a strip. Only flat faces get it, those whose own normal and shading normal are within half a degree (none past 1.2): a ball's own shadow half covers it where its light runs out, and doubled cut notches into the lit side. The plain filter (softness 0) is as it was. Cost not measured: 64 instructions of about 52,000 in the opaque entries, no reads.
- Terrain under a classic sky takes the shadow as a share of its light (`scene.hlsl`), where Second Life takes the lesser of the two. On level ground under a low sun the lesser left out every shadow lighter than the sun's height, so thin and distant ones broke up or went missing.
- At a low sun a texel is long on the ground (2.6 cm by 25 cm at 6 degrees), and where a shadow starts on a face turned just away from the sun the edge shows the map's steps drawn out along the face. Softness 0 shows the same steps, a little harder.
- [projector_shadows.hlsli](../shaders/projector_shadows.hlsli) has its own soft filter with the same hard switch at 1.5 texels and the older noise.
- The cost, measured 2026-12-04 at Mindful Cove at 3440 by 1417 (`doc/performance/2026-11-10-rendering-review.md`, Where things stand): soft shadows add about 1.2 ms to the opaque pass over the plain filter (1.45 before the change in the next point), of the 3.25 ms sun shadows cost there in all. One more gather in the search costs 0.14 ms, so the search of four is about 0.55; the near filter's four gathers are about 0.5; the wide filter is the rest (0.7 more at 16 gathers than at 4). Per pixel in a penumbra it is the search, four gathers for the near filter and the wide filter, each with arithmetic per texel where the old one used comparison samples; in a full umbra it is the search alone; a lit pixel facing the sun pays the search and the near filter to find nothing.
- Since 2026-12-04 a legacy material's face whose shading normal is turned from the sun does not look for the sun's shadow at all, soft or plain (`scene.hlsl`, `shade`): no term there uses it. Hair still looks, for the light through it. With rejected fragments (back faces, cut-outs) leaving before the lighting, that took 0.83 ms off the frame at the same spot with the picture unchanged; the agent switches `debug.sun_skip` and `debug.reject_early` false put the old behaviour back. PBR faces still look: `pbr_terms` floors the cosine, so the skip would not be exact there, and it measured as no gain.

Checked in the offline replay at the sunset preset (sphere, cylinder and terrain, against the plain path through a temporary debug switch), not yet against avatars in world. Saving anything under `shaders/` reloads it in every running viewer, so a debug view goes to the person's viewer too unless it is gated on something only the test viewer has (here, the replay camera's exact position).

## Detail map

Added 2026-11-28, after the findings above. A fourth map (layer 3, `shadows::detail_map`) is fitted to the view from 0.1 m out to **Settings > Shadows > Detail range** (`graphics.shadows.detail_range`: 5 m by default, up to 10; under 1 there is no detail map and nothing below runs). It is fitted as a cascade is: the bounding sphere of that slice of the view, padded for the widest filter, snapped to its texels.

| Map | Width at 16:9 | Texel | Width at 21:9 (3440 by 1440) | Texel |
|---|---|---|---|---|
| Detail, 5 m | 13.7 m | 6.7 mm | 16.6 m | 8.1 mm |
| Cascade 0 | 41.9 m | 20.5 mm | 51.5 m | 25.1 mm |

- **Receivers.** `sun_cascades` gives a receiver the tightest map it projects inside, whatever its view depth: the detail map, then cascade 0, then cascade 1. Each has the same border, a filter guard and then a tenth of the half width blended into the next map out (`cascade_share`). The soft path always runs on the detail map.
- **Casters.** A caster is drawn into every map whose volume it touches, less the maps it cannot matter to. One that lies wholly inside the detail map's own region, clear of the border by the reach of a filter in cascade 0, is left out of cascade 0, as one inside cascade 0's region already was left out of cascade 1 (`Cascade::covers`). So what stands right in front of the camera moves from cascade 0 to the detail map; what straddles the detail map's edge, or is large and stands over it, is drawn into both.
- **Smallest caster** counts texels of each map, so the detail map keeps casters a third the size of those cascade 0 keeps: 2.7 cm across at the default 4 texels, against 8 cm. Fingers, lashes and jewellery cast there.
- **Depth range.** Like cascade 0 it takes the depth range of the maps around it: it serves every receiver that projects inside it and is the only map holding the casters it covers.
- **Drawing.** To the renderer it is one more sun map: bit 3 of a caster's mask, GPU visibility view 5 (`visibility_shadow_detail` times its list, nested in `shadow_depth`), capture fields `shadow_3_*`, and `detail_range_m` in the manifest's `sun_shadows`. The array was four layers, 64 MiB, until the cached rings (below) made it eight.

What it changes for softness: a penumbra passes 1.5 texels of the detail map from a blocker 58 cm above the receiver at softness 1 and 19 cm at softness 3 (21:9: 70 cm and 23 cm), where cascade 0 needed 1.8 to 2.2 m and 0.6 to 0.7 m. Softness now acts on an arm over a body, or a body over the ground. A chin over a neck is still under that; there the gain is the near filter's edge, about two texels: 1.3 to 1.6 cm wide where it was 4 to 5.

Checked in the offline replay at the sunset preset, Detail range 5 against 0 from the same camera: the same shadows, differences only along their edges, which are narrower; the steps where a shadow starts on the terrain at a low sun are a third the size and did not show from 5 m; no seam where the detail map hands over to cascade 0; no acne on a sphere and a cylinder up close. With the camera 4 m from a sphere, that sphere left cascade 0 for the detail map: cascade 0 went from 8 casters and 3,171 triangles to 7 and 2,208, and the detail map drew 6 casters and 3,139 triangles.

Not measured: its cost in a real scene. It is one more visibility list and one more depth pass each frame, with the casters at the detail map's edge drawn twice, and more samples of the wide filter fall on distinct texels. In the replay (8 instances, 1280 by 720, frame pacing held at 118 Hz by something other than VSync, so not a controlled comparison) `gpu_shadow_depth_ms` went from 0.057 to 0.082 and `gpu_renderer_ms` from 0.45 to 0.49: that scene says nothing about a crowded one. Not checked: avatars in world, where a finer texel could show a mismatch between the pose a caster is drawn with and the one it is shaded with as acne.

**Detail blur (2026-12-10).** Close up, the detail map's edges showed its texel steps: its near filter is two of its own texels, a third of cascade 0's. `cascade_soft` now gives the detail map a narrowest penumbra, `shadowSamples.w`: **Settings > Shadows > Detail blur** (`graphics.shadows.detail_blur`, default 1) times cascade 0's near filter (1.5 of its texels as a radius), so its edges are as soft as cascade 0's while its shadows keep their finer shape and small casters. 0 is the old edge. Under that floor every lit pixel in the detail map runs the wide filter (16 gathers more than the near filter's 4); the low blockers' sharp shadow under a wide penumbra returns only once that penumbra is twice the floor. Not yet measured: its cost on `gpu_opaque_ms`, and how it looks on an avatar in world.

**Lens (2026-12-13).** `shadows::fit` cut the view's slices for the default 60° lens whatever lens the camera had. Through a longer one (photo mode's) a subject framed as before from further off lay past the detail map, under texels of cascade 0 or 1 that were larger on screen by as much as the lens magnifies: through 20°, a chart 5 m away had cascade 0's 2 cm texels under shadows drawn 3.3 times the size. The slices are now the lens's own. With zoom = tan 30° / tan(fov/2), the detail map reaches Detail range times zoom (no further than half of cascade 0 where that is more than Detail range), cascade 0 ends at 16 m times the root of zoom, 48 m at most, and cascade 1 begins 2 m before that. At 20° (zoom 3.3) a Detail range of 2 m reaches 6.5 m and cascade 0 ends at 29 m; at 8° (zoom 8.3), 16.5 m and 46 m. A slice through a longer lens is narrower, so its sphere, and so its texels, stay near the size they had. A lens wider than the default keeps the default's fit, and at the default nothing changed: the test scene's 60° views drew the same casters and triangles into cascade 0 and the detail map before and after (`shadow_0_*`, `shadow_3_*`). Checked in the test scene ([test scenes](test-scenes.md), `shadows`, the station through 20° and 8°): the charts' fin shadows are narrower and keep their gaps. One pair of captures from the station with the new build, 8° against 60°: `gpu_shadow_depth_ms` 0.117 and 0.121, cascade 0 at 6,899 and 14,124 triangles. Not measured: a long lens in world, where a cascade 0 that reaches 48 m takes in casters the cached 64 m ring had held.

## View cull and cached rings (2026-12-04)

Two cascades and the detail map are enough inside 64 m: 0.8 cm, then 2.5 cm, then about 10 cm a texel at 21:9. What more maps buy is range, and range is cheap only if far maps are not drawn every frame.

**Casters the view cannot receive from.** A stable map is a square around a bounding sphere of its view slice, so the view receives on a part of it (15 to 35% of cascade 1's 202 m square, by the camera's pitch). `shadows::Receivers` keeps, in cascade 0's light plane, the convex outline of where shadows are received: the corners of the view frustum cut at 64 m of depth, and for the water's planar reflection the mirrored frustum cut by the main view's depth range and the water plane. `Receivers::reach` passes a caster whose sphere is within `receiver_guard` (a penumbra and four texels of cascade 1) of an outline and not below its lowest receiver along the light; the rest lose bits 0, 1 and 3 of their mask (`settle_caster`), and `shadow_reach_culled` counts them. If the outline cannot be built the cull is off for that frame. The rings and the reflection probe's map are not culled this way: they serve every direction. The old viewer gets the same reduction by refitting each split to the visible points every frame, which is what makes its shadows crawl; this keeps the stable fit.

**Rings.** `shadows::ring_radius` is 64, 128 and 256 m. A ring is a square centred on the camera's position when it was drawn, wide enough for its radius plus a slack of an eighth of it (`ring_extent`: 162, 323 and 644 m, so 8, 16 and 31 cm a texel), with a fixed depth range. The 128 and 256 m rings are in use when Shadows > Distance and the draw distance exceed 64 and 128 m; the 64 m ring only with Cache 16 to 64 m, where it replaces cascade 1. The array holds a layer per ring and one spare (layers 4 to 7; 8 layers, 128 MiB).

- **When a ring is drawn.** At once and whole when it has never been drawn, the camera is a slack from its centre, or the sun has turned a degree. Otherwise when the camera is half a slack away or the sun a quarter of a degree; or, its interval since the last drawing passed (Distant update interval, in frames, doubled for each ring out), when the sum of its casters' keys differs from the drawing's or a caster in it moved or is posed (`Ring::moved_far`). Casters that move only near the camera, where the view's own maps serve, make it due after eight intervals (`Ring::moved_near`). A ring with nothing changed is not drawn (`shadow_rings_idle`).
- **How.** Into the spare layer, as the map `shadows::ring_map` (bit 4, GPU visibility view 6), one part a frame: casters are dealt into parts by a hash of their id, half the interval's frames and 16 at most. The drawing replaces the ring's layer when its last part is done, so a ring is never seen half drawn. One ring is drawn at a time, the most overdue first. If the camera leaves the slack while a ring is being drawn it is started again.
- **Receiving** (`sun_cascades` in `shaders/shadows.hlsli`). One loop over the maps a receiver can take its shadow from, tightest first: the detail map, cascade 0, cascade 1 or the 64 m ring in its place, the 128 m ring, the 256 m ring. Each gives what projects inside it short of its border and the next gives the rest. The view's own maps serve to 64 m of view depth and over the last 8 m give way to the rings, which also take what those maps do not cover; shadows fade over the last eighth of the reach, which is by distance from the eye, not depth. Rings use the plain filter (the 64 m ring the soft one where the far cascade's soft filter is on). With no ring in use cascade 1 takes all that the first two leave, as before the rings. Why it is a loop, and written as it is: What the lit shader's speed hangs on, below.
- **Latency.** A caster that moves in a ring shows there up to an interval and its parts late: 8 frames in the 128 m ring at the default, 16 in the 256 m ring.

Checked in the offline replay: the picture is identical with the view cull on and off at three poses; with the ring redrawn every interval, in parts or whole, it is identical to the idle ring's; Distance 64 against 256 differs only past 64 m, where the shadows now continue; from 180 m the 256 m ring shadows the scene and Distance 128 does not; the direct renderer draws the rings too. Cache 16 to 64 m gives the same shadows with coarser edges on walls the sun grazes. The loop gives the picture of the first version pixel for pixel at two poses, with Distance 64 and 256 and with Cache 16 to 64 m (exposure fixed: automatic exposure drifts between pictures). Counts and timings in a crowded scene are in the review (`doc/performance/2026-11-10-rendering-review.md`, Where things stand). Not checked: the rings' borders in a large scene, a sun that moves, shadows in the water's reflection.

### What the lit shader's speed hangs on (2026-12-04)

The lit pixel shaders run at speeds that come in steps and depend on how `sun_cascades` is written, not on the work a pixel does: the captures below have sun shadows off, so no lookup runs in any of them. RTX 5090, driver 32.0.16.2140. The cause is in the driver's compiler and cannot be seen from here (a guess: how many values it must hold at once across the soft filter, which every caller inlines); what follows is what was measured.

The lit shader inlines `sun_cascades` ten times: `sun_light` is called at four places, each with a soft and a plain copy, and `sun_visibility` at two more. So every filter call written into it is compiled ten times.

Offline replay, 3440 by 1417, the window in the foreground, `gpu_opaque_ms` (median of 550 frames; the same shader measured twice gave 0.397 and 0.408):

| `sun_cascades` | `scene_indirect_ps.dxil` | opaque |
|---|---|---|
| A call of the filters for each map, as before the rings (no rings) | 276.8 KB | 0.397, 0.408 |
| One body for rings and no rings, the rings in a loop over `shadowLayers[k]` | 291.8 KB | 0.538 |
| The same with the rings written out and literal indices for the soft filter | 303.1 KB | 0.534 |
| The lookups as before the rings, then one loop over the rings | 288.3 KB | 0.533 |
| One loop over all five maps, its counter starting past the view's maps for far pixels | 269.4 KB | 0.426 |
| One loop, the counter the same for every pixel, `shadowLayers[k-2]` | 268.6 KB | 0.412 |
| One loop over the three maps of before the rings (no rings) | 266.0 KB | 0.406 |

In world at `mindful-cove-stress`, everything else off (ambient occlusion, clouds, contact shadows, hair, physical sky, skin, both screen-space passes, sun shadows, fog, water reflections), world frozen, the window in the foreground, `gpu_opaque_ms` and `gpu_transparent_ms`:

| `sun_cascades` | opaque | transparent |
|---|---|---|
| This afternoon's build | 3.20 | 3.88 |
| A call of the filters for each map (with the rings' constants, no rings) | 3.28 | 3.88 |
| The first versions with rings | 4.40 | 4.20 |
| One loop, `shadowLayers[k-2]` | 3.13 | 4.20 |
| The same, and hair's third map a literal 1 where it reads `shadowLayers.x` | 4.15 | 4.19 |
| The same loop keeping only `depth`, `hidden` and `left` across the filters | 3.12 | 4.20 |
| One loop over the three maps of before the rings (no rings) | 3.13 | 3.79 |
| One loop, the layer picked by a chain of `?:` (as built) | 3.14 | 3.81 |

What that shows:

- The opaque shader has a slow step a third above the fast one, and the transparent shader (the same code and the list writes) one a tenth above. One line can move a shader across: the literal 1 in `hair_sun_through` did it to the opaque shader.
- It is not the compiled size alone: every opaque shader of 288 KB or more was slow and every one of 277 KB or less fast but for that one line, yet the transparent shader was fast at 290.7 KB (a call for each map) and slow at 282.5 KB (the loop with `shadowLayers[k-2]`).
- One loop is faster than a call for each map in both passes (3.13 and 3.79 against 3.28 and 3.88), and it is what leaves room for the rings.
- A loop counter that differs between pixels costs 5% of the opaque pass: each map's constants become a per-pixel read.
- A vector indexed by a variable (`shadowLayers[k-2]`) put the transparent shader on its slow step and left the opaque one alone. Holding less across the filters changed nothing.

So `sun_cascades` is one loop with a counter that is the same for every pixel and no vector indexed by a variable, and any change to it, or a sizeable one to the lit shader, wants both passes measured again with everything else off. The opaque pass can be measured in the offline replay in under a minute a version (a running replay viewer rebuilds and swaps saved shaders; keep its window in the foreground, or it is held to 15 frames a second). The replay has no blended faces, so the transparent pass needs the viewer in world, started again for each version with `--no-shader-reload`: swapping shaders in a viewer in world stalls it for about 50 s and the session times out. Not followed up: whether the lit shader has a faster step still below this one (one call of the sun's lookup for all four callers would shrink it most), and a replay scene with blended faces, which would let the transparent pass be tried in seconds.

## A moving sun (2026-12-13)

A region's day cycle moves the sun on every frame, about 0.025° a second in a four-hour day (the old viewer's does the same). Shadow edges crawled under it, and far faster than the sun's own movement accounts for. A map's texels are a grid in the light's plane, and `shadows::fit` snapped a map's centre a whole number of texels from the world's origin in that plane. The plane turns with the sun about that origin, so a point's place in the grid moved by the turn times the point's depth along the light from the origin: 200 m from it, 9 cm a second, which is four of cascade 0's texels and twenty or more of the detail map's. The steps along every edge were drawn afresh several times a second.

**The grid holds** (`shadows::Grid`: one for each of the view's maps in `Renderer::ShadowState::grids`, one for each ring). When the light's view changes, a map's grid is carried over about a point by its receivers, the middle of its slice of the view or a ring's eye: that point keeps its place among the texels, and `Grid::snap` gives the centre nearest the fit on that grid. The sun still moves on every frame and the shadows with it. What is left is the turn times a point's depth from the anchor, a few metres where it was hundreds, which is the order of a shadow's own movement. The camera's movement changes nothing in a grid, as before. The sums are in doubles: a frame's turn moves the anchor a fraction of a millimetre in the plane, less than a float holds of a coordinate that far from the origin. `debug.shadow_grid_hold` false is the old snap.

Checked in the test scene ([test scenes](test-scenes.md), `shadows`, from the station at 150, 20 toward chart 5 through a 20° lens, which puts the chart under the detail map 150 m from the origin): the sun's elevation moved by a setting, 300 frames waited, a picture, and the share of the pixels of the chart's fin shadows that differ from the picture before by more than 8 in 255. With contact shadows off, which have a shimmer of their own (below):

| Sun moved | Old snap | Grid held |
|---|---:|---:|
| not at all | 0.46% | 0.46% |
| 0.004° (a sixth of a second of a four-hour day) | 5.80% | 0.54% |
| 0.02° | | 2.08% |
| 0.1° (four seconds) | | 6.94% |

So the steps there change about as much in four seconds as they did in a fifth of one. With contact shadows on the still pair is 2.13%, the old snap 5.43 and 5.72% for 0.004°, and the held grid 1.88 to 2.05%. The shadow pass costs what it did (`gpu_shadow_depth_ms` 0.116 ms, the same casters and triangles in every map). Not checked: any of it in world under a day cycle, which is where it shows; how it looks in motion; the rings, whose grids are held the same way but which are drawn again only every quarter of a degree.

**Sun step** (Settings > Shadows > Sun step, `graphics.shadows.sun_step`, degrees, 0.25 at most, off by default; `sun_step_degrees` in a capture's manifest). The maps and all else that is fitted to the sun (the rings, the probe's map, the hair maps, the shadow constants) keep the sun they have until the sun is that far from it; faces are lit from where the sun is. Between steps nothing in a map moves. At a step every shadow moves at once, by about its caster's height times the step over the square of the sine of the sun's elevation: for 0.02°, 8 mm from a 10 m wall under a sun at 40° and 5 cm under one at 15°, every 0.8 s of a four-hour day. It is off by default for that: with the grid held there is little crawl left for it to stop, and what it puts in its place is every long shadow moving in steps. In the test above at 0.01°, two pictures 0.004° apart within a step differed by 1.38 and 1.66% (the still pair's 2.13% is the same noise) and the one across a step by 2.23%.

## Contact shadows

Shadows too fine for the maps are found in the depth buffer (`shaders/contact_shadows.hlsl`, `Renderer::make_contact_shadows`; **Settings > Shadows > Contact shadows**, with its length, thickness and steps). Once the opaque pass has drawn, a compute pass marches from each pixel the sun reaches a Contact length toward it; a sample that lies behind what the camera sees there, by no more than the thickness, puts the pixel in shadow. The opaque faces read the result in the next frame, at the place the surface had (`contact_visibility` in `scene.hlsl`), where the soft path runs. The same pass marches toward each shadowed projector ([projector shadows](projector-shadows.md), "Contact shadows"). Limits: only what is on screen casts, what is thinner than a pixel or deeper than the thickness is missed, and blended faces get none.

**Reworked 2026-12-13**, after the test scene ([test scenes](test-scenes.md), `shadows`: the charts through 20° and 8° lenses, `bench`, `hills-grazing`) showed shadows that were not there.

- **Thickness is what the setting says.** What is seen is taken to be Contact thickness deep, plus two pixels. It had been the setting plus 2 cm for every metre from the eye (12 cm at 5 m and 46 cm at 22 m with the setting at its least, 0.02), so past a few metres the setting did nothing, and whatever stood that near in front of a wall or a slope cast a band on it. On the bench, three fins 3 cm apart cast one shadow from 1 m, and now cast three. At 5 m through a 20° lens the lit gap between two fin shadows was as dark as the shadows either side of it (46% under the open wall), and is now 6% under. A ball 33 cm off a wall had a ring about it from 22 m through an 8° lens, and posts on a hillside had bands on the slope behind them; both are gone. A thickness saved against the old rule is thinner now than it was: 0.02 was about 8 cm at 3 m. At the default, 0.1, the fins' shadows merge again, as that thickness says they should.
- **The depth between pixels.** A sample read the depth of the nearest pixel. Along a surface seen at a slant that is off by up to half a pixel of its slope, so the march carried a bias of a pixel times one plus that slope (up to 11 pixels), and nothing thinner than the bias cast onto such a surface: on ground seen from eye height that is most of what stands on it. A sample now takes the depth at its own place from the four pixels about it, which over a flat face is that face's depth however it slants (device depth runs straight across the screen), and the bias is gone. Where the four are further apart than the thickness (an outline, or a face seen nearly edge on) it is the nearest pixel's depth carried at that pixel's own slope, across and down alike: the lesser of the slope from the pixel beyond it and the slope to the next of the four, and none where the two disagree in sign. That is two more reads, at such places only. Both simpler rules were tried and showed: depths taken between the two sides of an outline made a surface there, a faint streak beside whatever stood off a wall, and the nearest pixel's depth as it stands left stripes in the shadow under a face seen edge on.
- **Samples.** One for each pixel the march crosses, or as many as step through depth by two thirds of the thickness where that is more, and no more than Contact steps, which had been the count for every march. Far from the eye a march is a few pixels long. One and a half a pixel drew the same picture.

Cost, `gpu_contact_shadows_ms`: test scene `shadows` from above the lab benches, RTX 5090, 2560 by 1440 window, VSync off, length 0.45, thickness 0.02, steps 48, the old shader and the new swapped by hot reload in one viewer, about 835 frames each, medians. 0.037 to 0.023 ms at scale 0.5, and 0.128 to 0.105 ms at full size. `gpu_opaque_ms` was the same either way (0.211 and 0.210; 0.595 and 0.594): no lit shader changed. Not controlled: the old shader once at each size, the final one once at 0.5 and twice at full size (0.105 both; earlier versions of it repeated within 0.002 ms), the window not in the foreground, and a scene of flat ground and boxes. Not measured or looked at: in world, avatars (the test scenes have none), a moving camera, the projectors' contact shadows (the same march), and the validation build.

**Shimmer left in the reworked pass (found 2026-12-13, lessened 2026-12-21, see below).** With nothing moving, two pictures of chart 5 through a 20° lens differ in 2.13% of the fin shadows' pixels by more than 8 in 255; with the old shader 0.50%, with contact shadows off 0.46%. The old shader filled those gaps with solid false shadow, which has no edge to shimmer. The new one draws each thin shadow, and a march that steps eight pixels at a time (48 samples over 375 pixels) finds a fin 2 cm deep on some frames' noise and not on others; DLSS averages most of it and leaves faint streaks along the march. On the ground in the same pictures the three are the same (0.24, 0.21 and 0.17%).

**A sample alone does not count where the march skips pixels (2026-12-21).** Close to the eye (the bench, 0.8 m, 640 by 360 rendered) 48 samples cross 200 pixels, and one of them landing behind the corner of a slat's taken thickness drew a comb of false shadow beside the true one. Where samples are further than a pixel apart, one counts in full only if the sample before was behind something too, and alone in full only up to half the thickness behind it, less from there on (`skips`, `before`, `lone`). Asking for both outright cleared the comb but broke up the shadows of the 3 and 5 mm slats, which one sample meets as well; a lone sample for half at most still left them in grain. As it stands they are whole, and a trace of the comb is left beside the thickest posts. The rule goes by the step at each sample, so what stands close on a surface keeps its shadow. The shimmer's share was not measured again.

## Performance targets and measurement

Use an RTX 4070-class desktop GPU at 2560 by 1440 as a provisional reference point within the requested hardware range. Also check a 4060-class configuration when available, plus the existing 5090/ultrawide setup. GPU generation alone does not specify throughput, VRAM, laptop power limits, CPU submission capacity or target resolution.

Proposed initial budgets at 1440p, subject to the first measurements:

| Measurement | Initial target |
| --- | --- |
| Whole-frame baseline | 60 FPS / 16.67 ms as a planning target; examine 120 FPS / 8.33 ms separately |
| Added CPU time before Present | At most 1 ms median, including caster preparation, uploads and submission |
| Added GPU renderer time | At most 2 ms median for depth rendering plus receiver filtering |
| Tail behavior | Report p95/p99 and camera/streaming spikes; median budgets alone do not pass acceptance |
| Depth storage | 32 MiB logical for the proposed preset; count arguments/tables and actual allocations too |

These are goals, not predictions or automatic runtime time limits. CPU and GPU costs overlap, so do not add their timings to claim a resulting FPS. Existing RTX 5090 captures do not validate a 4070 budget.

Add `shadow_prepare_ms`, a shadow-depth GPU/CPU pass, and per-cascade caster instances, submitted ranges, triangles, masked ranges, skinned ranges, direct fallbacks and indirect batch counts. Also record maps rendered, missing mask textures, capacity failures, allocated bytes and shadow settings. Keep `main_direct_draws` and current main-view HUD semantics intact; shadow work needs separate accounting. Update capture manifests with new shader hashes and settings, and maintain the used/valid timer masks and capture schema tests.

Compare identical-camera, settled-resource captures in both direct and indirect modes:

1. Shadows off.
2. Depth maps rendered but visibility forced to 1, to isolate map generation.
3. Full PCF receiving, to expose additional receiver/overdraw cost.

Use repeated full-length captures with diagnostics configured identically, Release without graphics validation, and uncapped presentation for cost measurement. Repeat with normal VSync for the user experience. Record resolution, CPU/GPU, camera, geometry, triangles, transparency, avatars, resource readiness and active probe work. Off/on captures need the same scene quality. GPU full-renderer delta remains the useful total; receiver cost appears in the existing opaque/transparent passes, not just the new depth timer.

Exercise the actual 5,000–9,000-main-draw workload, a wall/interior view, moving camera, grazing sun, foliage/masked overdraw, a moving avatar with attachments, and object/texture arrivals/removals. A synthetic many-draw scene helps isolate submission cost but cannot replace SL content. Measure static and moving scenes separately. First-pass targets are: correct coverage, stable moving shadows, and an explained cost within the chosen preset's budget.

If cost is too high, respond to the measured bottleneck:

- **CPU submission:** improve opaque range merging and page/pipeline grouping, reuse preparation, and inspect direct fallback rates. Resolution changes will not fix this.
- **Vertex/deformation:** inspect cascade overlap and caster triangles; then consider shorter distance or an explicit shadow LOD policy. Keep the current pose shared; compute deformation caching is a later measured option.
- **Raster/masked overdraw:** reduce map resolution, verify opaque versus mask classification, and inspect foliage coverage.
- **Receiver filtering:** reduce sample count/coverage or leave PCSS near-only later. Account for transparent layers and ultrawide resolution.

Cache reuse is a later optimization, not the budget assumption. A dynamic SL world still contains unchanged buildings, so caching may help. A valid cache key would need the snapped projection, sun, caster membership, transforms, skin/morph changes, geometry/LOD, hidden/material/UV/alpha changes, texture readiness and region epoch. The current static probe revision excludes pose-only changes and is not a complete shadow invalidation signal. Partial static/dynamic caching needs its own measured case; periodically freezing the far cascade alone would introduce shadow lag.

## Implementation sequence and acceptance

| Step | Files and work | Completion condition |
| --- | --- | --- |
| 1. Math and direct depth | New `src/shadows.h/.cpp`; `renderer.h/.cpp`; depth shader and shared helpers; shader build entries in `CMakeLists.txt` | One lit fixture with opaque, masked and skinned casters; correct off-camera coverage; raw depth debug inspection; then both stable cascades |
| 2. Receiving and content | `shaders/scene.hlsl`, `terrain_pbr.hlsli`, shared shadow sampling; renderer bindings and probe disable state | All lit material branches receive; fullbright/emission and ambient remain correct; cascade transition and fade work |
| 3. Dense-scene submission | Existing indirect record builder and shared ABI only as needed; shadow argument streams, range merging, frame resource retention | Direct/indirect image agreement and dense-scene CPU/GPU measurements; shadow-only resources survive through completion |
| 4. Diagnostics and controls | `frame_metrics.h`, `performance_capture.cpp`, renderer diagnostics, `main.cpp`, capture tests/docs; existing preferences/UI if exposed | Reproducible off/on and depth-only runs; accurate settings/hashes/counters; one simple Shadows control if a UI control ships |
| 5. Acceptance | Focused math tests and `tests/renderer_shadow_smoke.cpp`; register direct/indirect smoke variants in CMake | Release and validation checks pass; target-hardware cost and moving visual acceptance recorded |

Steps 1–4 are implemented. Automated coverage and local measurements for step 5 are recorded with the results; crowded live content, visible-window motion and RTX 4070-class hardware remain acceptance work. If a UI toggle is added, follow the existing compact Settings layout with a direct label and no explanatory tagline.

Focused correctness checks:

- Cascade slice enclosure, overlap, texel snapping, vertical/grazing light direction, finite matrices and correct depth/UV orientation.
- Caster behind the camera, outside its frustum, and hidden by camera occlusion still shadows a visible receiver. Toggling camera occlusion must not alter that shadow.
- Moving caster, moving camera and changing sun update on the next rendered frame; removal, teleport and disable leave no stale shadow.
- Opaque, masked, planar UV, legacy/PBR alpha rules, double-sided/mirrored geometry, classic/PBR terrain, fullbright caster, blended receiver and missing mask texture.
- A blended caster casts nothing unless it belongs to an avatar. On an avatar it casts where at least half opaque, legacy and PBR, and nothing with the setting off, including on retained objects whose content has not changed.
- Animated body and rigid/rigged attachments use matching poses in depth and color passes, including shadow-only instances.
- Transition/fade, thin-surface contact, slopes, ultrawide aspect and map boundaries remain stable during motion. Screenshots alone cannot validate shimmer.
- Direct/indirect parity, index-page-not-ready fallback, capacity exhaustion, resource retirement and D3D12/NVRHI validation with no depth/SRV hazards.

Run the existing relevant renderer, avatar, terrain, probe, occlusion, indirect-image and diagnostics checks alongside these additions. Use the repository's Release/validation presets and hidden smoke-test convention. Add tests for the visibility and lifetime failure modes, not a broad new shadow test framework.

Local-light shadows, PCSS, temporal filtering, static/dynamic caching, virtual shadow maps, ray-traced shadows, screen-space contact shadows, shadow-specific streaming/LOD, and shadowed probe capture remain follow-ups. Each has a concrete trigger: visible quality failures or a measured cost that the initial cascaded path cannot address.
