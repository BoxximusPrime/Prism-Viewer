# Local viewer MCP and rendering captures

This developer integration connects Codex to the **Release** viewer in this
checkout. It is opt-in and off by default. **Develop > Enable Local MCP**, at
the bottom of the developer menu, starts the bridge in an already running viewer.
At login it is at the bottom of the hidden **Debug** menu (Ctrl+Alt+D).
The checkbox remembers your choice, so later ordinary `secondlife-bin.exe`
launches start it automatically. Uncheck it to stop the bridge, cancel an active
capture, restore automation settings, and release any automation camera lock.
The viewer launches `scripts/viewer_mcp/leap_bridge.py` through existing LEAP
pipes. The helper accepts authenticated
requests on a random loopback port and forwards a fixed set of operations to
`PrismAutomation` on the viewer main thread. The MCP server uses the official
[Python MCP SDK](https://github.com/modelcontextprotocol/python-sdk).

## Setup

From the repository root, run:

```powershell
./scripts/viewer_mcp/setup.ps1
cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2
```

Setup creates a private Python 3.12 virtual environment and a project-scoped
`.codex/config.toml` entry named `prism-viewer`. The entry has a 180-second tool
timeout to accommodate login and shader compilation. Reconnect MCP servers or start a new Codex session
after setup. No OpenAI API key is needed. The viewer is always launched from
`build-vc170-64/newview/Release/secondlife-bin.exe`.

For a viewer that is already running, choose **Develop > Enable Local MCP** (or **Debug** at login);
no restart or special shortcut is needed. `viewer_launch` starts the Release
viewer with a temporary MCP-enabled override when the viewer is closed.
A connected instance is reused. Reconnects attach to its existing bridge while the viewer remains
running. Some Windows MCP hosts terminate child applications when the MCP server
stops; use `viewer_launch` and `viewer_login` again in that case. The bridge exits
with the viewer.
The session token lives in ignored `.logs/viewer-mcp/connection.json`; do not
publish that file. Requests from browser origins are rejected. The helper does
not expose arbitrary LEAP dispatch, shell commands, or login secrets.

## Local environment controls

`environment_get` returns effective sky/water settings, selected environment enum, local-override presence, pending asset status/error, and whether an original environment is saved. It is read-only and available during captures after login.

`environment_set(preset)` accepts `midday`, `sunrise`, `sunset`, `midnight`, `shared`, or `restore`. Fixed skies use the same asset IDs as the World menu. Changes are local to this viewer; no parcel, region or inventory edits occur. The first change retains the original local environment instance (including day cycle, water, overrides and animation state) and selected environment. New presets detach it before applying. `restore` restores that original instance/selection; `shared` instead selects current shared conditions, matching the menu's semantics. These are different when the user started with a custom local environment.

Preset asset loads are asynchronous in the viewer. The MCP tool waits up to 30 seconds; timeout restores the original environment and raises an error. Viewer-side request generations discard late/superseded callbacks. Asset/type failures report an error without applying the failed preset. Direct bridge clients must wait for `environment_get.pending == false` and an empty `error` before capture; capture/snapshot starts are refused while a load is pending. Environment mutation is refused during captures and MCP benchmark runs, and active environment editor previews must be closed first.

For lighting validation, call `environment_set("midday")` and verify `sky.name == "Deterministic Midday 2"` before capturing; verify capture start/end sky metadata too. Reapply after viewer restart. `environment_set("restore")` restores just the environment. `viewer_restore`, bridge disable/loss and normal viewer cleanup also restore the saved environment. The snapshot lives in the viewer, so reconnecting the MCP server does not erase it. Crash recovery cannot preserve this in-memory snapshot. No desktop keyboard/mouse automation is needed.

After adding these tools, restart/reconnect Codex using the lighting worktree's `.codex/config.toml` (its `prism-viewer` command points into `E:/BoxxyViewer-Lighting`). A normal-checkout server does not acquire worktree-only tools merely by restarting.

## Normal workflow

1. `viewer_launch`, then poll `viewer_status` until `STATE_LOGIN_WAIT`.
2. `viewer_login` uses the selected remembered account. Missing credentials,
   MFA, terms, or login errors require interaction in the viewer; the bridge
   never reads or stores the password.
3. For a direct capture, go straight to `profile_start`, then poll
   `profile_result`. Neither call changes the camera, graphics settings, VSync,
   or background throttling. A camera lock is optional; start/end camera and
   graphics metadata record the captured setup. Moving the camera can change
   the measured workload, so use a fixed pose for controlled comparisons.
4. For repeatable camera comparisons, `camera_get` records global XYZ position, forward and up vectors,
   vertical field of view, region, and viewport dimensions. `camera_save` saves
   this as JSON. `camera_set` locks a pose every frame after camera smoothing.
   `camera_restore` verifies the region and viewport dimensions before locking
   the saved pose. Match the saved viewport size in the viewer before replay;
   runtime native resizing is intentionally not exposed by this bridge.
5. Use `graphics_settings` to inspect available settings and write ranges;
   `graphics_set` changes only allowlisted numeric/boolean rendering controls.
6. `profile_start` starts a bounded asynchronous capture; `profile_result`
   reports progress and saves raw samples plus metadata on completion.
7. `benchmark_start` locks the current pose and runs the feature suite in a background worker. Poll
   `benchmark_status` for progress. `benchmark_cancel` cancels and restores the
   suite's initial settings. A graceful MCP shutdown also cancels the suite.
8. `viewer_screenshot` returns an image and saves a matching metadata file.
   `viewer_restore` restores graphics settings and the saved original environment, and releases the camera.
   `viewer_quit` restores and requests a normal viewer shutdown.

Camera orientation uses normalized forward/up vectors, allowing roll without
Euler-angle conventions. Global coordinates are in metres. The camera must be
within 4096 metres of the agent and in loaded scenery. Camera control does not
teleport the avatar. Leaving the region releases the lock and fails an active
capture. Unlock with `camera_release` for ordinary camera interaction.

Graphics overrides use unsaved control values, so a crash or forced process
exit does not persist experimental settings. A suite restores its initial
values after success, cancellation, or failure while the bridge remains
reachable. Abruptly killing only the MCP process can leave temporary overrides
and the camera lock active until `viewer_restore` or viewer exit.

## Shader editing without restarting

`viewer_status` reports the actual `shader_directory` used by the running viewer.
Edit the GLSL in `indra/newview/app_settings/shaders`; if the reported directory
differs, copy the changed files into the same relative paths there (and remove
runtime copies of any deleted shader files). Release builds normally use a copy
under `build-vc170-64/newview/Release/app_settings/shaders`. No C++ rebuild is
needed for shader-only edits.

Call `shaders_reload` after saving/copying. It uses the viewer's existing full
reload path, clears its binary shader cache, rereads the GLSL, and recreates
render buffers. The reply reports `reloaded`, `elapsed_seconds`, `shader_directory`
and `source_version` (the shader cache hash). It preserves the camera and graphics
options. Rendering pauses during compilation. Warm up again before capturing and
check a screenshot before comparing performance.

Reload requires a connected, logged-in viewer and is rejected during a capture
or benchmark. It allows 150 seconds for compilation; a timeout does not cancel
compilation, so check status/logs before retrying. Compiler errors use the existing
viewer log and failure behavior; this command does not provide rollback to the
previous shaders, and failures in required shaders can terminate the viewer.
Reconnect the MCP server after updating the Python tools to discover the command.

## Capture semantics

Captures warm up for a configurable number of rendered frames, then record
10–2000 frames. Results contain raw per-frame samples, mean, median, p95, p99,
minimum, maximum, stage coverage, viewport/render resolution, camera, graphics
settings, GPU/driver identity, viewer version, executable SHA-256, and environment sky/water data.
The default warmup is 120 frames and capture is 180 frames.

GPU timestamp pairs are allocated before warmup, read only when available, and
bounded to 4096 query objects. They use `GL_TIMESTAMP`, so nested scopes do not
collide with the viewer's existing `GL_TIME_ELAPSED` profiler. Disabled capture
scopes issue no GL commands. Overflow, timeout, changed settings, window resize,
disconnect, or minimization fails the capture rather than returning a partial
success. Captures accept either a free camera or an explicitly locked pose.

`gpu_ms.frame` ends **before buffer presentation** and excludes VSync wait and
post-present reflection maintenance. GPU intervals are elapsed execution
intervals, not hardware utilization counters. `render_submit_ms` measures CPU
wall time submitting the main view. `frame_interval_ms` measures time between
frame starts (the interval ending at each sample's start), including idle,
presentation, and other viewer work. These are
different measurements and must not be substituted for each other.

Scopes are **inclusive**. Do not sum a feature total and its child stages, or
add all feature costs together. A stage absent from every frame is omitted;
`active_frames` reports coverage and absent frames contribute zero to a stage's
aggregate. No coverage means no samples of that path were recorded within that
scope's capture window; it does not establish absence of work outside the window.

Schema version 2 also includes `cpu_ms` in every raw sample and in the summary,
with the same statistics and `active_frames` coverage as `gpu_ms`. CPU scopes
measure **inclusive main-thread wall time**, including waits, not CPU utilization.
Repeated calls (for example, multiple avatars or rendering passes) accumulate
within each frame. Worker-thread execution is excluded. Inactive captures do not
read CPU timers or accumulate samples.

CPU measurement begins after MCP request processing and ends after the main
loop's background work. It is attached to that same frame's GPU sample, including
animation before rendering and presentation/reflection work after GPU timestamps
end. `cpu_ms.frame` measures this interval; `frame_interval_ms` retains its existing
render-start-to-render-start meaning. Do not subtract the CPU and GPU timers to
infer utilization or add a parent scope to its children.

| CPU scope | Work measured |
| --- | --- |
| `scene.idle` | Main idle/update phase, including network, objects, avatars and UI. |
| `media.texture_upload` | Main-thread media texture uploads. `active_frames` counts viewer frames with at least one upload, not Chromium animation callbacks or per-browser presented frames. Worker uploads are excluded when `RenderGLMultiThreadedMedia` is enabled. |
| `media.texture_submit`, `media.texture_present` | Frames submitting a media update and completing a worker update, respectively. The completion callback follows the texture swap; the scopes do not measure worker duration. Coverage is aggregated across media instances. |
| `scene.network`, `scene.object_update` | Network processing and object/GLTF updates; object updates include avatar updates. |
| `avatar.idle`, `avatar.character`, `avatar.animation` | Avatar update, character update, and normal/forced/hidden motion-update branches, nested in that order. |
| `avatar.rigging_info` | Attachment rigging information updates. |
| `skinning.palette_cache`, `skinning.palette_build` | Cache-miss matrix preparation and joint palette construction; construction is nested inside cache preparation when called there. |
| `skinning.rigged_volume` | CPU rigged-volume deformation, bounds and optional octree rebuilds, including palette construction. This is not GPU vertex skinning time. |
| `render.display` | Display submission, presentation and post-present maintenance. |
| `render.geometry_update`, `render.gl_update`, `render.cull`, `render.state_sort`, `render.texture_update` | Geometry/GL updates, culling, draw sorting and texture updates across invoked views. |
| `render.present`, `render.post_present` | Buffer swap (including VSync waits) and subsequent reflection/snapshot maintenance. |
| `background.total`, `background.yield`, `background.texture_dispatch`, `background.mesh` | Main-thread background phase, its explicit foreground/background sleeps, texture worker dispatch and mesh repository update; dispatch timings do not measure worker execution. |
| `sort.view.world`, `sort.view.shadow`, `sort.view.sss`, `sort.view.hair`, `sort.view.impostor`, `sort.view.reflection`, `sort.view.hud` | Split `render.state_sort` by the active rendering pass; shadow scopes can also belong to reflection views. |
| `sort.post`, `sort.geometry_rebuild`, `sort.priority_rebuild`, `sort.mesh_notifications` | Post-sort preparation, drawable/priority geometry rebuilds and mesh completion processing; these scopes are nested. |
| `sort.render_map`, `sort.mesh_pack`, `sort.alpha_order`, `sort.buffer_upload` | Render-list assembly, deferred mesh packing, alpha-list sorting and the final buffer flush inside post-sort. |
| `geometry.volume_rebuild`, `geometry.mesh_rebuild`, `geometry.particle_rebuild` | Actual dirty geometry/mesh rebuild bodies across all callers; clean early returns are excluded. |
| `shadow.total`, `shadow.cull`, `shadow.submit` | Entire sun/projector shadow generation, its culling, and submission after state sorting (including driver waits); includes reflection-probe shadow views. `sort.view.shadow` measures preparation between culling and submission. Children are nested in the total. |
| `shadow.submit.opaque.static`, `shadow.submit.opaque.rigged` | Ordinary shadow opaque submission split by static/nonrigged and rigged shader passes; includes corresponding glTF work. Nested inside `shadow.submit.opaque`; excludes focused SSS/hair captures. |
| `shadow.submit.opaque.static.legacy`, `shadow.submit.opaque.static.gltf` | Children of ordinary nonrigged opaque submission: legacy material categories versus PBR and standalone glTF rendering. Neither includes outer shader setup. |
| `sss.cull`, `sss.submit`, `hair.cull`, `hair.submit` | Culling and draw submission for SSS/hair depth views. Reused exit/thickness views submit draws without another cull/sort. |
| `sss.submit.opaque`, `sss.submit.pools`, `sss.submit.mask`, `sss.submit.blend`, `sss.submit.fullbright_mask`, `sss.submit.material_mask`, `sss.submit.gltf_mask` | Children of SSS submission: opaque batches, avatar/terrain/tree pools, legacy alpha masks, alpha blend, fullbright masks, grass/material masks and PBR alpha masks. The corresponding `shadow.submit.*` scopes cover other shadow/depth views. |
| `sss.mask.rigged`, `sss.mask.static`, `sss.material.bind`, `sss.material.grass` | Mask submission split by rigging, plus material shader binding and grass draws. These are nested inside the submission children above. Other depth views use `shadow.mask.batches` and `shadow.material.*`. |

| Feature | GPU scopes / comparison |
| --- | --- |
| SSS | Depth maps, diffusion, overlays; enabled/disabled comparison also captures shared shader work. |
| PCSS | Shared sun/projector lighting and alpha passes. Paired `RenderPCSSEnabled` comparison measures incremental cost; those passes are not PCSS-only timers. |
| GTAO | Total, horizon search, denoise. |
| SSGI | Total, geometry, trace, filter, receiver resolve, temporal denoise, compose. |
| TAA | Motion (shared with SSGI) and resolve. Disabled variant selects no AA (`RenderFSAAType=0`), not FXAA/SMAA. |
| Hair mesh collision | `Hair.mesh_update` includes GPU skinning/refit and the nested `Hair.contact_coupling` scope, which builds the nearby body/hand triangle cache and solves shared pull/collision fields. Hair draw passes interpolate those fields. Compare the whole frame against basic collision. `Hair.mesh_surface` measures the optional preview. `hair_mesh` metadata reports availability, active meshes/triangles/nodes, shared contact points and cumulative topology bakes. |
| Water | Wave-field generation and surface rendering. The comparison disables the listed wave, displacement, local-reflection, submerged-lighting, custom-color and caustic controls; it is not a stock-viewer water comparison. |
| Volumetric fog | Main fog pass. The disabled variant turns off both tagged-volume fog and Ground Fog. Alpha-integrated fog also affects shared alpha passes; use the on/off comparison for total incremental cost. |

The suite captures a baseline and a disabled variant for each selected feature,
alternating order on successive repeats. It records the exact changed controls,
screenshots, capture paths, and paired GPU-frame median differences. An already
disabled feature is skipped; TAA is skipped when another AA mode is selected.
Suites temporarily disable VSync, the viewer's MaxFPS limit, and foreground/background yielding by default
(`uncapped=false` preserves pacing), then restore those settings too.
A negative difference is preserved as measured,
not presented as a guaranteed improvement.

For useful optimization comparisons, choose representative scenes: skin closeups
for SSS, varied lights and casters for PCSS, geometry and bounce lighting for AO/GI,
water in view for water tests, and fog volumes for fog tests. Keep resolution,
lighting, camera, and unrelated graphics settings fixed; allow streaming to settle.
Live avatars, day cycles, particles, animated water, texture loading, and network
events are not frozen by this bridge. Inspect the saved images/environment and
repeat captures before attributing a small difference to code. Instrumentation
itself has overhead; compare runs using the same instrumentation.

Keep a dated Markdown measurement report in `doc/performance/` for each
investigation. Record the executable identity, scene/camera and viewport,
settings changes, warmup/sample counts, timing summaries, validation and
comparison limitations. Link the raw captures, saved cameras and screenshots so
later sessions can revisit the evidence. Update the report after rebuilds and
follow-up captures; distinguish observations from demonstrated improvements.

## Verification

```powershell
./scripts/viewer_mcp/.venv/Scripts/python.exe scripts/tests/test_viewer_mcp.py -v
./scripts/viewer_mcp/.venv/Scripts/python.exe scripts/tests/test_viewer_mcp_cpu.py
```

Tests exercise binary LEAP framing, real pipe/HTTP transport and authentication,
MCP initialization/tool schemas, alternating benchmark order, and restoration
after a simulated failure. The CPU regression requires `g++` on PATH and runs
production capture methods with a deterministic clock and fake GPU, checking
scope accumulation, frame pairing, worker exclusion, cancellation and summaries.
The opt-in live check launches and logs in with the
remembered account, verifies a direct unlocked capture without settings writes,
camera replay and GPU capture, temporarily enables
all seven features for a 14-run smoke suite, and tests cancellation/restoration:

```powershell
./scripts/viewer_mcp/.venv/Scripts/python.exe scripts/tests/viewer_mcp_live.py
```

These short captures verify the workflow; they do not establish optimization
results or guarantee every pass is visible in the current scene. This integration is a development
tool in the checkout; Python dependencies are not bundled into the installer.

### Hair rope simulation

`BoxxyHairPhysicsEnabled` enables local-avatar radial ropes with animated mesh collision. It is independent of `BoxxyHairEnabled` (enhanced shading). Hair attachment name matching is shared; lighting's self-only and camera-distance settings do not disable local physics. The old regional, ellipsoid and hair-card modes and their settings have been removed.

`BoxxyHairPhysicsRopeDensity` selects 4–64 ropes (default 16). Diagnostics report the active `guide_chains` and `guide_points`. Fitting uses a private shaped T-pose, frozen hair skinning bindings and bounded outer-head clearance. Density, attachment topology, hair/clothing face visibility and skeleton changes refit the ropes; body alpha cuts do not. Camera distance no longer changes local-avatar geometry LOD. Shading keeps authored normals and tangents while colour, depth, shadow and TAA passes share rope displacement.

`BoxxyHairPhysicsRopeVertices` selects 9–32 vertices along each rope (default 9), independently of density. Changing it refits and resets the ropes. Rendering reads topology from each current/previous buffer; captures retain the sampled topology in `vertices_per_rope` and report `guide_vertices_per_rope`. Higher counts increase collision and constraint work. Point/midpoint queries refresh at most twice per frame, each within 64 node visits / 32 new triangle tests plus up to 16 cache seeds. At 64 ropes and 32 vertices, that is at most 7,936 point/midpoint queries and 3,968 segment rays per frame; fast endpoint sweeps can add up to 1,984 finite-contact queries.

Ropes use stiffness, shape retention, root pinning/gradient, damping, bend resistance/gradient, elasticity and optional world-down gravity. The GPU solver advances with substeps no larger than 1/120 second. Frames over 250 ms, teleports and large turns reset history. Travel limiting is optional (zero disables it); correction velocity is capped at 3 m/s. Polar fitting approximates hanging hair and does not provide hair self-collision.

`BoxxyHairPhysicsColliderNames` selects matching rigged body attachments on the local avatar (default whole words: body, head, hands, feet), retaining hidden body faces for both shell geometry and head fitting. `BoxxyHairPhysicsClothingNames` optionally adds rigged garments by root-name words/phrases, empty by default. Clothing omits faces hidden by legacy opacity or PBR blend/mask factors; body-name matches take precedence. Texture cutouts are not sampled. Clothing compatibility terms can select unwanted surfaces, and overlapping layers/linings are not merged into an outer envelope. Both lists are editable in Hair preferences, participate in Default/Cancel, and appear as `collider_names`/`clothing_names` in capture metadata; they are not scalar MCP overrides. `BoxxyHairPhysicsMeshPadding` expands the skinned shell by 0–0.1 metres, including hands. `BoxxyHairPhysicsShowMesh` previews the actual shell in purple. `BoxxyHairPhysicsShowGuides` shows rest/simulated ropes: grey rest lines, yellow pinned nodes, cyan free nodes and red contacts. Both overlays require physics.

The red/orange contact marker means positional correction accumulated above 0.1 micrometres during the final substep; cyan means it did not. It is not a persistent touching/not-touching test. Flickering alone does not measure the size of any movement; use the capture's displacement and contact probes to distinguish numerical threshold changes from visible jumps.

Animated contact interpolates previous/current surface positions and normals over substeps, accounting for avatar-relative origin shifts. Contact transfers outward surface velocity and friction relative to tangential surface motion. Rebuilds, pose resets and clearance changes invalidate contact history. Point/midpoint planes stay fixed through constraint iterations. Segment rays are limited to two per segment per frame, 64 nodes and 32 triangles each; incomplete queries retain point/midpoint contact.

The head-local cache has 6 cm spacing, 21×21×32 cells, and bounds (-0.60,-0.60,-1.56) to (0.60,0.60,0.30) metres. Each shell buffer stores tree nodes, skinned triangles, one grid header and one candidate pair per cell. There is no regional displacement field or coupling pass. Cache history keeps body/hand triangle identities within 5 mm nearest-surface ties. Each cell checks at most 128 tree nodes / 64 new triangles plus two history seeds; dispatches contain at most 1,024 cells. Guide dispatches contain at most 32 ropes. Capture readbacks are asynchronous and bounded; a busy GPU drops a diagnostic sample instead of waiting on the main thread.

## Lighting diagnostics and capture pagination

`shader_resources` saves real linked-program reflection and an assignment audit to a local JSON artifact. It runs outside captures without reloading shaders or changing settings. Reports include limits, GLSL version, hashes, retained source stages, definitions, cached-binary status, active sampler types/array sizes and actual units. GL 4.3 contexts provide stage references; other contexts leave attribution unknown. Inspect explicit-binding and same-type-alias warnings. This audit does not establish draw-time texture or framebuffer completeness.

Capture schema 4 retains schema 3's `projector_shadows` metadata and `shadows` in raw samples. Allocation, ownership, generation and sampleability are separate. The P1 validity follow-up reports `validity_tracking: current_frame_and_resource_generation`, `sampleable_slots`, per-slot `sampleable`, captured `content_owner`, `rendered_frame` and `rendered_resource_generation`, plus the current `resource_generation`. Earlier captures retain `not_implemented`. `local_light_frame`, `opaque_admission_current` and `opaque_admitted_lights` describe the prepared main opaque list; they do not claim alpha/fog admission or selected shadows. Stale admission IDs are omitted. `opaque_admitted_count` retains the current prepared count; at most 64 IDs are exported per snapshot, with `opaque_admitted_omitted` reporting the remainder (including IDs no longer safe to dereference). Candidate visits now describe unique eligible receiver-union candidates during preparation (`ranked_current_receiver_union`), before generation; `nominated_at_visit` is provisional until all candidates are ranked. Final pending owners are in the slot snapshot. `nomination_phase: receiver_preparation_before_generation` and `receiver_admission_stage: authoritative_receiver_union` distinguish this from historical next-frame binding visits. Loss of current receiver demand records `projector_receiver_released`. Detail caps are 64 events/256 candidates per frame and 4,096 of each per capture; `counts`, `candidate_counts`, `dropped_events` and `dropped_candidates` expose truncation. Depth bytes use a four-byte D24 planning estimate.

Existing aggregate scopes remain. `shadow.projector.*` and `shadow.directional.main.*` / `shadow.directional.auxiliary.*` separate cull, preparation, CPU submission and inclusive GPU raster intervals. Nested scopes must not be added. End-of-render diagnostic snapshots contribute to capture CPU time, including `render_submit`; total capture overhead still needs measurement. The prepared-scene follow-up measures only the incremental bounded shadow-record/snapshot cost.

**Schema 4 observation boundary:** `endMainView` preserves the pre-present `gpu_ms.frame`, `render_submit_ms` and `shadows.end_of_render` metrics. Recording continues through reflection/snapshot work; later GPU scopes use `post_main_view.*`, event/candidate details include `phase`, and `shadows.end_of_views` records the later slot state. A separate final GPU timestamp fences all queries, and samples remain unpublished until their matching CPU payload completes. CPU and main GPU windows still differ; do not add inclusive scopes. Historical schema 3 captures retain their narrower boundary.

Ownership is not sampleable validity. P1 eligibility retirement now clears ordinary owners/pending nominations/fades in the main view when local lighting or projector mode is disabled; `policy_capacity` also becomes zero for `RenderLocalLightCount <= 0`. Allocated maps may remain while policy capacity is zero. Captures can report `projector_ineligible_released` and `projector_local_lighting_disabled`. Inspect allocation, ownership, policy, sampleability and actual generation counts separately. A resident owner after a skipped main generation is not sampleable. Publication follows depth rendering for the current owner/frame/resource generation; this does not prove cross-frame cache validity or account for every late same-frame caster/material mutation. Historical P0 mode-0 captures can still contain retained owner IDs/fades after map release.

The MCP client retrieves raw samples through `profile_samples`, at most 64 frames per page, checking capture identity, offsets and total count. `profile_result` still saves one complete local JSON artifact. Direct bridge clients must use pagination beyond 64 frames; old oversized `profile_status(include_samples=true)` requests receive an explicit error. New clients remain compatible with older viewers. This avoids one detailed 2,000-frame response exceeding the bridge's 16 MiB packet limit. The [2026-10-16 projector baseline](performance/2026-10-16-lighting-projector-baseline.md) retrieved all 2,000 actual samples with 4,000 projector renders; detail caps preserved aggregate counts and exposed drops. That scene test complements the synthetic worst-case payload checks.

For an isolated checkout, run `scripts/viewer_mcp/setup.ps1` there and use that project MCP configuration. Executable, bridge and artifacts resolve from that checkout. Lighting tests use `E:\BoxxyViewer-Lighting\build-vc170-64\newview\Release\secondlife-bin.exe`.

### Bounded camera replay

For transition tests, `profile_start(camera_steps=[...])` accepts 1–64 complete camera poses with strictly increasing integer `frame` indices in `[0, frames)`. An existing camera lock is required. The entire list is checked before capture resources or camera state change, using the same pose validation as `camera_set`. Steps apply before scene updates only on measured frames; warmup and drain do not consume them. Samples include `frame_index`, `capture_elapsed_ms`, effective `camera` and the zero-based `camera_step` (−1 before the first step). The planned poses and restoration outcome are saved in the capture.

Completion, cancellation and failure restore the original locked pose. Region change/disconnect releases the lock instead of applying an old-region pose. End metadata is collected before restoration. This does not authorize external mutations during a capture; the usual mutation guard remains active. Ordinary captures have no replay and do not alter the camera.

`shadow_diagnostics=False` skips per-frame shadow event/candidate records and the two slot snapshots. CPU/GPU timings remain enabled, so paired captures estimate only the incremental shadow-diagnostic cost, not total capture overhead. The setting is explicit in capture metadata.

### Existing GL debug session

`viewer_launch(debug_session=True)` opts a fresh Release process into the viewer's existing `--debugsession` checks. Status and capture metadata report `gl_debug_checks` and `gl_debug_session`. An ordinary connected viewer is rejected for this request; close it first. Use this only for separate functional checks, never timed comparisons. Archive the session's viewer log and `test_failures.log` with the build and exercised configurations. Existing checks cover framebuffer completeness and some tracked texture/GL state, not exhaustive per-draw sampler completeness.

Replay suppresses the agent camera's target animation and one update of position smoothing, and defers measured moves to the ordinary camera update so it records their velocity. Replay rejects pilot/flycam overrides or an inactive camera updater, including changes during capture. `shadows.fade_input` records the actual camera velocity, frame delta and increment used by the current shadow fade. A staircase is deliberate discrete motion; use these inputs before interpreting fade durations. Bridge loss/disable restores a same-region replay pose and then releases its lock, reported as `restored_pose_then_released_after_bridge_loss`.

Capture CPU durations, frame intervals, submission times, timeouts and replay elapsed times use one local monotonic `steady_clock` domain (`capture_clock: steady_clock_local_seconds`). Older artifacts without this marker used epoch/LLUnit arithmetic and can contain negative sub-microsecond CPU scope samples; do not use those for fine-grained CPU overhead conclusions. GPU query durations are a separate clock domain.

Graphics setting changes and `viewer_restore` can also synchronously rebuild shaders. They use the same 150-second bridge allowance as `shaders_reload`, with a longer client timeout. A timeout leaves the operation outcome unknown; inspect status and settings before retrying.

### P1 receiver admission diagnostics

Projector diagnostics also expose `receiver_admission_current`, `receiver_admission_stage`, `receiver_admission_count`, `receiver_admitted_lights` (bounded to 64) and `receiver_admitted_omitted`, `receiver_admission_unknown`, `receiver_admission_misses`, `alpha_receiver_count`, `gltf_receiver_count`, and `fog_admitted_count`. The union is diagnostic and conservative, not authoritative shadow residency. Unknown fallback demand must not be interpreted as no demand. Misses count alpha/fog source bindings absent from preparation (not unique sources or pixel contribution). Auxiliary views do not update the main counters. Shadow nomination remains the preceding frame's opaque nomination until staged admission validation is complete.

`hardware_receiver_count` counts prepared ordinary-alpha/glTF receivers using the shared six-slot hardware fallback (invalid bounds or disabled receiver selection). These sources now enter the union; fallback submission also participates in miss checking. Unknown demand is no longer a substitute for the disabled-selection path. The union remains diagnostic pending broad scene acceptance.

### P1 retention and fade diagnostics

`selection_policy: projected_area_with_resident_retention` preserves the existing pixel-area score but ranks resident owners with a 1.25 multiplier. Scores below one pixel are rejected before retention; ties use persistent UUID. Candidate reason is `ranked_receiver_union_with_retention` and its score is the effective ranking priority (including the resident bonus, bounded to finite float range). `nominated_at_visit` remains provisional until the full union is ranked.

`fade_policy: elapsed_seconds_once_per_main_frame` and `fade_max_step_seconds: 0.1` identify the new transition contract. `fade_input.policy`, `increment` and `frame_seconds` record the bounded elapsed-time step. The old `camera_velocity_metres_per_second` field is absent for this policy; historical captures retain it. Snapshots, probes and repeated generation in the same main frame do not advance fades. Hard exclusion and current receiver-demand loss still retire immediately.

## Receiver-benefit comparison evidence

`RenderProjectorBenefitMode` is a nonpersistent, MCP-writable integer: 0 projected area, 1 receiver benefit with peak linear RGB, 2 receiver benefit with linear luminance. The lighting-worktree default is 1 after the P1 rendered comparison; mode 0 is the diagnostic rollback. Modes 1/2 collect in ordinary rendering even without a profile or shadow diagnostics. Unknown relevant coverage, invalid input, missing producers or exhausted collector limits select projected area for the entire frame. Existing resident retention and fade/validity rules apply to every mode.

Geometry-v4 `benefit_evidence` serializes the renderer-owned collector once per source (`receiver_union`, plus `receiver_union_unknown` if needed). Rows include UUID, validity, fallback, near-plane intersection, coverage, associated attenuation, peak/luminance strengths and pre-transition residency. `collector_complete`, `collector_unknown`, `requested_mode`, `effective_mode`, `collector_pairs`, `collector_duplicates`, `collector_exact_queries`, `collector_upper_queries` and `collector_pruned` expose the policy and bounded work. Exact clipping intersects receiver/radial boxes with projector half spaces and all six view planes. Opaque producers include prepared lit batches/avatar/glTF and submitted terrain/tree bounds; ground fog uses finite height/range support.

Renderer limits are 128 sources, 4096 unique source/receiver pairs and 256 exact queries/main frame. Cheap conservative upper bounds order work and prune contributions that cannot exceed the strongest receiver. Maximum contribution is duplicate-stable but can underestimate disjoint receiver coverage; it is a benefit proxy, not fragment visibility. Diagnostic transport independently limits 128 rows/frame and 4096 rows/capture, with explicit `dropped_benefit_evidence`. `benefit_queries` counts serialization requests in v4, not exact geometry queries; use `collector_exact_queries` for the latter.

`lighting.benefit_evaluate` measures evaluation inside inclusive `lighting.receivers`; collection/traversal occurs in the outer scope. Measure runtime cost with diagnostics disabled, matching camera/settings and warmed repeated captures. GPU scopes are also inclusive.

Run `scripts/metrics/compare_projector_benefit.py <raw-capture.json> ... --output <comparison.json>`. It recognizes all rendered ranking modes, rejects incomplete evidence, reports unknown whole-frame fallback and applies v4's benefit-score floor before retention. Older v3 captures retain their original coverage-floor semantics. The recorded baseline is the actual pending selection in that capture, which can now be a benefit mode. A ranking difference alone is not quality acceptance.

## P2 projector storage comparison (lighting worktree, in progress)

`RenderProjectorShadowArray` is a temporary Boolean graphics control that reloads shaders and switches between two separate depth maps and a two-layer depth array. During validation its default is off. Verify `shader_resources` raw `global_defines.PROJECTOR_SHADOW_ARRAY`, reflected `shadowMap4`/`pcssDepthMap4` sampler types, and capture metadata `projector_shadows.storage` together: an accepted setting alone is not proof that the intended shader backend loaded. Array programs use `sampler2DArrayShadow`/`sampler2DArray` and no active projector map 5. `allocated_maps` counts logical depth layers; `allocated_textures` counts physical textures. `storage_status` explains retained-storage and legacy fallback decisions.

A cold shader compile may outlast MCP launch or request timeouts. Check bounded shader progress logs and reconnect to the existing instance once compilation finishes; do not launch a second viewer to work around a timeout. Keep temporary camera/settings/environment restoration in the capture plan. P2 validation is recorded in `doc/performance/2026-10-17-lighting-p2-storage.md`.

P2 sampler audits also enforce the projector storage contract: array variants must reflect array raw/comparison samplers and no separate second-projector sampler. A valid unit assignment alone does not establish a compatible storage variant.


## P3 development budget

`RenderProjectorShadowCount` is a saved integer preference (MCP overrides remain temporary) (MCP range 0-8, default 2). The array backend now accepts 0-8; the legacy backend clamps to 0-2. Changes request resource resize without shader reload. `projector_shadows.requested_capacity`, `slot_capacity`, `receiver_routing_capacity`, `budget_limit_reason` and `storage_status` distinguish requests, committed slots, receiver ceiling and failed/retained replacements. Use fixed Midday and restore temporary values. The default array backend is enabled following P2 acceptance; the earlier default-off statement is historical.


P3 opaque routing adds `lighting.projector_pair_resolve` for additional packed visibility pairs; it is absent at budgets of two or fewer. `lighting.shadow_filter` includes shared cleanup work and remains an inclusive GPU scope. Higher-pair captures now exercise the integrated receiver/capacity path; synthetic layer-offset coverage alone is not live higher-count acceptance.


`RenderPCSSDebugPair` (0–3, session-only) selects the opaque diagnostic source while `RenderPCSSDebug` is enabled: 0 shows sun/moon plus projectors 1–2; 1, 2, 3 show projectors 3–4, 5–6, 7–8 respectively. Missing/unready pairs and invalid owners are unshadowed; gray is background. This is a slot-pair view, not a combined view of every shadow. Source ownership can change with selection. Capture settings record the selected pair.

## Projector quality and depth budget (lighting worktree)

`graphics_set` accepts `RenderProjectorShadowResolution` (0–8192; default 2048), `RenderProjectorShadowAutoResolution` (Boolean; default true) and `RenderProjectorShadowMemoryMB` (1–1024 MiB; default 64). These are saved viewer preferences; MCP overrides still remain temporary. Positive resolution requests use one equal-resolution bank. Automatic mode scales by the device-clamped configured count, retaining approximately two ceiling-sized maps worth of texels, rounded down in 64-pixel steps. Scene occupancy does not resize storage. Memory safety applies even with automatic mode off, reducing resolution before count with a 256-pixel floor. Resolution 0 explicitly restores window/sun-scale behavior and bypasses the independent allowance. No per-object/server edits are involved. Save original values and restore after comparisons.

Projector diagnostics include `independent_resolution` (requested ceiling), `auto_resolution`, `resolution_policy` (`count_scaled`, `fixed`, `window_relative`), `effective_resolution` (actual allocation, zero when absent), `projector_memory_budget_bytes`, `projector_depth_allocated_bytes` and `projector_depth_last_transition_peak_bytes`. The last two are conservative D24 planning/accounting bytes at four bytes per texel, including neutral fallback storage; they are not a driver physical-VRAM measurement. The allowance applies only when independent resolution is positive. Sun/focused depth and screen-space visibility targets are separate costs. The peak is the most recent allocation request's old-plus-candidate estimate; matching storage is reused without replacement overhead. A tight allowance may require releasing old storage before replacement; allocation failure then disables those shadows safely. Compare captures at the same scene, viewport and environment, and label lower resolution as a quality tradeoff.

### P4b projector observations (experimental)

`RenderProjectorCacheDiagnostics` is session-only, false by default and writable through `graphics_set`. Detailed shadow samples include per-slot `cache_diagnostics`: captured frame/serial, current status, change reasons and cumulative counts, prepared batch counts, overflow status and untracked dependencies. `observed_inputs_unchanged` compares only recorded metadata. It is **not a cache hit or reusable-depth estimate**; `cache_reusable` remains false for this diagnostic manifest. The separate opt-in exact key below controls `cache_reuse_enabled`; with its default mode 0, all occupied maps continue fresh rendering. Observation copying has a `shadow.projector.cache_observe` CPU scope; measure instrumentation overhead separately from future reuse savings.

`RenderProjectorCacheCompareDepth` additionally reads complete depth images (maximum 1024 per side) and compares consecutive compatible fresh captures. Requires `RenderProjectorCacheDiagnostics`; both controls are session-only and default false. It reports status/frame, comparison counts, changed pixels, and differences with no observed input change. It never skips rendering. Oversized targets, readback errors and disabled mode discard the reference. This synchronously stalls the GPU: use only bounded functional captures, and disable it before measuring performance. Owner/storage/projection/origin changes and observation gaps re-prime instead of comparing unrelated depth.

Revision diagnostics distinguish geometry/texture content changes and global managed-content activity during/after capture. The global activity includes unrelated resources; it is not a dependency-scoped invalidation or a cache decision. New resource tokens also prevent comparing recycled resource identities. Explicit unknown dependencies still prohibit reuse.

### P4b actual submission observations (in progress)

With `RenderProjectorCacheDiagnostics`, each slot reports `submitted_draws`, `submitted_unknown_binding_draws`, `submitted_overflow`, `submitted_finite`, and `submitted_observations_unchanged`. Geometry/texture `*_changed_during_capture` and `*_changed_since_draw` count changed weak dependencies across draws (duplicates count), including resource destruction. The latter is evaluated at the diagnostic boundary and includes changes during submission. Unlike the retained global epoch flag, unrelated uploads do not increment these scoped counts. `depth_differences_without_submitted_change` counts compatible fresh-map differences despite unchanged recorded draw observations; it is an incompleteness detector, not cache approval. Shader uniforms/deformation, raw writes, raster/sampler policy and caster membership remain unsupported. `cache_reusable` stays false.

### P4b conditional policy and membership observations

`submitted_inactive_samplers` counts hair sampler uses proven inactive by uploaded controls; missing/nonzero controls stay tracked/unknown. `submitted_unknown_deformation_draws` identifies skinning/glTF draws without complete deformation keys. Bounded sorted scalar/vector cache values participate in draw comparisons, but matrices/arrays and raw uniform writes are not complete coverage. `caster_membership_changed` compares captured stamps across frames; `caster_membership_changed_during_capture` compares preparation with completion; `caster_membership_changed_since_prepare` and `caster_membership_late_reasons` evaluate at the requested diagnostic boundary. Reasons are insert/remove/move/rebuild/origin_shift, scene-wide and conservative. Membership changes and unknown deformation suppress `submitted_observations_unchanged`. They do not alter receiver sampleability: every map continues to render and cache reuse is disabled.

P4b spatial diagnostics: membership booleans and late reasons now use the projector clip-volume query. Unknown bounds and journal overflow remain invalidating. Submitted geometry late counts include glTF deformation/material UBO mutations; uploaded matrix/array payloads participate in exact submitted comparisons. These observations do not enable cache reuse.

P4b movement diagnostics add `caster_pending_movements`: unresolved drawable movement transactions, including events older than the capture cursor. Completion records both old and new published bounds; unknown/deformed bounds still invalidate conservatively.

### Exact rigid-cache experiment (2026-10-18, in progress)

`RenderProjectorCacheMode` is a persisted debug control, default 0: 0 off, 1 forced refresh, 2 reuse after fresh preparation, 3 additionally skip proven-empty preparation. Mode 1 compares previous physical depth to fresh depth only when the exact key matches; enable both diagnostic/depth controls and use <=1024 maps for this synchronous oracle. A difference latches reuse off for that slot lifetime. Ordinary consecutive-depth diagnostics are a different comparison and do not prove the cache key.

Top-level `cache_enabled`/`cache_reuse_enabled` indicate mode >=2, not actual hits. Slot fields `cache_supported`, `cache_would_reuse`, `cache_reused`, `cache_skipped_preparation`, `cache_capture_frame`, `cache_hits`, `cache_prepare_hits`, `cache_oracle_pairs`, and `cache_oracle_failures` describe the exact key. Physical capture frame stays old across hits; published receiver validity remains current-frame and additionally checks late changes. Mode 3 only skips empty results with unchanged global content/membership; unknown/deforming/material/pool paths render fresh. Existing `cache_diagnostics.cache_reusable=false` belongs to the broader diagnostic manifest, which never authorizes reuse. Restore cache mode as well as diagnostics after tests. No production default or performance claim is approved.

### Material and preparation extension (2026-10-18, in progress)

The exact key additionally supports resident legacy/PBR cutout and blend textures, their actual sampler settings, UV/animation transforms, cutoff and material shader. Missing substitutions, rigged/hair/pool/direct-glTF paths remain fresh. `cache_rejected_passes`, `cache_rejected_draws`, and `cache_rejected_textures` report the first detected unsupported material path; zero counts do not imply eligibility because raster policy and face pools are separate gates. The material-cache validation report preserves the temporary policy diagnostics used to identify the core-profile polygon query bug.

Mode 3 may reuse nonempty prepared batch lists **after current culling**. `cache_preparation_reused` and cumulative `cache_preparation_hits` track that path separately from `cache_skipped_preparation`/`cache_prepare_hits` (the earlier empty traversal skip). Mesh notifications, visibility/occlusion bookkeeping and buffer uploads remain active. Periodic LOD checks and group mesh updates still run; resulting dirty/group-generation changes, drawable cases or groups actually hidden by the automatic surface-area limit retain full preparation. The default nonzero safety limit alone does not block reuse. Fresh culling handles bridges; projector cameras do not run world-camera bridge sorting. Counters alone do not establish sampling validity or a speedup; pair them with `sampleable`, exact-key oracle comparisons and diagnostic-free warmed timings.

With cache diagnostics enabled, ProjectorCache logs bounded (every 120 frames) preparation fallback reasons. Forced-refresh mode also reports view/geometry/model/material/texture key-change categories for supported maps. These logs are explanatory, not performance samples.

### Stable/dynamic split experiment (2026-10-18, in progress)

`RenderProjectorCacheMode=4` retains only stable nonrigged opaque depth; all remaining submissions render into the combined map every frame. `cache_split_active`, `cache_static_reused`, `cache_static_batches`, `cache_dynamic_batches`, and cumulative `cache_split_copies` distinguish this from a whole-map `cache_reused` hit. Dynamic batch counts cover render-map entries, not face-pool/direct-glTF draws. Total `projector_depth_allocated_bytes` and transition peak include static targets. A full budget or failed allocation/copy falls back to full rendering.

In mode 4, enabling both diagnostic/depth-comparison controls at <=1024 runs a same-frame combined-versus-full oracle. It leaves full fresh depth published and latches failures; verify reuse/publication separately with depth comparison off. Disable diagnostics and shadow snapshots for timing comparisons. The composition revision uses a one-layer D24 retained array and direct image copies into the selected combined layer; cache_array_copy identifies the array path. Older GL uses the guarded depth blit. Legacy 2D uses the existing fullscreen depth-copy shader with copy/blit fallback. The cache_dependency_queries and cache_dependency_scans fields are cumulative per-slot counters: compare deltas over the capture. Resource destruction invalidates the memoized dependency result. The 2026-10-18 skybox timing gate failed despite correct reuse: keep mode 4 experimental, not a recommended performance setting. Modes 0-3 are unchanged; restore original cache mode after experiments.
