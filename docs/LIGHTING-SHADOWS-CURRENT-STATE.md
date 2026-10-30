# Lighting and shadow rendering current state

## Current-scene profile - 2026-10-29

Measurement complete, report uncommitted. Two matched-view 600-frame MCP captures in Sanctuary measure 74.35-74.64 ms/frame, with ordinary shadows taking 40.29-40.57 ms CPU wall time (54%), chiefly 33.18-33.32 ms of draw submission. Main sun submission is 16.83 ms and eight projector submissions total 15.48-15.51 ms; benefit evaluation is only 0.18-0.19 ms. A third 600-frame capture uses a different camera and is recorded separately. No code/settings change or pre-rewrite regression comparison; CPU scopes include driver waits. Graphics unchanged and original environment restored. [Report and raw evidence](../doc/performance/2026-10-29-current-shadow-bottleneck.md).

## Integrated into main - 2026-10-23

Lighting commit `4505a57053e` is now fast-forwarded into `main` in E:/BoxxyViewer. The existing Pose Studio/Poser Link edits remain uncommitted and separate; their content was verified against the saved stash. This integration does not close the outstanding broader FPS, caching, UI/other-device or future-lighting gates. Earlier uncommitted labels are historical sprint records. Main Release and focused lighting/Pose Studio/Poser Link regressions pass, including staged preferences and shaders. Integration results are tracked in [the merge report](../doc/performance/2026-10-23-lighting-merge.md).

Historical ignored output/ and .logs/ artifacts remain in E:/BoxxyViewer-Lighting; older relative artifact links should be resolved against that checkout. Keep the worktree until those artifacts are deliberately archived.


## Bounded resolve sprint - 2026-10-23 (scoped validation complete, uncommitted)

Implemented conservative projected-volume bounds for extra projector resolve and 24-pixel separable PCSS cleanup support, with neutral clears, near-plane clipping and full-screen fallback. Release, native/GPU checks and 900 live diagnostic frames pass. Eighteen alternating MCP captures show extra-pair GPU cost 0.3082 -> 0.2107 ms at three shadows (31.6%), 0.5152 -> 0.4906 at four (4.8%), and 1.4316 -> 1.4102 at eight (1.5%). Retain the measured three-shadow improvement; no noticeable whole-frame/FPS gain is established, and the broader higher-count performance gate remains open. All 163 graphics controls, camera and Shared Environment restored; viewer closed. Caching stays parked/off. Reviewer paused, self-review. [Report and artifacts](../doc/performance/2026-10-23-lighting-bounded-resolve.md).


## Live optimization — 2026-10-23 (bounded sprint complete, uncommitted)

Bounded live optimization complete, uncommitted. Count-scaled eight-map resolution measured 9.114 ms/frame versus 10.161 ms for legacy window-sized maps in this skybox, an explicit quality tradeoff. The PCSS pair early-out passed GPU correctness but failed performance and was archived/reverted. Retained change: calculate receiver-clipping cap angles once; exact parity holds across 80,000 randomized clipping steps and live benefit-evaluation CPU falls from 0.518 to 0.485 ms (6.4%, about 0.033 ms). No material whole-frame/FPS gain is claimed. Release and direct-consumer fixtures pass; 180 functional frames keep eight valid maps and zero admission misses. All 162 settings, camera and Shared Environment restored; viewer closed. Caching stays parked/off. UI/device release checks and broader P5 performance remain open. Reviewer remains paused; this is self-review. See the [live optimization report](../doc/performance/2026-10-23-lighting-optimization.md), including rejected patch, raw captures and limitations.

## Current delivery checkpoint — 2026-10-23 (uncommitted)

The core ordinary-projector feature now includes 0–8 shadows (default two; legacy ceiling two), current-frame receiver selection, stable retention/fades, safe array storage/fallback, complete existing receiver routing, and saved count/quality/memory controls. The new count-scaled resolution policy is implemented; focused native allocation, ownership, routing, diagnostics and configuration checks pass. Release and exact staged settings/XUI checks pass; core implementation is complete for offline delivery. No viewer launch or live interaction is permitted this sprint; existing live evidence remains attached to its original builds.

The new default is a 2048-pixel projector ceiling, automatic scaling enabled, and a 64 MiB depth allowance. Scaling uses the **device-clamped configured shadow limit**, not fluctuating occupied slots: count 1/2 → 2048, 3 → 1664, 4 → 1408, 5 → 1280, 6 → 1152, 7 → 1088, 8 → 1024 pixels before tighter hardware/memory constraints. The single bank remains equal-resolution. This bounds map texels near two ceiling-sized maps; it does not bound geometry submission, fullscreen visibility/filter work or milliseconds. Resolution 0 explicitly restores the window/sun-scale compatibility path and bypasses the independent allowance; disabling automatic scaling retains a fixed ceiling subject to memory safety.

Graphics > Projector Shadows owns maximum count, resolution ceiling, automatic scaling, memory allowance and actual allocation status. Settings participate in existing presets, Default/Cancel and persisted preferences; MCP overrides remain temporary. Quality changes use the existing deferred resize and validity contracts. Memory fallback now descends in 64-pixel steps instead of halving, avoiding an inversion where increasing count could increase map resolution. The 256-pixel floor, count fallback, neutral bytes and replacement-peak checks remain.

Caching is parked/off by user direction. Mixed per-light banks, time quotas, further submission/receiver/PCSS optimization and cache revival remain optional measured improvements. P6 clustered/cookie lighting and P7 point/other lighting are separate extensions, not unfinished ordinary variable-projector plumbing. New default appearance/performance, actual UI/persistence interaction and other GPU/driver coverage remain release validation; no new visual or FPS claim is made. See the [offline delivery audit](../doc/performance/2026-10-23-lighting-core-delivery.md). Older checkpoints below are historical and preserve failed experiments.

## P5 nonrigged opaque submission - 2026-10-18 (bounded investigation complete, uncommitted)

Caching remains parked/off. Measured ordinary nonrigged submission at 0.486 ms: legacy categories 0.349 ms, PBR/glTF 0.115 ms. A pass-level matrix-state candidate passed native/live correctness checks but showed no performance benefit (legacy 0.354 ms; frame 10.689 -> 10.864 ms); rejected and reverted. Retain only the profiling split. Three warmed captures per build, 120 functional frames with all eight maps valid, and visual checks are recorded. Final source matches the instrumented baseline; all 161 settings, camera and environment restored, viewer closed. No speedup claimed. Actual draw/state-transition and compatible-group evidence is required before broader batching or workers; P5 performance acceptance remains conditional. Self-review; reviewer agent remains paused. [Report](../doc/performance/2026-10-18-lighting-p5-nonrigged.md).


## P5 draw-state cost follow-up - 2026-10-18 (validated CPU cleanup, uncommitted)

Caching remains parked/off. Three warmed fixed-Midday skybox baselines confirm opaque submission dominates the remaining shadow draw categories (about 1.04 ms inclusive CPU), versus about 0.13 ms projector preparation. Existing contiguous-range batching and skin-palette reuse remain in place. The next bounded candidate reuses fixed hair uniform names in shared model setup, removing per-draw string construction/hashing while preserving every deformation reset and current-shader lookup. Low-frequency static/rigged opaque CPU child scopes expose the next decision point without per-draw timing overhead. Native hair/ordinary/physics/shader transitions and focused capture transitions pass. Release and live checks pass: all eight maps sampleable for 120 frames, no obvious static-shadow visual regression. Three warmed captures per build show projector submission 1.070 -> 0.935 ms CPU (12.6% lower), but frame time only 11.609 -> 11.526 ms and per-run p95 slightly worse; no material full-frame gain claimed. Ordinary opaque child scopes measure about 0.511 ms nonrigged versus 0.177 ms rigged. Retain the simple fixed-name cleanup; next profile nonrigged draw/state transitions before broader batching. The larger P5 performance gate remains conditional. All 161 settings, camera and environment are verified restored; viewer closed. Self-review; reviewer remains paused. [Report](../doc/performance/2026-10-18-lighting-p5-draw-state.md).


## P5 capture setup - 2026-10-18 (validated, uncommitted)

Bounded submission optimization: ordinary shadows now reset only the SSS/hair pass selectors, skipping per-object capture identity/batch/blend setup while those passes are inactive. Active capture entry still initializes every required value. Hair control names are reused rather than hashed for every draw. This reduces ordinary per-draw capture setter calls from six to two without changing geometry, materials, ordering, shader sampling or freshness. Caching remains parked/default off. Native transition tests and 1,802 SSS GPU checks (including stale-value ordinary-mode parity for eight real capture fragments) pass, as do hair setup/density checks. A stale SSS fixture now initializes its projector validity mask. Release passes. Three warmed captures per build show projector submission CPU falling from 1.411 to 1.100 ms (22.0%) and frame time from 12.631 to 12.139 ms (3.9%) in this skybox. All eight shadows remain sampleable throughout 120 functional frames; static-shadow visual checks show no obvious regression. This sequential before/after result is limited to one scene/GPU. All 161 settings, camera and Shared Environment are restored; viewer closed. The bounded capture-setup milestone is complete; broader P5 batching remains conditional on profiling. [Report](../doc/performance/2026-10-18-lighting-p5-submit.md).


## Receiver lighting / PCSS sprint - 2026-10-18 (bounded investigation complete)

Caching remains parked/default off. The bounded receiver-lighting experiment is complete: PCSS costs about 2.17 ms of GPU lighting work here, but on/off frame time differs by only about 0.09 ms. A same-texel center-gather candidate passed 1,490 GPU cases but showed no timing benefit and was reverted; no runtime optimization is claimed. Two warmed captures per state, visual checks and limitations are recorded in the [report](../doc/performance/2026-10-18-lighting-receiver-pcss.md). All 161 settings, camera and Shared Environment restored; viewer closed. Next bounded target: P5 projector draw/state submission (about 1.30 ms CPU in this scene), without reopening caching. GPU pass/coverage restructuring remains a future measured alternative.



## Receiver validation and composition costs - 2026-10-18 (in progress, uncommitted)

The preceding split-cache experiment regressed despite reduced shadow submissions. This sprint traces costs beyond the copy: receiver lookups repeatedly scan retained resource watches. Exact dependency results now reuse a resource-epoch result; content publication and resource destruction invalidate that result, and membership/pending movement is still checked on every lookup. A new capture resets the memo. Native tests cover repeated lookups, unrelated mutations, retained mutations, destruction, recapture and pending movement. No approximate refresh interval or reduced shadow quality is introduced.

Composition experiments now separate dynamic submissions, static refresh and copy costs. The selective-stencil prototype passed correctness but failed the net-performance gate and was removed. Retained depth now uses a one-layer D24 array for the array backend, enabling same-format direct image copies; legacy targets retain full-depth composition. Scratch cull storage retains capacity and releases draw references after submission. Stable observation matching uses a linear unchanged-order path with pointer sorting only on reorder, and a failed storage budget skips classification. Slot diagnostics expose dependency query/scan counts and array-copy use. Final Release and focused native/GPU checks pass. MCP validates camera transitions, eight-map reuse, the original-budget full-render fallback and legacy two-map parity. Three warmed full-resolution pairs average **11.685 ms cached versus 11.273 ms off (3.66% slower)**: the performance gate still fails. Cache remains off by default; P4b/c/d performance acceptance and P4f remain open. Matching visual captures show no obvious static-shadow regression; no recovered skybox FPS is claimed. All 161 original graphics values are verified restored, including mode 0, the 64 MiB budget and window-relative resolution. Camera position/FOV match exactly; directions are within 1e-5 and camera is unlocked. Shared Environment is restored with no local override. The viewer was closed through MCP as requested; no secondlife-bin process remains. [Sprint report](../doc/performance/2026-10-18-lighting-p4-composition.md).


## Stable opaque / dynamic depth split - 2026-10-18 (in progress, uncommitted)

The preceding skybox benchmark showed that full material validation cost more than nonempty preparation reuse saved. This sprint implements the planned P4f prototype as opt-in cache mode 4: consecutive exact opaque-input observations identify a revocable stable subset; all alpha/masked, rigged, hair, face-pool and direct-glTF casters remain on the fresh dynamic path. Stable depth is copied into the ordinary combined map before dynamic submissions, so PCSS/opaque/alpha/fog consumers retain one complete depth image. Changed, removed or newly arriving candidates alter the stable set before reuse. No author/server static flags or stale-shadow refresh interval are introduced.

The classifier uses flat sorted observations and partitions in original submission order, avoiding per-draw tree allocations. Opaque shader identity is stored once in the key header. GL 4.3 uses direct D24 image copies; older APIs retain the guarded nearest-depth blit. Only opaque retained inputs are validated in mode 4; it does not query material samplers or recheck immutable finite arrays at each receiver. Modes 0-3 retain their existing material-aware behavior. Static D24 storage is accounted inside the existing projector byte budget, with full-render fallback when storage or copy is unavailable. Config changes and owner retirement release static resources. Fresh culling/sorting remains active; this targets submission/raster savings rather than adding more preparation machinery.

A same-frame debug oracle compares combined static-plus-dynamic depth against a complete fresh render and leaves the fresh image published; any mismatch latches reuse off for that slot.

Release and native/GPU checks pass. Final MCP checks cover same-frame depth parity, sustained reuse with the oracle off, camera motion, capacity transitions, memory fallback and release. Seven skybox maps reuse stable depth on all 180 normal frames, with all eight maps sampleable. Flat observations, linear partitioning and one opaque shader identity per key reduce inclusive validation/partition cost from about 1.175 to 0.508 ms; direct image copies reduce copy cost to about 0.119 ms. However, three warmed paired runs average **14.160 ms/frame split versus 12.769 ms off** at eight 1024 maps: the net performance gate fails. Keep cache mode/default 0; P4b/c/d performance acceptance and P4f remain open. Next isolate composition/dynamic submission cost, evaluate cheaper exact composition and cost-based retention, then shared material dependency validation before caching static masked content. Do not broaden or enable the slower path merely because reuse works. Explicit legacy 2D oracle checks also pass. All 161 original graphics settings, camera and Shared Environment are restored; viewer remains running. [Sprint report](../doc/performance/2026-10-18-lighting-p4-split-cache.md).


## Material-aware cache and nonempty preparation - 2026-10-18 (in progress, uncommitted)

Nonrigged legacy/PBR cutout and blend paths now have exact depth keys for resident texture content/lifetime, actual sampler settings, UV/animation transforms, alpha cutoff, shader identity and double-sided state. Nonrigged geometry uses actual current model/buffer inputs rather than the unrelated TAA-static classification. Missing resident textures and rigged/hair/pool/direct-glTF paths still render fresh. Sparse indexed texture holes now bind white deterministically in the shared shadow renderer and cache key. Material-key collection stops immediately when an unsupported path is found; each unique texture is queried once per light. Cache hits retain texture activity/bind statistics.

Mode 3 additionally reuses nonempty prepared batches after **fresh culling** when the identical clean group list and draw-map generations remain valid. Mesh-load notifications, periodic LOD/visibility/occlusion bookkeeping, group mesh updates and buffer flushes are retained; resulting generation changes, dirty groups, drawable/pool paths, render-policy changes and groups actually hidden by the surface-area policy fall back to full preparation. Draw-info and group references are lifetime-safe and bounded. This does not skip nonempty culling or approximate animation.

Fresh culling retains spatial-bridge traversal; projector cameras do not run the world-camera bridge state sort. The production fixture covers bridge admission with unchanged groups.

The fixed raster eligibility gate and deterministic sparse binding admit two skybox maps. Their six to eight animated material inputs change each frame, so whole-map depth reuse remains correctly blocked. Earlier zero-hit captures cannot be attributed solely to unsupported materials.

Release, focused native/GPU checks and 360 final MCP functional frames pass. Two skybox maps reuse nonempty preparation in 179/180 steady frames and all 180 camera-transition frames, with all eight maps sampleable. Animated UVs still prevent steady whole-map depth reuse. Three warmed timing pairs show mode 3 at 12.408 ms/frame versus 11.923 ms off; validation outweighs the small preparation saving. All 161 original graphics values, camera and Shared Environment are restored; viewer remains running. Cache stays off by default; P4b/c/d performance acceptance remains open. Next: cheaper authoritative validation, independent preparation eligibility, and evaluate the planned static/dynamic split against measured costs. [Sprint report](../doc/performance/2026-10-18-lighting-p4-material-cache.md). Earlier milestones below are historical.

## P4b/c/d combined cache milestone - 2026-10-18 (in progress, uncommitted)

The first opt-in exact reuse path is implemented. `RenderProjectorCacheMode` selects off (0, default), forced-refresh validation (1), reuse after fresh cull/sort (2), or additionally skip preparation for proven empty results (3). Per-slot records separate physical capture age from current-frame publication. Clears occur only when a fresh render is required, for array and legacy storage. Unsupported paths render fresh; late mutation of reused content suppresses shared receiver sampling.

The audited key covers rigid untextured ordinary legacy/opaque-PBR batches, exact effective model/origin and projector transforms, geometry lifetime/content, double-sided state, render policy, shader and storage identity. Alpha/masked/rigged/hair, face pools and direct glTF remain unsupported for reuse. Mode 3 requires an empty prior prepared result, unchanged global membership/content, and no pending movement. It does **not** skip nonempty preparation or claim its visibility/streaming/LOD side effects are solved.

Release, native decisions, GPU depth-lifecycle checks and 690 MCP functional frames pass. All 160 prior graphics values, camera and Shared Environment are restored; new cache mode is off, viewer running. Live skybox tests exercise conservative fallback: all seven occupied maps are unsupported, with zero reuse hits. P4b/c/d are **not closed**: controlled in-viewer supported hits, oracle pairs for that key, profitable repeated timings, broader material eligibility and nonempty preparation-side-effect handling remain acceptance work. See the [combined sprint report](../doc/performance/2026-10-18-lighting-p4bcd-cache.md). Earlier checkpoints below are historical; self-review only, reviewer remains paused.

## P4b conditional policy and membership milestone — 2026-10-18 (validated, uncommitted)

The shared shader wrapper now classifies an inactive hair sampler only from a known uploaded zero control. Missing/nonzero controls remain dependencies. `hairBoundsMap` exclusion additionally requires a shadow fragment source using the shared depth-capture branch; receiver lighting programs are not covered by that exclusion. Actual submissions copy bounded, sorted scalar/vector uniform-cache observations, including branch controls and alpha parameters. Skinning and direct glTF inputs are explicitly incomplete rather than being accepted because their vertex buffers did not change. Matrix/array uniforms, active guide data, UBOs/SSBOs and raster/sampler state remain open.

A separate main-thread membership stamp covers octree add/remove/destruction, spatial motion/origin shifts, pending move/rebuild/retexture requests, drawable unlink and direct glTF scene-list edits. It catches entrants as well as disappearing prior dependencies without retaining drawable pointers. Changes during preparation/submission and after capture are visible separately from resource uploads, with late reason names. This guard is intentionally scene-wide: it is a correctness baseline, not a claim of spatially selective or profitable reuse. Source audit reaches description/name-driven shadow/SSS batch changes through dirtySpatialGroup/markRebuild. Arbitrary raw policy writes remain unsupported.

Scope: shared shader query, actual submission collector/publication/export, spatial and pending lifecycle hooks, direct glTF membership, native fixtures, feature/MCP docs and live comparisons. No server settings, new controls, render scheduling changes or cache activation. Source-based condition policy and global membership breadth must be revisited before production reuse. Self-review; separate reviewer paused. Native checks and Release pass; MCP skybox validation passes 420 detailed frames, 2,640 fresh-depth pairs and 2,400 timing samples. Inactive controls remove blanket hair binding uncertainty; active/unknown deformation still blocks reuse. A late rebuild is detected for six maps. Scene-wide membership changes block every candidate, and opt-in submission collection costs about 2.75 ms here: spatial relevance and cheaper stable shader-state observations are required next. All 160 settings, camera (within 0.003 degrees) and Shared Environment restored; viewer running, diagnostics off. [Report and raw evidence](../doc/performance/2026-10-18-lighting-p4b-policy.md).


## P4b submitted-caster and scoped dependency milestone — 2026-10-18 (validated, uncommitted)

Actual draw submission now has a scoped observer at the shared vertex-buffer indexed, fast-indexed and array draw entry points. The main-projector scope records bounded draw order/ranges, managed geometry revision, current renderer matrices, shader identity and shader-mapped texture channels. This reaches shared volume, pool and direct glTF draws without maintaining a second list of pass-specific submit rules. The older prepared census remains available for comparison.

Managed resource revisions now expose weak lifetime-safe watches: destruction expires a dependency without retaining the GL resource or dereferencing a drawable. Texture units carry the resource actually bound, including default-image/media substitutions; manual names and unsupported bindings remain unknown. Completion and diagnostic receiver boundaries report changed geometry/texture dependencies separately from unrelated global epoch activity. Counts are changed draw dependencies, not unique resource counts. No mutation changes slot sampleability yet: every map still renders, and P4c reuse remains disabled.

Scope audit: callers include all three vertex-buffer GL draw entry points, both managed texture bind overloads and fast binding, fallback/manual/cubemap/unbind paths, slot publication/diagnostic export, native fixtures and MCP captures. No new settings or server changes. Direct glTF node/material/joint UBOs, skin/hair deformation, shader uniforms, raster policy, texture matrices/sampler state, raw GL writes and caster membership/lifetime still need complete keys. Actual draw coverage is not complete input coverage. The existing fresh-depth oracle can now count differences despite unchanged submitted observations, exposing those remaining gaps rather than accepting them.

Focused native checks cover scope restoration, zero-count draws, unrelated/relevant mutation, resource expiry/replacement, mutation during submission, overflow, real texture fallback/override functions, existing revision publication and pack-state-safe depth readback. Release and MCP validation pass: 420 detailed frames, 2,340 full-depth pairs and 2,400 timing samples. Three maps remain pixel-stable and four change; watched late dependency counts stay zero while global activity flags every map. All draws still have unknown bindings; linked hair samplers expose the next conditional shader/deformation policy requirement. No complete key or cache reuse is approved. Opt-in submission observation costs about 0.53 ms here; always-on watch cost is not isolated. All 160 settings, camera and Shared Environment restored; viewer running, diagnostics off. [Report and raw evidence](../doc/performance/2026-10-18-lighting-p4b-submissions.md). Self-review only; separate reviewer remains paused.


**P4b managed-content/depth-oracle milestone validated (2026-10-18, uncommitted); P4b remains open.** Geometry/texture resource revisions, capture-boundary mutation observations and bounded exact fresh-depth comparisons pass Release, focused native checks, 1,050 detailed MCP frames and 2,400 separate timing samples. The seven-map scene has three pixel-stable maps and four changing maps, including camera replay, while broad prepared metadata changes for all seven. Next: actual submitted-caster manifests and dependency-scoped late invalidation; global activity is too conservative to authorize reuse. All 159 prior settings, camera and Shared Environment restored; diagnostics off. [Evidence](../doc/performance/2026-10-18-lighting-p4b-content.md).


**P4b first diagnostic milestone validated (2026-10-18, uncommitted); P4b remains open.** Main-view slot observations track exact projection/storage/origin inputs and bounded prepared-batch metadata. Release, focused native checks, 1,110 detailed MCP frames and 2,400 timing samples pass; all 158 prior settings, camera and Shared Environment are restored. Every map still renders. Geometry/alpha publication revisions, lifetime, pool/direct-glTF submission, deformation/policy and late mutations remain required before exact-cache validation and P4c reuse. P4a broader quality/default decisions remain open. [Evidence](../doc/performance/2026-10-18-lighting-p4b-observations.md).


**P4a first milestone validated (2026-10-18, uncommitted).** Opt-in equal-resolution projector budget, peak-aware replacement and matching-bank reuse pass native tests, Release, 1,260 final-build detailed frames and a 266-program audit. Estimated depth storage at eight layers falls from ~361 MiB at 3440 to ~32 MiB at 1024; this is a quality tradeoff, and concurrent-game timings show no established FPS gain. All original settings/camera/Shared Environment restored. Defaults remain unchanged. Next: broader quality/dense-scene evaluation and default/preference decisions before closing P4a; mixed per-light assignment and caching remain later work. [Report](../doc/performance/2026-10-18-lighting-p4a-budget.md).

**Previous checkpoint (2026-10-18, uncommitted): P3 scoped implementation complete.** The 0–8 array budget (default two; legacy ceiling two), receiver routing, preferences and diagnostics are implemented. Final Release passes 600 detailed fixed-Midday frames, seven independently inspected projector shadows plus neutral unused slot, and a 266-program audit. A real reusable-scratch implementation was compared over 12,000 warmed samples across two scenes, then removed: packed pairs retain quality with lower measured cost. All 156 settings, the user's platform camera and Shared Environment are restored. Preferences UI interaction/persistence and another GPU/driver remain release follow-ups by explicit user agreement; source deletion/type coverage is production-native, not live object editing. Next: P4a independent projector resolution/memory budget. [Closeout evidence](../doc/performance/2026-10-18-lighting-p3-closeout.md). Earlier checkpoint narratives below are historical.

**Validated repair (2026-10-18, uncommitted): High-altitude raster-depth precision explains the reproduced Afternoon PCSS artifacts.** Applying view translation before projection removes the broad false platform shadow and scrambled projector lighting at the saved camera, with original PCSS bias. Shared world/shadow/alpha/motion integration, Release build, focused GPU/native regressions and MCP angle/quality comparisons pass. All 156 session graphics values, original Afternoon sky/water and camera are restored; viewer remains running. User confirms the reported Afternoon issue looks much better. Other GPU vendors and a matched pre/post performance comparison remain open; do not claim all historical PCSS cases solved. See the [investigation and regression evidence](../doc/performance/2026-10-18-lighting-afternoon-pcss.md).

**Previous checkpoint (2026-10-18, uncommitted): P3 preferences/debug milestone validated; P3 remains in progress, P1/P2 complete.** The Shadows page exposes the saved 0–8 projector budget (default two, legacy ceiling two). PCSS diagnostics select all four projector pairs, with shared readiness checks and neutral unavailable-pair fallback. Release, focused native/GPU/configuration checks and 60 fixed-Midday MCP frames pass; settings/camera/environment restored and viewer closed. Actual preferences UI interaction/layout and disk-persistence roundtrip remain untested through MCP. Next: controlled shadow/handoff acceptance and warmed packed-pair versus scratch measurements, plus remaining device coverage. P4 caching is unimplemented. Earlier checkpoint narratives below are historical.


**P1 current-frame opaque admission, 2026-10-17 (in progress):** nearby lights now refresh once in the main view before shadow generation. Opaque lighting consumes a prepared, capped admission list; probes and snapshots query their own frustum without replacing the main list. This is the source/admission foundation, not the complete receiver union or a switch to current-frame shadow nomination. Native tests, a clean Release build and nine live GL-debug captures (1,800 frames) pass; see the [admission report](../doc/performance/2026-10-17-lighting-p1-admission.md).

**P1 content-validity follow-up, 2026-10-17 (in progress):** ordinary projector sampling now requires matching captured owner, current main frame and resource generation. Allocation/release and main-generation entry invalidate content; publication follows depth rendering. Receiver matrices use the captured projection, including auxiliary views that exit directional generation early. Native/GPU checks, Release build and 15 live GL-debug captures (2,880 frames) pass for this bounded checkpoint; see the [validity report](../doc/performance/2026-10-17-lighting-p1-validity.md). The separate reviewer agent is paused by user direction.

**P1 eligibility validated, 2026-10-16:** shared source eligibility now retires disabled main-view projector owners/pending nominations and resets fades before generation early returns. Repeated local-count-zero captures record zero ordinary projector renders, fixing P0-R11; re-enable, mode cycling, empty-view cleanup and existing handoffs pass. Release/native tests plus 21 ordinary and five GL-debug captures are recorded in the [P1 eligibility report](../doc/performance/2026-10-16-lighting-p1-eligibility.md). Capacity remains two; current-frame selection and depth freshness remain open P1 work.

**P0 scene follow-up validated, 2026-10-16:** complete main/probe capture pairing, monotonic CPU timing and measured handoff fades now pass in the prepared scene. The [follow-up report](../doc/performance/2026-10-16-lighting-p0-probes.md) records 45 ordinary measurement captures, 18 longer paired comparisons, lifecycle/feature checks, then ten GL-debug captures and a final ordinary smoke of the depth-state repair. Original camera, all 152 effective graphics values and Shared Environment were restored. The prior baseline remains evidence for its original binary; broader P0 gates remain open.

**Live baseline recorded, 2026-10-16:** 19 captures establish the current two-slot behavior and feature costs in the user-prepared three-projector scene. The [baseline report](../doc/performance/2026-10-16-lighting-projector-baseline.md) includes raw samples, repeated timings, screenshots and verified restoration. Full P0 acceptance remains open.

Implementation is now isolated in `E:\BoxxyViewer-Lighting` on `codex/lighting`. P0 supplies the correctness/measurement foundation and P1 hard eligibility is validated; ordinary projector capacity remains two. The [governing architecture directive](LIGHTING-SHADOWS-IMPLEMENTATION-PLAN.md#governing-architecture-directive) requires foundational systems to be reworked when that makes the lighting implementation more reliable, efficient or maintainable.

Status: **P1 scoped implementation complete, uncommitted; broader P0/device coverage remains open.** Updated **2026-10-17**. Peak receiver-benefit ranking now runs in ordinary rendering; capacity remains two. The source audit below describes the historical baseline unless a later checkpoint explicitly supersedes it.

The two-light restriction applies to **ordinary shadowed projector light sources**, not to the number of objects that can cast shadows. Increasing it is feasible. The restriction is embedded in map storage, light selection, shader bindings, opaque shadow-result channels, and several consumers. Raising an array size alone will not produce correct additional shadows.

The strongest direction for a variable count is to give projector shadows their own bounded resource budget, improve selection independently, and test depth-array storage against the earlier four-texture proposal. More lights also require work on receiver lighting, especially transparency and fog, whose budgets are separate. A wholesale renderer replacement is not a prerequisite.

**Project constraint:** all shadow allocation, automatic per-light resolution and cache policy must be local to the viewer. Existing server-authored light data stays unchanged. Residents can choose a global budget/quality setting; lights do not need a new server-side resolution property.

The [implementation plan](LIGHTING-SHADOWS-IMPLEMENTATION-PLAN.md) owns proposed changes, dependencies, acceptance checks, and open decisions. The [September four-projector study](FOUR-PROJECTOR-SHADOWS-PLAN.md) remains historical evidence for a smaller implementation. This document owns current behavior and the reasons behind the plan.

## Phase 1 hard source eligibility

`isProjectorShadowEligible()` shares global local-light/projector policy, live drawable/volume and light/spotlight type, HUD/attachment/avatar restrictions and `[no-shadow]` across retirement, nomination, projection preparation and opaque/alpha/fog/debug slot lookup. `isMainShadowView()` separates mutable main ownership from read-only auxiliary eligibility. Main retirement runs before the first `generateSunShadow()` return; pending reset runs before deferred-lighting returns after generation consumes the prior nominations. Unlink also zeros fade. Cubemap opaque reuse remains allowed and alpha retains its existing cube exclusion.

The native regression and [26-capture report](../doc/performance/2026-10-16-lighting-p1-eligibility.md) validate this first slice. That first slice changed ordinary projector eligibility and ownership. The 2026-10-17 content-validity follow-up below adds a separate sampling contract; allocation policy, current-frame receiver admission, ranking, camera-dependent transitions and focused SSS/hair policies remain unchanged. Auxiliary reuse events count path entry, not valid maps. Full P1 is still open.


## Phase 1 current-frame content validity

`ProjectorShadowContent` records the captured owner, frame, resource generation and light-view/projection matrices separately from selected ownership. Allocation attempts and release advance the resource generation and invalidate content. Main `generateSunShadow()` invalidates before any early return; only completed map submission/flush publishes the captured state. `getProjectorShadowIndex()` additionally requires this state to match the owner, current frame and available depth target.

The common `projector_shadow_mask` rejects invalid slots before PCF/PCSS sampling, including the opaque fullscreen visibility pass. Alpha and fog also retain their index/mask checks. Auxiliary views reproject the captured matrices before any directional early return, without changing ownership/content; they no longer rebuild projector matrices from potentially newer light metadata. The real-GLM native test checks camera-independent projected coordinates and inverse reconstruction at skybox altitude.

This is strict per-frame validity, not caching or a complete scene revision system. A skipped main map becomes unshadowed; eligible owners may remain selected. Late geometry/material publications within the same frame, origin/world changes, snapshot semantics and exhaustive auxiliary-view coverage remain explicit follow-up gates. Allocation failure fallback and framebuffer validation remain P2 work. The count, ranking and fade algorithm are unchanged.

## Phase 0 diagnostic foundation

The worktree exports actual linked shader resources through `shader_resources` in the local MCP. Reflection reads live sampler types, active array elements and each final unit assignment after indexed-material offsets. Reports include program hashes, retained source stages, permutations, cached-binary status, GL/GLSL identity and device limits. The analyzer checks incompatible aliases, unit ranges, mapper agreement and available per-stage counts. On contexts without program-interface queries, stage counts remain unknown. Missing uniforms can be undeclared or optimized out; active array sizes do not prove source-declaration sizes.

This export is a resource/assignment audit, not validation of the textures or framebuffer bound at a particular draw. A separate GL-debug session exercises existing framebuffer and tracked-state checks across mode/size/PCSS/transparency/reload cycles; this still does not establish exhaustive per-draw sampler completeness. [Khronos program introspection](https://wikis.khronos.org/opengl/Program_Introspection) describes the reflection boundary; the [OpenGL 4.3 specification](https://registry.khronos.org/OpenGL/specs/gl/glspec43.core.pdf) distinguishes active sampler counts from texture-unit indices and prohibits incompatible sampler types sharing a unit.

Capture schema 4 retains the schema 3 separation of compiled/policy capacity, allocated maps, occupied owners, pending owners, fades, dimensions and D24 planning bytes. Events distinguish actual rendering, clear-only cascades, mode disablement, the empty directional point-cloud exit and auxiliary-view projector reuse. Candidate visits record existing priority, eligibility outcome and nomination at that visit. Nominations still occur during lighting for the following frame and can later be displaced; these records are not a complete pre-shadow census.

Current-frame content validity is now explicit: diagnostics distinguish `sampleable_slots`/per-slot `sampleable` from occupied owners and allocation, with captured owner/frame/resource-generation fields. There is still **no cross-frame cache-validity or dirty-revision contract**; same-frame late caster/material changes remain a P4 dependency. Capture-only scopes separate ordinary directional/projector culling, preparation and submission/raster intervals while retaining aggregate names. GPU intervals remain inclusive elapsed time, not isolated hardware utilization. End-of-render diagnostic snapshots add capture CPU cost, including `render_submit`; measure that overhead before interpreting small timing differences.

**Probe observation follow-up (P0-R7):** schema 4 preserves the pre-present main metrics and continues recording through reflection/snapshot work. Post-main GPU names have a separate prefix, events/candidates record their phase, and `end_of_views` complements the old `end_of_render` snapshot. Collection waits for a final GPU timestamp and matching completed CPU payload. The original baseline's schema 3 window remains historical. Final paired samples now demonstrate auxiliary directional generation and projector reuse while preserving main/post-main slot ownership. Bounded replay records all four scene handoffs and 289 intermediate slot fades, with correct new-owner generation, velocity and restoration. The follow-up report records the exact source and binary for each result.

CPU capture timing now uses one local `steady_clock` domain. Review found negative sub-microsecond scopes in the older epoch/LLUnit path; old artifacts remain unsuitable for fine-grained CPU overhead claims. The fixed source passes 100,000 optimized nested scopes and all checked live payloads. The current bounded shadow-record/snapshot policy adds 0.0690–0.0806 ms CPU-frame time across three alternating 1,200-frame pairs; both variants retain timers, so total instrumentation cost remains open.

Details are bounded to 64 events and 256 candidate visits per frame and 4,096 of each per capture, with counts and truncation exposed. Raw capture retrieval uses identity-checked pages of at most 64 frames to avoid oversized bridge responses. These limits apply to diagnostics, not rendered lights.

The repaired cleanup fixture links production hair helpers and passes all 16 cases. The independent Release build and automated regressions pass; the foundation audit reports 273 freshly linked programs with zero errors. The prepared-scene configuration reports 266 programs with zero errors both initially and after mode/PCSS cycles; 265 programs in its final export were restored from cached binaries. The same six explicit-binding warnings retain their inspected provenance. The [P0 validation report](../doc/performance/2026-10-16-lighting-p0-foundation.md) owns build/test evidence, and the [projector baseline](../doc/performance/2026-10-16-lighting-projector-baseline.md) owns the new runtime results. The follow-up exports 273 programs with zero errors, including cached startup and fresh reload; its GL-debug startup also exposed and repaired the UI backdrop using the wrong depth-state guard. Broader feature/view, exhaustive draw-time resource, total instrumentation-overhead and physical-device coverage remain open.

## Existing light and shadow budgets

| System | Current budget and behavior | Consequence |
| --- | --- | --- |
| Ordinary directional shadows | Four allocated sun/moon maps per render-target pack; the main view considers four cascades and probe views two. `RenderShadowSplits` is the last enabled cascade index, normally 3 for four cascades. | These are views of one active celestial light, not four additional local lights. |
| Ordinary projector shadows | Two global depth targets and two current/target/fade slots. Enabled by `RenderShadowDetail > 1`. | Only two local projectors receive ordinary scene shadow maps. |
| Ordinary point lights | Deferred local illumination without an ordinary omnidirectional shadow-map path. | Increasing projector capacity does not give point lights shadows. |
| Deferred local lights | `RenderLocalLightCount`, currently default 256 in the inspected settings. Camera-distance ordering is applied before per-light validity/frustum rejection in the lighting loop. | Many lights can illuminate opaque surfaces while only two projectors are shadowed. The cap is not a guarantee of 256 contributing lights. |
| Forward local lights | Eight legacy light-state positions, with six ordinary local positions at indices 2–7. | This fixed forward budget is distinct from the deferred and shadow budgets. |
| Transparent receiver selection | Up to six local lights per receiver bounds when `RenderAlphaReceiverLights` is enabled; six projected-texture bindings when supported. | More global shadow slots alone cannot make a transparent surface receive every local light. |
| Fog | Up to eight selected local lights, including at most four textured projectors; only the two existing ordinary projector maps can shadow them. | Light count, projected-texture count, and shadow count must not be conflated. |
| Focused skin transmission | Separate sun/moon plus two selected local-light captures for the selected subject. | These encode thickness/entry/exit information and cannot simply become ordinary shadow layers. |
| Focused hair transmission | Separate three-tile bounds/density resources: celestial plus two selected local lights for one nearby subject. | Hair surface highlights use ordinary shadowing; transmission has an independent visibility budget. |

Sources: [pipeline storage and selection](../indra/newview/pipeline.h), [pipeline implementation](../indra/newview/pipeline.cpp), [transparent receiver selector](../indra/newview/llalphalightselection.h), [fog constants](../indra/newview/llvolumefog.h).

The inspected source defaults are `RenderShadowDetail=1`, `RenderShadowResolutionScale=1.0`, `RenderShadowSplits=3`, `RenderLocalLightCount=256`, `RenderAlphaProjectors=true`, `RenderAlphaReceiverLights=true`, `RenderPCSSEnabled=true`, `RenderPCSSQuality=0`, and `RenderPCSSCleanup=3`. Saved user settings, automatic presets, hardware gates, and the current uncommitted defaults work can produce a different live configuration. In particular, PCSS being enabled does not imply projector shadows are enabled. See [settings.xml](../indra/newview/app_settings/settings.xml).

## Frame flow and ownership

The normal main-view flow in [llviewerdisplay.cpp](../indra/newview/llviewerdisplay.cpp), around lines 771–1055, is:

```mermaid
flowchart TD
    A[Geometry updates and main camera cull] --> L[Current nearby sources and opaque admission]
    L --> B[Directional and current projector shadow maps]
    B --> C[Independent skin and hair transmission captures]
    C --> D[Main view sorting and G buffer rendering]
    D --> E[Sun AO and two projector visibility channels]
    E --> F[Shadow cleanup and deferred local lighting]
    F --> G[Projector nominations for a later shadow generation]
    G --> H[Transparent and OIT lighting with direct shadow sampling]
```

This diagram shows the relevant dependency order, not every post-processing pass. `prepareLocalLights()` now refreshes `calcNearbyLights()` once before shadow generation and records opaque admission; `setupSpotLight()` nominates projector targets during deferred lighting, after that main frame's shadow generation. The ordinary selector therefore consumes targets from an earlier lighting pass. First-frame fill and changes during movement have this latency in addition to fades.

`renderShadow()` does per-view culling, sorting and submission. Ordinary shadow rendering disables ordinary camera occlusion culling. An object invisible from the eye may still cast a visible shadow, so copying the main camera's visibility list is unsafe. The special skin/hair capture passes reuse a sorted list only where their capture frusta agree. See `renderShadow()` around line 12320 and `generateSunShadow()` around line 13566 in [pipeline.cpp](../indra/newview/pipeline.cpp).

Directional depth targets belong to `RenderTargetPack`: main, auxiliary, and hero-probe packs. The two projector depth targets belong to `LLPipeline` globally. Cubemap updates reuse projector depth maps without renominating their owners or rerendering those maps; receiver matrices are reconstructed for the view. Transparent projector shadow lookup explicitly avoids assigning ordinary shadow slots during cubemap rendering. Preserve or deliberately revise these different behaviors; sharing the word “probe” does not make the paths interchangeable.

The code also has mutable global view state: `sCull`, `LLViewerCamera::sCurCameraID`, render masks, draw pools, geometry rebuild queues and GL state. Calling existing `renderShadow()` instances concurrently would race that state. Independent worker preparation requires immutable input and explicit ownership first.

## How the two projectors are chosen

### Eligibility and ordering

`calcNearbyLights()` filters HUD sources, disallowed attachment lights, and certain muted/complex/slow avatar sources. It orders candidates by camera distance minus the light's authored radius, with a bonus for moving sources and highest priority for selected lights. Equal distance falls back to drawable pointer ordering in `Light::compare`. These rules govern the candidate list, not a measured contribution to the visible image.

The shared `collectDeferredLights()` query visits only the first `RenderLocalLightCount` entries, then rejects dead/disabled/HUD sources, disallowed attachments, non-finite/negligible inputs and light bounds outside the camera frustum. Main opaque lighting consumes that prepared list; probes and snapshots run the same query for their own frustum/scale. Eligible projectors call `updateSpotLightPriority()` and eventually `setupSpotLight()` in either the volume or fullscreen spotlight path. “MultiSpotLight” still draws each projector individually. See [pipeline.cpp](../indra/newview/pipeline.cpp), `calc_light_dist()` at 5893, `calcNearbyLights()` at 5917, and the local-light loop at 9922.

`LLVOVolume::updateSpotLightPriority()` estimates pixel area using a radius-sized box whose center is shifted in the projector direction and against the camera direction. It does not evaluate actual illuminated receiver coverage, light intensity, attenuation at a receiver, cookie brightness, existing occlusion, or shadow rendering cost. The same priority feeds projected-texture streaming statistics, so changing its meaning globally could also change texture loading. A shadow-specific score should leave the texture-priority use intact. See [llvovolume.cpp](../indra/newview/llvovolume.cpp), lines 3456–3478, and its caller in [llviewertexturelist.cpp](../indra/newview/llviewertexturelist.cpp).

`setupSpotLight()` inserts the top two positive priorities into pending slots using strict `>` comparisons. There is no explicit stable object-ID tie-break or benefit threshold for replacing a comparable incumbent. Its draw-order dependence includes separate outside-volume and fullscreen-projector lists. A large dim beam can outrank a small bright beam; a large beam directed away from important receivers can be overvalued. These are consequences of the score, not measured frequencies of failure in-world.

### Handoff and fades

In `generateSunShadow()`, an owner still present in either desired slot fades toward full shadow strength. Others fade toward zero, then take a desired light absent from the other slot. That “other slot” is literally `(i + 1) % 2`; increasing loop bounds would break uniqueness. `mSpotLightFade` is shadow strength; receivers generally get `1 - mSpotLightFade` as the amount added toward fully lit.

Fade progress is elapsed time multiplied by a camera-velocity factor with a minimum of one. Stationary-camera full-range fades therefore take roughly one second; movement can accelerate them. Fades soften the visible transition but do not provide ranking hysteresis. Fading-out owners still consume a slot and render a map.

`[no-shadow]` is read from the emitting prim's cached description. Tagged sources are excluded from nomination and removed from both current and pending slots without the usual fade. Metadata refresh is throttled and asynchronous, so a remote description edit is not guaranteed to appear immediately. Drawable destruction removes matching references. See `setupSpotLight()` at 11673, the handoff at 14118, drawable removal around 2154 in [pipeline.cpp](../indra/newview/pipeline.cpp), and [llvovolume.cpp](../indra/newview/llvovolume.cpp), `projectorShadowsDisabled()`.

### Source hazards to reproduce before changing selection

| Observed control flow | Risk to cover in a regression |
| --- | --- |
| Historical P0 mode 0 retained two owner IDs despite zero allocated maps. P1 now retires ineligible owners and zeros fades before the early return. | Live mode-cycle regression passes. The new frame/resource/owner check additionally refuses content until depth has been rendered; the bounded Release/live validity follow-up passes. |
| Historical P0-R11: `RenderLocalLightCount=0` retained owners/targets and rendered 360 ordinary projector maps across 180 frames. | The P1 eligibility slice retires both current and pending owners before main generation early returns, resets fades and refuses bindings at count zero. Two 180-frame live disabled captures confirm zero owners/pending/fades and zero ordinary projector renders. |
| Pending slots now reset before deferred-lighting early returns in the main view. | Stale zero-count nominations are removed. Nomination still occurs during drawing for the next frame; moving production to a current-frame receiver-aware snapshot remains P1 work. |
| P1 shares hard source exclusions across retirement, nomination, projection preparation and opaque/alpha/fog binding. | Native tests cover disabled/type-changed/dead/missing-volume sources, attachment/avatar restrictions and tags; live server-driven object changes remain untested. |
| An empty directional receiver point cloud still returns before projector generation/fades, but P1 hard eligibility retirement now precedes that branch. | Ineligible owners clear even in an empty opaque view. Eligible owners can remain resident, but the validity follow-up refuses their skipped/old depth. Separating projector generation from directional receiver coverage remains P1 work for fog/transparent-only views. |
| `sampleSpotShadow()` uses the directional `shadow_clip.z/w` distance fade and cutoff. | Local shadow reach is coupled to directional receiver/cascade coverage. A projector range change alone does not remove that limit. |

The historical mode-0 owner/allocation distinction and count-zero unnecessary generation were measured in P0. New P1 policy/mode/empty-view behavior above has native and prepared-scene live evidence; server-driven source mutation remains native-only coverage. Other entries remain source-level findings and acceptance targets.

### Existing logic worth reusing

[LLAlphaLightSelection](../indra/newview/llalphalightselection.h) already handles finite bounds, conservative projector intersection, radius/falloff attenuation, contribution ranking, a hierarchy to avoid scoring every light for every receiver, and deterministic ties after UUID ordering. Its score uses peak linear RGB strength, whereas `sssLightScore()` uses luminance. Skin/hair local selection already tests subject/projector intersection, applies a 1.25 incumbent multiplier, and uses a bounded 200 ms time-based fade. Fog uses volume proximity and color, then prefers lights that already have shadow slots.

Reuse the geometry and attenuation principles without treating these selectors as interchangeable. A skin subject is a small sphere, a transparent draw has bounds, fog occupies volumes, and the ordinary shadow scheduler must consider the whole visible view. Copying any one current score unchanged would reproduce that subsystem's biases. The [plan](LIGHTING-SHADOWS-IMPLEMENTATION-PLAN.md#selection-policy) defines a view-level approximation and its limitations.

## Where the two-slot contract is embedded

| Area | Current contract | Required reach of a capacity change |
| --- | --- | --- |
| CPU storage | `mSpotShadow[2]`, current/target/fade arrays of two; combined matrices of six | Construction, initialization, release, drawable removal, assignment, bounds checks, render loops and uniform uploads |
| View IDs | `CAMERA_SPOT_SHADOW0/1` | Distinct view identity for retained per-view cull state; `NUM_CAMERAS` sizes caches in octree/object-cache classes |
| Shader names | Six comparison sampler enums/names and six raw PCSS enums/names | Registration order, type mapping, active-unit assignment, bind/unbind and fallback resources |
| Opaque visibility | One RGBA target: R celestial shadow, G AO, B projector 0, A projector 1 | Additional storage or changed evaluation order; map count alone cannot fix this |
| Opaque spot lighting | `proj_shadow_idx == 0 ? B : A` in both spotlight variants | Arbitrary valid source-to-result mapping, with no stale draw-to-draw binding |
| Shared receivers | `shadow_matrix[6]`, two-way spotlight dispatch, `pcss_inverse_matrix[6]` | Correct indexing, active/valid flags, per-map texel size, comparison/raw sampling |
| Forward alpha and OIT | Six receiver lights, each carrying shadow index/fade; lookup searches two global owners | Wider shadow indices without silently changing receiver-light or cookie limits |
| Fog | Six ordinary shadow matrices/raw samplers and a six-bit validity mask | Wider source mapping and resource validation, retaining four cookie/eight local-light limits until separately changed |
| Preview and diagnostics | Material preview clears six shadow channels; PCSS debug shows two projector fades | Safe preview overrides, generalized diagnostics, no ordinary scene shadows in previews |
| Settings and lifecycle | Shadow mode triggers shader/resource reload; resolution has existing resize behavior | Requested/effective capacity, persistence, presets, Cancel/Default, reload, allocation failure and restart |

Do not mechanically replace every `2`, `4`, `6` or `8`. `mShadowCamera[8]` is two sets of four directional debug cameras. Six forward local slots, three focused transmission views, four sun cascades and four fog cookies represent different contracts. Expanding `NUM_CAMERAS` also increases per-object/group bookkeeping; it is not free CPU storage.

## Shadow generation and receiver costs

### Resolution and memory

`allocateShadowBuffer()` currently allocates all four directional targets when shadows are enabled, even when fewer cascades are rendered. Directional dimensions follow output width/height and scale, rounded by `BlurHappySize()`. Projector maps are square: `R = floor(output_width * RenderShadowResolutionScale)`, with two equally sized maps. Allocation uses [GL_DEPTH_COMPONENT24](../indra/llrender/llrendertarget.cpp). The call from `allocateScreenBuffer()` does not check `allocateShadowBuffer()`'s boolean result; stronger resource handling is a prerequisite for a larger pool.

TAAU reduces the world color buffers but passes the pre-upscale output dimensions to shadow allocation. A lower TAAU world resolution therefore does not itself shrink these shadow maps. See [pipeline.cpp](../indra/newview/pipeline.cpp), lines 923–953 and 1135–1221.

The following is **capacity arithmetic**, assuming four bytes per D24 texel for planning. Actual driver storage, alignment and compression can differ. Values exclude sun maps, screen-space results, other render-target packs, transmission resources and allocation-transition overlap.

| Square side | One projector | Two | Four | Eight |
| --- | ---: | ---: | ---: | ---: |
| 512 | 1 MiB | 2 MiB | 4 MiB | 8 MiB |
| 1024 | 4 MiB | 8 MiB | 16 MiB | 32 MiB |
| 2048 | 16 MiB | 32 MiB | 64 MiB | 128 MiB |
| 4096 | 64 MiB | 128 MiB | 256 MiB | 512 MiB |
| 6880 | 180.57 MiB | 361.13 MiB | 722.27 MiB | 1444.53 MiB |

6880 is the example produced by a 3440-pixel output at scale 2.0. This explains why count and resolution must be budgeted separately. An array reduces texture bindings, not the texel storage required for the same layers and dimensions. A depth texture sampled through both comparison and raw sampler objects is still one image; it costs additional bindings, not a duplicate depth image.

### Sampling and opaque results

The shared [shadowUtil.glsl](../indra/newview/app_settings/shaders/class1/deferred/shadowUtil.glsl) supports hardware comparison filtering and PCSS. The PCSS path has raw-depth samplers for four directional and two projector maps, plus corresponding inverse matrices. [pcssUtil.glsl](../indra/newview/app_settings/shaders/class1/deferred/pcssUtil.glsl) performs blocker search and receiver-plane-aware filtering, with `textureGather` for GLSL 400+ and explicit texel fetches for older variants. Preserve its bias, high-altitude precision, edge and thin-receiver fixes during storage changes.

[sunLightF.glsl](../indra/newview/app_settings/shaders/class2/deferred/sunLightF.glsl) and [sunLightSSAOF.glsl](../indra/newview/app_settings/shaders/class2/deferred/sunLightSSAOF.glsl) resolve two projector visibilities over the opaque screen. [blurLightF.glsl](../indra/newview/app_settings/shaders/class1/deferred/blurLightF.glsl) filters the R/B/A shadow channels while preserving the AO channel as required. [spotLightF.glsl](../indra/newview/app_settings/shaders/class3/deferred/spotLightF.glsl) consumes B/A; [softenLightF.glsl](../indra/newview/app_settings/shaders/class3/deferred/softenLightF.glsl) consumes R/G.

For N projectors, the cost has several independent parts:

- N light-view culls, sorted lists, state changes, skinned/masked/blended submissions and map rasterization for maps updated that frame.
- Shadow evaluation and filtering over affected receivers. Repeating fullscreen resolves for every pair wastes work when beams occupy small screen regions.
- Per-fragment shadow work on transparent layers. Overdraw can make this much more expensive than the opaque resolve.
- Fog ray samples, projected textures, indirect lighting and independent skin/hair captures when enabled.
- Resource memory, texture-cache pressure, map clearing and changes in allocations/resolution.

An increased count need not multiply the whole frame time by the same factor. Conversely, a shader binding optimization does not remove N geometry renders.

### Texture-unit pressure and the earlier study

`loadBasicShaders()` enables alpha projectors at 24 fragment texture units and enables the PCSS-capable and hair-density variants at 32. PCSS being disabled at runtime does not necessarily remove raw samplers from a linked program. [llglslshader.cpp](../indra/llrender/llglslshader.cpp), around lines 552–593, assigns indexed material channels and tracks active channels. [llrender.h](../indra/llrender/llrender.h) also fixes `LL_NUM_TEXTURE_LAYERS` at 32. Checking the driver's maximum alone is insufficient: validate the complete linked program, actual assigned channel range and viewer binding capacity. The combined-stage texture limit is not the fragment-stage limit.

The [September study](FOUR-PROJECTOR-SHADOWS-PLAN.md) reported these linked **fragment-stage** counts on its earlier source:

| Historical variant | Two projectors | Four with comparison and raw samplers | Four using raw projector depth only |
| --- | ---: | ---: | ---: |
| PBR alpha | 31 | 35 | 31 |
| Indexed legacy alpha | 27 | 31 | 27 |
| Legacy material alpha | 30 | 34 | 30 |

It also reported 196,608 matching raw-PCF/hardware-PCF comparisons on one NVIDIA GPU. Those results support a four-light experiment, not today's complete sampler budget or cross-driver filtering equivalence. New hair and other shader work has landed since that audit. Its scratch probe was stored in `%TEMP%/boxxy-four-shadow-probe.py` and is absent at the recorded path now. P0 now provides a checked-in, repeatable program-level audit; use its current reports rather than extrapolating the historical counts.

The 2026-10-16 actual viewer audit found four PBR alpha variants (static/rigged, ordinary/Exact OIT) using all **32 distinct viewer units**, with 31 fragment sampler elements and one vertex sampler. Selected legacy material variants use 31 and ordinary legacy alpha variants 30. No sampler-budget error remains in the 273 exported programs, but adding separate projector samplers has no binding headroom in the fullest variants. All programs were freshly linked in this run; settings and remaining coverage are recorded in the [P0 report](../doc/performance/2026-10-16-lighting-p0-foundation.md).

The first export also exposed an existing `texture0`/`hair_guides` incompatible alias in both emboss bump variants. Their sampler names, setup and drawing now use the reserved `diffuseMap`/`bumpMap` mapper. This removes the hardcoded-unit contract while preserving the explicit deferred binding and texture-matrix behavior. The final report assigns diffuse/bump/hair to 0/1/2 and the displaced-channel production regression passes.

## Options for variable capacity

### Separate depth textures

The previous proposal extends to four ordinary depth images, replaces projector comparison samplers with manual raw-depth PCF in that variant, and adds a second RGBA visibility pair. It has a relatively small integration surface and preserves the current opaque filtering structure. Its disadvantages are growing per-light sampler use, hardcoded sampler dispatch, extra fullscreen resolves, and a manual-PCF cost when PCSS is off. It is a plausible four-light delivery path if a storage-array experiment fails; it is a poor endpoint for an open-ended count.

### Depth texture arrays

One 2D depth array can hold equal-sized projector layers, with a comparison binding and a raw binding independent of layer count. Array-layer coordinates avoid indexing an array of separate sampler uniforms. OpenGL 3.3 includes layered framebuffer attachments and sampler objects; GLSL 3.30 includes `sampler2DArrayShadow`. These are API capabilities, not proof of this viewer's integration or every driver's behavior. See the [OpenGL 3.3 core specification](https://registry.khronos.org/OpenGL/specs/gl/glspec33.core.pdf), sections 3.8 and 4.4.2, and the [GLSL 3.30 specification](https://registry.khronos.org/OpenGL/specs/gl/GLSLangSpec.3.30.pdf), sections 4.1.7 and 8.7.

The viewer loads `glFramebufferTextureLayer` and uses array-related infrastructure for cube-map probes, but [LLRenderTarget](../indra/llrender/llrendertarget.h) does not expose an ordinary layered depth allocation API, and [LLTexUnit](../indra/llrender/llrender.h) lacks a general 2D-array texture type. `LLGLSLShader::mapUniformTextureChannel()` at line 861 in [llglslshader.cpp](../indra/llrender/llglslshader.cpp) also omits `GL_SAMPLER_2D_ARRAY` and `GL_SAMPLER_2D_ARRAY_SHADOW` from its recognized sampler types. This route needs real resource, type-mapping and binding changes; it is not merely substituting a sampler declaration. Preserve target-stack, viewport, memory-accounting and GL context-loss behavior.

The fresh [hidden-context capability query](../output/lighting-research-2026-10-16/capabilities.json) reports 32 fragment texture units, a 32768 maximum texture side and 2048 array layers on this RTX 5090. That establishes API headroom for an experiment on this machine; it does not establish a successful layered allocation, a current complete-program sampler budget or a safe shipping count.

Equal-size layers are a good first experiment. Mixed resolutions later need separate resolution pools or an atlas. Each additional pool adds bindings and selection metadata; an unbounded number of pools would recreate the sampler problem. Changing allocated capacity must not reallocate textures every frame as eligibility fluctuates.

### Depth atlas

A 2D atlas can pack differently sized projector regions into a fixed texel budget and use a bounded number of sampler bindings. It needs rectangle ownership, placement stability, guard regions, per-light scale/bias, and filtering constrained to a tile. Broad PCSS search/filter kernels and hardware-PCF footprints must not read a neighbor's depth. Repacking can invalidate histories and cached maps. This is more allocator/filtering work than equal-size layers and should follow evidence that variable resolution is valuable.

### Opaque visibility is a separate decision

| Evaluation design | Advantages | Costs and correctness requirements |
| --- | --- | --- |
| More packed visibility pairs | Closest to current B/A layout and cleanup; easy reference implementation | O(N) result storage and pair resolves; track pairs across main/probe packs; avoid repeated sun/AO work |
| One visibility layer per projector | Clear identity and independent filtering; can store only visibility | O(N × screen area) memory; layered target and resolve management; decide precision |
| Reusable per-light scratch resolve/filter, then additive spotlight draw | Bounded screen-space storage; resolve can be bounded to the light | More pass transitions; scratch lifetime, filter halo, depth/normal reads and light draw ordering must be correct |
| Direct sampling in each spotlight shader | Removes extra visibility storage and resolves; clip to light influence | Existing deferred cleanup disappears unless replaced; noisy/soft shadows and derivative setup must be revalidated |

Depth arrays solve the depth binding problem. They do not by themselves choose one of these receiver designs. Compare the alternatives with identical shadow quality and inspect transparency separately, since transparent receivers already sample depth directly.

## Client control and cache dependencies

### Existing light data is sufficient for local allocation

`LLLightParams` carries color/intensity, radius, falloff and cutoff; `LLLightImageParams` carries the projected image and its parameter vector. Neither has a shadow-resolution field. The viewer already chooses map dimensions locally in `allocateShadowBuffer()`. Automatic quality needs no protocol extension: it uses these existing light parameters, the rendered object transform, camera/receiver coverage and local graphics limits. See [llprimitive.h](../indra/llprimitive/llprimitive.h), classes at 135 and 327, and the corresponding `pack()` functions in [llprimitive.cpp](../indra/llprimitive/llprimitive.cpp), 1729 and 2197.

Ownership, actual stored resolution, and whether depth needs rendering are separate decisions. Changing light intensity can change its selection priority without changing its geometric shadow map. Changing the desired quality can leave a lower-resolution map usable until its replacement is rendered. The [budget and cache design](LIGHTING-SHADOWS-IMPLEMENTATION-PLAN.md#p4-bound-resolution-and-update-cost) specifies these distinctions.

### Projector depth can survive camera movement

The projector block of `generateSunShadow()` constructs the capture from the light's rendered position/rotation, object scale, FOV and radius. Specifically, the projection origin includes `dist = (scale.y / 2) / tan(FOV / 2)`; near distance is `dist + 0.01`, far distance is `dist + radius * 1.5`, and aspect is `scale.x / scale.y`. These parameters define the existing content behavior and belong in the cache key. It is not sufficient to compare only a prim's server position or light radius. See [pipeline.cpp](../indra/newview/pipeline.cpp), 14193–14277.

The receiver matrix also incorporates the current eye view. Conceptually, using column vectors:

```text
eye_to_shadow = clip_to_texture * captured_projection * captured_light_view
             * inverse(current_eye_view)
```

Depth reuse preserves the capture matrices and recomputes this receiver transform and its PCSS inverse for each consuming view. The existing code already does the latter during cubemap updates without redrawing projector maps. Preserve its double-precision intermediate multiplication before uploading floats. An agent-origin shift initially invalidates all projector caches; reusing them through a rebase would require a separate tested coordinate conversion.

Camera movement still changes receiver coverage, requested resolution, LOD and some caster eligibility. The light-space projection being stable does **not** prove that all depth inputs stayed stable. `stateSort()` excludes the emitting drawable and consults hidden-selection/avatar visibility policies; the avatar pool additionally checks friends-only, slow-avatar, impostor and appearance state. Those rules also affect what was captured. See `stateSort(LLDrawable*, ...)` at 3559 and [LLDrawPoolAvatar::renderShadow](../indra/newview/lldrawpoolavatar.cpp) at 350.

### Existing dirty flags do not establish cache validity

The source has useful mutation entry points, but no verified all-caster shadow revision. `LLDrawable::mGeneration` increments in damped/undamped movement updates; it is not a generation for all geometry, material, pose and texture content. Spatial `GEOM_DIRTY`, `MESH_DIRTY` and `OBJECT_DIRTY` bits are transient and can be consumed by another render pass before a cache checks them. A clean group can therefore differ from the group that produced yesterday's depth.

| Depth input | Observed source path | Requirement for reuse |
| --- | --- | --- |
| Rendered transforms and linksets | [lldrawable.cpp](../indra/newview/lldrawable.cpp), `updateXform` 610, movement updates 810/846; [pipeline.cpp](../indra/newview/pipeline.cpp), `markMoved` 3203 | Track actual interpolated transforms, parent/bridge motion and both old/new caster bounds. A one-time move-queue insertion misses later interpolation frames. |
| New, removed or relocated casters | [llspatialpartition.cpp](../indra/newview/llspatialpartition.cpp), `updateInGroup` 224, insertion/removal/destruction 774–813, partition `put/remove/move` 929–1020; pipeline `unlinkDrawable` 2114 | Find objects entering an otherwise cached light volume; invalidate the old affected volume on removal. Motion inside the same octree group matters too. |
| Mesh content, LOD and pending rebuilds | Pipeline `markRebuild`, `markMeshDirty`, `updateDrawableGeom`, `postSort`; [llvovolume.cpp](../indra/newview/llvovolume.cpp), `updateLOD` 1785 and `updateGeometry` 2243 | Record depth-input revisions across completed rebuilds and treat relevant pending work conservatively. A stable vertex-buffer pointer does not imply unchanged vertices. |
| Alpha mode, cutoff, opacity, UVs and sidedness | Volume texture/material setters around 2430–2695; [llface.cpp](../indra/newview/llface.cpp), `dirtyTexture` 313; ordinary shadow shaders | Invalidate when a material change affects coverage or facing. Start conservatively; narrow color-only invalidation only after auditing the actual depth shader inputs. |
| Streamed alpha texture content | [llviewertexture.cpp](../indra/newview/llviewertexture.cpp), `addToCreateTexture` 1399, `postCreateTexture` 1574 and `scheduleCreateTexture`; [llimagegl.cpp](../indra/llrender/llimagegl.cpp), `syncToMainThread` 1735 | Texture UUID alone is insufficient. Component-count changes dirty faces explicitly, but ordinary same-format mip/content replacement needs a publication revision too. Publish invalidation on the rendering/main thread when new contents become usable. |
| Animated texture coordinates and media | `LLVOVolume::animateTextures` 679; [llviewermedia.cpp](../indra/newview/llviewermedia.cpp), subimage upload around 3097 | After initial setup, animation updates the face texture matrix without requiring a rebuild each step. Media can update an existing texture in place. Relevant alpha casters need continuous refresh or complete content tracking. |
| Rigged avatars, animesh, flexible objects and hair | Avatar shadow pool; [gltf/asset.cpp](../indra/newview/gltf/asset.cpp), `Asset::update` 457; [llhairmesh.cpp](../indra/newview/llhairmesh.cpp), `update` 777 and `updateGuides` 912 | Treat unproven deformation paths as dynamic. A stationary root is insufficient. Ordinary depth vertex shaders also call hair deformation helpers. |
| Direct glTF assets | [gltfscenemanager.cpp](../indra/newview/gltfscenemanager.cpp), `update` 484 and material/texture binding around 898 | Include its transforms, palettes, local reloads and base-color alpha; an LLFace-only texture dependency scheme does not cover this path. |
| Terrain and vegetation | [llvosurfacepatch.cpp](../indra/newview/llvosurfacepatch.cpp), `dirtyGeom` 781; [llvotree.cpp](../indra/newview/llvotree.cpp), `idleUpdate` 345; [llvograss.cpp](../indra/newview/llvograss.cpp), LOD/geometry paths | Include terrain edits, geometry/LOD changes and animated vegetation where rendered. Caster validation must cover draw pools as well as volume batches. |
| Render policy and global resources | Shadow render mask 12787, avatar/attachment visibility, pipeline `shiftObjects` 3268, `destroyGL` 764, allocation/release, shader reload | Use an explicit policy/resource epoch; clear validity on origin changes, world replacement, incompatible shader changes and storage recreation. |

The first safe reuse experiment should keep current cull/sort/preparation and skip only depth clear/submission/rasterization for a proven unchanged prepared view. This retains membership discovery and existing preparation side effects. Skipping the entire light-view traversal is a later optimization requiring conservative spatial invalidation, including entrants that were absent from the last caster list. The implementation plan distinguishes these two cache stages.

### The frame is not frozen at shadow generation

The main display updates geometry and GL resources before shadows, updates hair immediately before them, and then performs another image update and the main `stateSort()` afterward. Moreover, shadow `stateSort()` itself can rebuild mesh data, while `postSort()` rebuilds geometry/priority groups. See [llviewerdisplay.cpp](../indra/newview/llviewerdisplay.cpp), 764–905, and [pipeline.cpp](../indra/newview/pipeline.cpp), 3404–3540 and 3861–4008.

A cache cannot clear all dirty reasons at the end of the frame and assume they were captured. It needs a serial for the inputs actually submitted, must retain later mutations, and must check validity before publishing the frame's receiver bindings. Otherwise a texture or LOD update after depth rendering can leave an incorrect map reusable indefinitely. First-frame capture, late changes and mutations caused by preparing another shadow view are explicit acceptance cases in P4.

Skipping `renderShadow()` also skips bookkeeping such as group visibility marking and lazy rebuilds. The initial cache retains those preparation steps; eliminating them requires proving that LOD, streaming, lifetime and offscreen-caster maintenance still occur appropriately elsewhere. Do not keep raw `LLDrawInfo*` or a prepared cull result across frames as a substitute for that proof.

### Depth caching leaves receiver work

Only the light-space depth image is a reusable cache in this proposal. Opaque B/A visibility, cleanup, transparent shadow samples and fog evaluation depend on the current view/receivers and must still be evaluated. A moving receiver need not invalidate depth unless it also casts into that map, but it does require current shadow lookup. Sun/moon cascades and focused skin/hair maps retain their existing update behavior.

The existing capture collector polls `GL_QUERY_RESULT_AVAILABLE` before reading timestamp results in [llviewerautomation.cpp](../indra/newview/llviewerautomation.cpp), 149–180. This is a useful nonblocking timing pattern, not an existing always-on budget controller. Generation, receiver evaluation and cache validation need separate diagnostics. CPU/GPU durations overlap, and a submitted map draw cannot be interrupted to enforce an exact millisecond limit.

Automatic resolution and caching also interact: a replacement resolution requires new rasterization and can destroy a cache hit. Unity HDRP documents automatic shadow resizing but explicitly excludes cached maps from that mode; its cache support alone does not establish that a combined adaptive policy is free. Our proposed combination needs stable tiers, hysteresis and measured replacement cost. See [Unity HDRP resolution and caching](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/Shadows-in-HDRP.html).

## Better lighting beyond the projector count

### Consistent light eligibility and receiver coverage

The deferred list, receiver-based alpha list, fog list and focused transmission lists have different selection policies. More shadow slots can still leave a visible material boundary if one side receives a light the other omits. Preserve the six-light receiver selector as the existing baseline, then measure the scenes where it fails. Share immutable light identity, transform, color and radius data where useful while keeping each subsystem's receiver query and budget explicit.

Projected images are another independent binding limit: array-backed depth does not remove the six alpha-cookie textures or four fog-cookie textures. A many-light receiver design needs a cookie-storage solution, including streamed/missing textures, aspect ratio, focus/mips, color space and updates. Do not silently convert an overflow projector to an omnidirectional source; fog already avoids that error.

### Clustered lighting

Clustered lighting divides the view into 3D cells and assigns lights to the cells they affect. It can reduce irrelevant fragment lighting work and unify light lists used by opaque, transparent and volumetric receivers. The original [Clustered Deferred and Forward Shading paper](https://research.chalmers.se/publication/161725) explains the advantage over 2D tiling at depth discontinuities. [Filament's implementation notes](https://google.github.io/filament/main/filament.html) describe both CPU and compute assignment and texture-backed lists as an alternative to SSBOs.

For this viewer, the strongest possible benefit is better transparency/fog light coverage and fewer repeated local-light draws. It does not make shadow-map generation free. A hybrid implementation can preserve the G-buffer, material models and post-processing. CPU assignment is a compatibility candidate, not an assumed speedup on an already CPU-limited viewer. Compute/SSBO use needs a capability path, and a depth range derived only from opaque pixels cannot safely cull lights for glass or fog. Overflow must be bounded and reported.

### Stable quality and lower update cost

Treat shadow selection, resolution allocation and update scheduling as three decisions. Stable owners prevent popping; a texel budget bounds memory; an update budget bounds work only if old data remains valid or its approximation is explicitly controlled.

Stationary projector depth is a more promising cache candidate than camera-fitted directional cascades. Even then, light movement/FOV/radius, caster transforms, animation, mesh LOD, alpha texture streaming/animation, material cutoffs, visibility policy and hair deformation can invalidate it. Keep capture transforms with cached data; never attach an old map to new projection metadata. [Epic's shadow-cache documentation](https://dev.epicgames.com/documentation/en-us/unreal-engine/virtual-shadow-maps-in-unreal-engine#caching) identifies light, geometry and deformation changes as major invalidators. Applying that principle here requires viewer-specific invalidation coverage.

Splitting static and dynamic caster depths can help only if the combined depth is available before blocker search and filtering. Taking the minimum of two already-filtered visibility values does not generally reproduce filtering the combined nearest-depth map. Test a conservative whole-map cache first. Skin entry/exit IDs and hair density remain separate correctness problems.

Directional cascade stabilization, tighter conservative light-volume culling, per-light filter quality, and cheaper submission are additional candidates. The existing high-altitude precision and PCSS fixes must survive. Camera-occluded casters and thin alpha geometry remain important stress cases.

### Ambient, indirect and material appearance

More ordinary shadows primarily improve direct projector occlusion. They do not remove excessive ambient/probe illumination, unshadowed point light, fullbright/emissive response, or screen-space indirect-light limitations. The viewer already has PBR/legacy lighting, reflection probes and mirrors, GTAO, SSGI, skin diffusion/transmission, hair response, fog, water transport, exposure and tone mapping. Evaluate direct light, indirect light, emission and exposure separately in a controlled neutral scene before adding another effect.

Keep authored Second Life radius/falloff/intensity and Classic/modern behavior intact during the capacity work. Replacing existing attenuation with a new physically based law would change established content and require a separate compatibility design. Focus on agreement of linear color, projector clipping/ambiance, direct shadow visibility and receiver behavior first. Ambient occlusion and optional screen-space contact shadows can complement direct shadows, but cannot replace offscreen occluders or complete local-light visibility.

Ordinary blended shadow casting is also approximate. For example, [pbrShadowAlphaBlendF.glsl](../indra/newview/app_settings/shaders/class1/deferred/pbrShadowAlphaBlendF.glsl) rejects very low alpha and uses a stipple for intermediate alpha. Exact OIT improves transparent color composition; it does not turn an ordinary single-depth shadow map into colored multilayer transmission. The focused hair density maps address a narrower subject-specific case.

### Larger optional branches

Point-light shadows require omnidirectional coverage, conventionally six cube faces per source, plus receiver distance/depth conventions and filtering across faces. They need their own render-view/texel budget; “eight shadow lights” would otherwise conceal a large difference between eight projectors and eight point lights.

Area lights, colored transmissive shadows, virtual shadow maps and ray-traced shadows are separate projects. Virtual maps need page residency and reliable invalidation; ray tracing would need a supported backend and dynamic scene acceleration structures. Neither is justified as the first dependency for removing a two-projector restriction.

## Performance evidence and its limits

The [2026-10-16 projector baseline](../doc/performance/2026-10-16-lighting-projector-baseline.md) uses the unchanged P0 Release build on an RTX 5090. Three interleaved pairs per comparison, each with 300 warmup and 600 measured frames, keep fixed Midday, camera, 3440 × 1369 viewport and 2580 × 987 world rendering. These initial runs are shorter than the plan's 1,200-sample release protocol.

- Full versus sun-only mode adds **0.544–0.713 ms** to the GPU frame interval for the existing two-projector feature, including generation and receiver changes. Shared PCSS on versus off adds **0.860–0.903 ms**, while both maps continue rendering. Neither result is a per-additional-light cost.
- Viewer frame intervals remain approximately **8.475 ms** despite those GPU differences. VSync and viewer caps are off; the bottleneck/pacing cause is unmeasured, and no FPS gain is established. Inclusive GPU scopes cannot be added.
- Three candidates compete for two **3440²** maps, a **90.28 MiB** D24 planning estimate excluding other resources. Owners remain stable at the fixed camera. Side poses can select the third candidate while retaining the other light's physical slot; those historical samples begin after fades settle. The follow-up later records the transitions and validates their numeric recurrence; broader perceptual quality remains unmeasured.
- Mode-off/re-enable smoke confirms ownership is not validity. The maximum-length capture returns all 2,000 frames and 4,000 projector renders with bounded detail/truncation reporting. Cached-program assignments pass for the active configuration.

The scene includes an animated avatar and ordinary receivers; it does not establish complete material, auxiliary-view, lifecycle or device coverage, nor cache savings. Original camera, graphics and Shared Environment were restored afterward.

An earlier implementation comparison is [ordinary shadow submission on 2026-10-15](../doc/performance/2026-10-15-ordinary-shadow-submission.md). Three warmed captures per build, matching Midday/camera/settings, measured shadow submission means of **1.030 → 0.858 ms** and frame interval **6.314 → 6.044 ms** after skipping inactive hair setup. The same report found different vertex buffers in 192 of 195 simple static entries in one far cascade and rejected an experimental multi-bind path. A general multi-draw rewrite needs actual compatible geometry/data, not just fewer-looking API calls.

Those measurements were on an RTX 5090 in one beach scene with PCSS, skin/hair shading and fog disabled. Active projector-heavy scenes were explicitly still outstanding. They establish neither the marginal cost of a third projector nor an eight-light performance budget.

The [October 11 crowd investigation](../doc/performance/shadow-cpu-2026-10-11.md) found much larger inclusive shadow costs and a smaller culling component. Geometry rebuilds and driver waits can occur inside those scopes. Its camera/environment differed from later captures, so it cannot be compared numerically as an optimization baseline. [Shadows-off captures](../doc/performance/bottleneck-shadows-off-2026-10-11.md) also showed substantial independent skin/hair and other rendering work.

The initial research audit itself did not take live performance captures; the later prepared-scene session above supplies that evidence. The [2026-10-16 validation record](../doc/performance/2026-10-16-lighting-research-validation.md) records current-source tests: description/slot behavior and the native alpha selector passed; 752 PCSS GPU cases and the alpha/projector lighting cases passed. That historical run found missing hair helpers in the cleanup fixture. The P0 repair now passes its 16 cases; see the [P0 validation report](../doc/performance/2026-10-16-lighting-p0-foundation.md). Those fixtures do not validate a larger shadow count. The P0 live exports validate linked-program assignments, including cached restoration in the prepared-scene configuration. Draw-time resources, untested permutations and broader controlled-scene performance remain open.

## Prepared-scene follow-up evidence

The [probe/fade report](../doc/performance/2026-10-16-lighting-p0-probes.md) closes the original observation gap and records longer matched comparisons. In its configuration, the current two-projector feature adds **0.4075–0.4234 ms** GPU elapsed time and shared PCSS **0.6439–0.6540 ms**. These are same-build feature costs; settings differ from the earlier baseline, and the later one-line UI depth-state repair has its own binary identity and smoke/debug evidence. Do not interpret the numbers as per-added-light cost or a performance improvement.

Available checks cover mode/resource release and resize, actual camera handoffs, cancellation, alpha/OIT configuration, probe level, SSS/hair toggles, visible ground fog, shader reload and maximum capture retrieval. Hair has no active mesh in the scene, and fog shadow differences are subtle. A sky-only view confirms the existing empty directional-point-cloud exit skips main projector generation while auxiliary work continues; it does not establish volume-only correctness. Local-light count zero demonstrably retains unnecessary projector work, now a P1 prerequisite. The report and review log distinguish tested behavior from the remaining scene/device matrix.

## Source map for implementation

Line numbers refer to the original audit before P0; use the named symbols after edits.

| Source | Entry points and contracts |
| --- | --- |
| [pipeline.h](../indra/newview/pipeline.h) | `RenderTargetPack` 747; projector targets 775; combined matrices/slots 915–924; `Light::compare` 997 |
| [pipeline.cpp](../indra/newview/pipeline.cpp) | Allocation 953/1135; release 1546; drawable cleanup 2154; nearby selection 5917; shadow bindings 9202/9233; fast/normal receiver bindings 9301/9323; opaque resolve/filter 9720; nominations 9933/11673; fog 11542; alpha candidates 11756 and shadow mapping 12068; `renderShadow` 12320; target access 12754; skin/hair scoring 12890; generation 13566 and handoff 14118 |
| [llviewerdisplay.cpp](../indra/newview/llviewerdisplay.cpp) | Main generation order 826; deferred lighting 1055; cube snapshot generation 1227 |
| [llvovolume.cpp](../indra/newview/llvovolume.cpp) | `updateSpotLightPriority` 3456; description exclusion 3483; light/projector parameters |
| [llprimitive.h](../indra/llprimitive/llprimitive.h), [llprimitive.cpp](../indra/llprimitive/llprimitive.cpp) | Existing network light/image fields and serialization; no shadow-resolution extension needed |
| [lldrawable.cpp](../indra/newview/lldrawable.cpp), [llspatialpartition.cpp](../indra/newview/llspatialpartition.cpp) | Actual transform updates, membership/bounds, transient dirty state and geometry publication for cache validation |
| [llviewertexture.cpp](../indra/newview/llviewertexture.cpp), [llface.cpp](../indra/newview/llface.cpp), [llimagegl.cpp](../indra/llrender/llimagegl.cpp), [llviewermedia.cpp](../indra/newview/llviewermedia.cpp) | Alpha-content publication, reverse face references, threaded uploads and in-place media updates |
| [gltf/asset.cpp](../indra/newview/gltf/asset.cpp), [gltfscenemanager.cpp](../indra/newview/gltfscenemanager.cpp), [llhairmesh.cpp](../indra/newview/llhairmesh.cpp), [lldrawpoolavatar.cpp](../indra/newview/lldrawpoolavatar.cpp) | Deformation and independent texture/material paths; dynamic-cache bypass and caster policy |
| [llviewercamera.h](../indra/newview/llviewercamera.h), [llvieweroctree.h](../indra/newview/llvieweroctree.h), [llvocache.h](../indra/newview/llvocache.h) | Camera enums and per-camera visibility/occlusion/cache arrays |
| [llshadermgr.h](../indra/llrender/llshadermgr.h), [llshadermgr.cpp](../indra/llrender/llshadermgr.cpp), [llglslshader.cpp](../indra/llrender/llglslshader.cpp) | Reserved uniforms, raw/comparison sampler order, indexed channels, type mapping, shader hashing/binding |
| [llviewershadermgr.cpp](../indra/newview/llviewershadermgr.cpp) | Global feature defines 1175; shader variants; fog sampler validation 3649; source/define cache identity |
| [llrender.h](../indra/llrender/llrender.h), [llrender.cpp](../indra/llrender/llrender.cpp), [llrendertarget.h](../indra/llrender/llrendertarget.h), [llrendertarget.cpp](../indra/llrender/llrendertarget.cpp) | Texture target types, binding caches, allocation and target-stack ownership |
| [llgltfmaterialpreviewmgr.cpp](../indra/newview/llgltfmaterialpreviewmgr.cpp) | Preview shadow override around 390 |
| [projectorUtil.glsl](../indra/newview/app_settings/shaders/class1/deferred/projectorUtil.glsl), [shadowUtil.glsl](../indra/newview/app_settings/shaders/class1/deferred/shadowUtil.glsl), [pcssUtil.glsl](../indra/newview/app_settings/shaders/class1/deferred/pcssUtil.glsl) | Shared projection, index/fade forwarding, depth sampling and filter math |
| [sunLightF.glsl](../indra/newview/app_settings/shaders/class2/deferred/sunLightF.glsl), [sunLightSSAOF.glsl](../indra/newview/app_settings/shaders/class2/deferred/sunLightSSAOF.glsl), [blurLightF.glsl](../indra/newview/app_settings/shaders/class1/deferred/blurLightF.glsl), [spotLightF.glsl](../indra/newview/app_settings/shaders/class3/deferred/spotLightF.glsl) | Opaque visibility layout, cleanup, volume/fullscreen consumption |
| [volumeFogLightF.glsl](../indra/newview/app_settings/shaders/class1/deferred/volumeFogLightF.glsl), [pcssDebugF.glsl](../indra/newview/app_settings/shaders/class1/deferred/pcssDebugF.glsl) | Fog matrix/raw-depth dispatch and projector debug visualization |
| [llviewercontrol.cpp](../indra/newview/llviewercontrol.cpp), [llfloaterpreference.cpp](../indra/newview/llfloaterpreference.cpp), [graphics panel](../indra/newview/skins/default/xui/en/panel_preferences_graphics1.xml) | Change callbacks, dependency enablement, Default/Cancel/presets, Shadows section around XML 1011 |
| [llviewerautomation.cpp](../indra/newview/llviewerautomation.cpp), [MCP server](../scripts/viewer_mcp/server.py), [capture documentation](../doc/viewer-mcp.md) | Build/settings/sky metadata, capture semantics, future per-light diagnostics |

## Maintenance

Update the audit date and baseline when the relevant renderer changes. Record newly verified behavior here and move completed implementation tasks in the companion plan only when their acceptance checks have evidence. Keep performance results in dated `doc/performance/` reports with raw artifacts, and link them here without turning scene-specific results into general promises.

### Receiver union and post-sort shadow scheduling (2026-10-17, validated checkpoint; uncommitted)

The next P1 checkpoint now extracts shared ordinary-alpha and standalone glTF receiver bounds (including joint bounds, weight roundoff and invalid-bound fallback). Fog binding consumes a shared admission query: nearby cap-before-filter, volume/ground intersection, finite inputs, deterministic score/UUID order, eight-light/four-cookie limits and valid projector range. Demand no longer depends on existing shadow ownership.

Main receiver preparation follows texture/material publication and main sorting. Its conservative diagnostic union includes opaque, lit alpha, lit standalone glTF variants and active lit fog. Unknown hardware-light fallback demand is explicit; actual alpha/fog bindings count misses. This is **not yet authoritative residency policy**: palette failures and water/pass filtering can make ordinary-alpha preparation conservative, invalid bounds/disabled receiver lighting need a shared hardware baseline query, and fog resource success must be reconciled. Do not retire owners based on this incomplete diagnostic union.

Main directional/projector/SSS/hair capture now runs after receiver preparation. Face pools own saved draw orders, remove deleted faces from the saved order, and restore newly created pools to empty main orders; the main cull reference, camera ID, matrices/viewport and color mask are restored without a second main sort. Directional fitting has an independent early-return scope; empty opaque point clouds clear directional depths and no longer suppress projector capture. Previous-frame nomination and velocity-dependent fades remain unchanged for staged comparison.

Validation underway: native production-extraction tests pass for bounds/fallback/skin validation, fog caps/cookies/filters/UUID order, face removal/new-pool restoration and scheduling order. Existing source-admission, eligibility/content-validity and capture-serializer tests pass. Release compilation and live rendering checks subsequently passed as recorded below. Broader terrain/tree/avatar/glTF acceptance remains open.

Validation completed for this checkpoint: both Release builds, native production receiver/admission/eligibility/serializer checks, alpha/projector GPU checks, and 13 GL-debug captures / 2,340 measured frames passed in the prepared scene. All frames had zero admission misses, main/probe snapshot equality, unique owners and current-frame sampleable content. Cap one produced one opaque source but two union sources; cap two produced three union sources. All 90 empty-directional replay frames rendered projector depth. Twenty ordinary-alpha records and zero standalone glTF records mean glTF live acceptance remains open. Shader audit: 273 programs, zero errors, six known warnings; saved failure log empty. See [receiver/scheduling report](../doc/performance/2026-10-17-lighting-p1-receivers.md).

Next: share hardware-light fallback admission (invalid bounds/disabled receiver selection), reconcile conservative alpha submission gates and fog allocation success, and validate standalone glTF plus terrain/tree/dynamic face-pool scenes. Only then make the union authoritative and replace previous-frame nomination; time-only fades and full benefit/hysteresis acceptance remain open. Do not interpret zero misses in this scene as proof of completeness elsewhere. The direct glTF asset transform now feeds both preparation and submission.

### Hardware fallback and receiver gate closure (2026-10-17, in progress)

Hardware fallback now uses one read-only `collectHardwareLights()` query for preparation and `setupHWLights()`. It applies successful-admission limits clamped to six (previously a positive local cap only enabled all six slots), nearby order, source/attachment/avatar validity, finite inputs, and the existing faded linear color/radius. Invalid alpha bounds and disabled receiver selection admit this shared fallback only when a lit receiver is encountered. Actual fallback bindings are checked against the prepared union, including standalone glTF with receiver selection disabled; `hardware_receiver_count` distinguishes these cases.

Nearby fades advance once at main-frame source preparation, before nearby retirement/ranking, with bounded elapsed time. Binding and auxiliary views no longer advance them. This intentionally fixes view-count-dependent fading and ensures lights outside the first six can finish fading/retire. Native production tests cover 30/60/144 Hz, repeated read-only queries, caps 0/1/2/6, filtered-source backfill and invalid inputs. This changes legacy hardware-light fade timing; it does not change projector owner fades yet.

Ordinary alpha preparation and submission now share water-pass filtering, CPU palette readiness, and cached draw/avatar selection. Fog media/resource preparation is shared before admission/rendering; failed allocation is unpublished for that frame, resource release invalidates the stamp, and tiled snapshots do not publish a reusable main-view stamp. This closes the previous hardware/alpha/fog query divergences without inferring empty demand from an unavailable fallback.

Validation: hardware/fog/water native checks, all eight standalone glTF traversal combinations (rigged/unrigged, single/double sided, multi/single UV), cached alpha selection and palette readiness fixtures pass. Existing admission/eligibility/serializer tests pass. The first Release compile exposed constness in cached draw/palette access; corrected and 708 affected target objects/PCH discarded per AGENTS.md before a clean Release rebuild. Projector-scene live validation passed; broad scene coverage remains blocked as recorded below. Shadow selection remains on its existing nomination path until the remaining evidence is collected.

Validation update: clean Release and native/GPU checks passed. Eleven fixed-Midday GL-debug captures / 1,980 frames had zero admission misses/unknowns, unchanged main/probe snapshots and valid sampleable content. Hardware fallback caps and fog release/reallocation passed. However, a subsequent camera-only ground inspection hit a watchdog hang in `Pipeline:RenderGeomDeferred`; its cause is unresolved and broader acceptance is blocked. No standalone glTF live coverage was obtained. Keep union nomination disabled until the hang and terrain/tree/dynamic-face-pool/glTF gates are resolved. See [hardware validation report](../doc/performance/2026-10-17-lighting-p1-hardware.md).

### Skybox teleport crash — 2026-10-17

User reports a crash after teleporting to the skybox. Windows Application Error at 17:03:42 local records access violation 0xc0000005 in the lighting Release executable, RVA 0x186695b. Local DbgHelp/PDB resolution identifies `LLVertexBuffer::setBuffer + 0x2b`. Executable SHA256 still matches the hardware-validation build (a6e45125ee010901b9e70c2fe8d7e378669989ccf521ae9926c696c0b1962d09). Preserved evidence: `output/lighting-teleport-crash-2026-10-17/windows-events.txt` and `session/static_debug_info.log`.

The new session contains static metadata but no saved runtime log/minidump; the top-level SecondLife.log is stale from the earlier watchdog session. The faulting function alone does not identify the caller, invalid object, or relationship to that watchdog hang. Do not add a blanket null-return in buffer binding or claim a root cause from this evidence. Next obtain the teleport crash stack under a debugger/dump capture, inspect the calling draw path and post-sort geometry/buffer lifetime, then repair the owning contract and add a regression check. Receiver-union switchover remains blocked. No source changes or independent review in this triage.

### Teleport crash repair underway — 2026-10-17

Same-region 3000 m→1500 m teleport closed immediately (user confirmation). Reproduced the exact RVA 0x186695b during remembered login/scene loading with a temporary Windows debugger helper. Registers show RCX=0 and a read at address 0xb0. The direct return address resolves to LLRenderPass::pushBatchRange; following stack addresses resolve to pushBatches, LLDrawPoolSimple::renderDeferred, LLPipeline::renderGeomDeferred and display. This is ordinary deferred submission, not a driver exception. Raw evidence and symbolized stack scan: output/lighting-teleport-fix-2026-10-17/exception.json and stack-symbols.txt. The stack scan is not a full unwind; the direct caller is confirmed by the setBuffer prologue/return-slot offset. Installed LLDB crashed internally; that separate attempt is not viewer regression evidence.

Root contract: LLCullResult stores borrowed LLDrawInfo pointers from spatial-group draw maps. The new post-sort shadow/SSS/hair passes can rebuild and clear those owning maps before the main view consumes its borrowed records. Face-pool saved orders did not protect batch records or their owned vertex buffers.

Repair: retain the prepared main view's draw records with existing LLPointer references across intervening views and main submission, releasing them at render-scope exit. No null-return in setBuffer, no second state sort, and no copying geometry. Scoped retention was chosen over making all persistent cull arrays owning, which would retain inactive shadow/impostor geometry until reuse and complicate GL shutdown. Geometry policy/selection remain unchanged. References preserve batch and buffer lifetime; this is not a cross-frame content cache.

Production-extraction regression uses the real LLPointer implementation: group draw-map replacement, duplicate pass entries, inactive capacity and release of both draw records and buffers pass. Receiver, hardware/fog and local-admission tests pass. Release/live validation pending. The older ground watchdog remains a separate open gate until reproduction shows whether this repair resolves it.

Teleport repair validation complete (2026-10-17, uncommitted): Release SHA256 249accbf344c38dea2b1092fe2c5d131d5e16949ab063bdf8441c575b893cc62 builds; new production/LLPointer lifetime regression and connected admission/validity/serializer tests pass. The formerly crashing login succeeds. Seven fixed-Midday captures / 1,680 frames across lower skybox, 3000 m platform and the previously failing ground camera pass without exceptions, admission misses/unknowns or main/probe/content-validity failures. The user repeated the actual teleport and confirmed no crashes. Settings/camera/Shared Environment restored, monitor detached, repaired viewer left running. [Repair report](../doc/performance/2026-10-17-lighting-teleport-crash-fix.md). The old ground hang no longer reproduced twice, but its root cause is not independently proven without a watchdog stack. Receiver-union switchover and broader scene/quality/performance gates remain separate; no further lighting-plan implementation in this checkpoint.

### Receiver-union selection checkpoint (2026-10-17, in progress)

The user waived dedicated standalone glTF and original Linden-tree live coverage for this stage, reporting correct ordinary/PBR rendering in the skybox. These paths remain live-unverified, not passed; existing native fixtures remain relevant. The repaired viewer passed the user teleport retest. Current-frame receiver preparation now nominates before shadow generation; shader binding no longer nominates or clears targets. Deduplicated admitted sources use the existing projected-area score, with finite-positive validation and UUID tie-breaking. Owners losing all current receiver demand release immediately; still-admitted ranking losers retain the existing handoff fade. Two-slot capacity, current content validity and auxiliary/snapshot isolation remain. Full benefit scoring, hysteresis and time-only projector fades follow separately. Native checks, Release build and eight fixed-Midday captures / 1,920 frames passed; see the union report.

Union checkpoint restoration: all 152 graphics settings matched, original camera restored/unlocked, and user confirmed restoring Shared Environment. Lighting viewer remains connected in the GL-debug test session; desktop control remains untouched after the user stop.

### MCP environment prerequisite (2026-10-17, in progress)

By user direction, scoring/retention/time-only fades are deferred until after a Codex restart. First add viewer MCP environment inspection and local preset/shared/original restoration, eliminating desktop input for Midday. The implementation retains the original local environment instance/selection, detaches it before changes, guards asynchronous loads with request generations, and blocks capture mutation races. Production lifecycle fixtures, 19 MCP tests, capture regressions, Release and MCP-only live validation pass. Midday start/end metadata, all presets, active-capture rejection and both restoration paths were verified; 152 settings unchanged. See [environment report](../doc/performance/2026-10-17-lighting-mcp-environment.md). Ready for Codex restart using the lighting worktree MCP configuration, then resume scoring/retention/time-only fades. Separate reviewer stays paused. No selection/fade changes in this prerequisite.

### P1 retention and time-based fade checkpoint (2026-10-17, in progress)

This bounded slice establishes stable transitions before the plan's staged receiver-benefit score comparison. The default score remains projected area. Resident owners receive a 1.25 ranking multiplier; sub-one-pixel raw priorities are excluded before the multiplier; ties remain UUID-deterministic. Retained lights stay in their physical slots. Still-admitted ranking losers fade out, replacements start at zero, and sampling still requires current owner/frame/resource depth. Source invalidity and complete demand loss release immediately.

Projector fades now advance by elapsed seconds (one unit per second), clamped to 100 ms per main frame. Invalid/negative intervals advance zero. A frame stamp excludes repeated main submissions and snapshots; probes remain read-only. Camera velocity is no longer read. Native production checks pass marginal/material challenger thresholds, fixed slots, duplicate submissions, 30/60/144 Hz fade-in/out/replacement, invalid intervals, snapshot/probe isolation and existing eligibility/content validity. Release and eleven fixed-Midday GL-debug captures / 3,600 frames pass, including 6,620 fade recurrence checks. First 60-limit forward replay: one new owner, 59 intermediate fade frames; later replays retain owners. Native tests cover full 30/60/144 Hz fade-in/out/replacement. All 152 graphics values, camera and Shared Environment restored via MCP. See the [retention report](../doc/performance/2026-10-17-lighting-p1-retention.md). Reviewer remains paused; self-review only. Receiver-benefit scoring is deliberately not enabled without the plan's diagnostic comparison.

### P1 receiver-benefit comparison (2026-10-17, in progress)

Capture-only benefit evidence now follows actual opaque/alpha/glTF/hardware/fog admission, without changing default ranking or texture streaming priority. A native estimator intersects radial/coarse receiver AABBs, conservatively rejects projector planes, clips to the view, and treats near-plane/camera-inside boxes conservatively. It compares bounded peak RGB with Rec.709 luminance using linear light color and shared existing SL attenuation. Unknown opaque/ground-fog bounds remain explicit fallbacks. No guessed depth/occlusion or cookie reads. Evidence has independent per-frame/capture limits and omission counts; offline comparison rejects incomplete frames, uses max contribution to avoid duplicated-draw inflation, and exposes fallback dependence. Max aggregation can underestimate disjoint receivers; coarse boxes can overestimate actual lit surfaces. This is comparison evidence, not a new default.

Native estimator, brightness/color comparison, truncation/duplicate/fallback checks, alpha-selector brute-force regression, admission/hardware and existing shadow/capture suites pass. Release and MCP-only live validation complete: twelve fixed-Midday GL-debug captures / 660 frames, all complete, no admission/selection/content-validity errors and 1,158 passing fade recurrence checks. Actual paths observed: opaque, alpha, hardware, ground fog and volume fog; standalone glTF remains live-unverified. Peak/luminance change selected sets in 391/549 frames and disagree in 159. Fallbacks affect peak selection in 570 frames; near-plane/full-radius bounds dominate much of the estimate. This does not establish better visual choices. Decision: retain current default, improve receiver evidence before enabling benefit scoring. All 152 graphics values, camera and original Shared Environment restored through MCP. [Report](../doc/performance/2026-10-17-lighting-p1-benefit.md). Reviewer remains paused (self-review). Governing architecture directive: if fallbacks dominate, repair receiver evidence rather than tuning a misleading score into production.


### P1 opaque/fog coverage and near-plane refinement (2026-10-17, in progress)

Diagnostic evidence now consumes prepared opaque batch bounds, live avatar animation bounds and lit standalone glTF receivers. Existing alpha bounds/visitor contracts were generalized; nonrigged volume batches populate agent-space bounds. Main-view draw lifetime protection remains. Terrain/tree face-pool geometry, missing bounds and storage overflow remain explicit `opaque_unknown`; known empty demand is separate.

Ground fog uses the shader water floor, altitude plus six scale heights, camera/far-distance envelope, start distance and positive density/intensity. This conservative support does not integrate density/noise/transmittance. Homogeneous near/far edge clipping replaces the forced-full-screen near-plane branch; camera-inside boxes may still cover the viewport.

Evidence aggregates the strongest actual coverage-times-attenuation contribution per light/path/confidence, preserving receiver counts and invalidity. Limits: 2048 estimator queries and 128 aggregated rows per measured frame, 4096 rows per capture; omissions invalidate comparisons. Opaque storage is capped at 4096 bounds; draw traversal/pair scanning cost still needs independent measurement. Default scoring, eligibility, two-slot capacity, fades and depth validity are unchanged.

Native geometry, opaque traversal, alpha bounds, glTF variants, hardware admission, shadow validity, collector and binding fixtures pass. Build/live results: [coverage report](../doc/performance/2026-10-17-lighting-p1-coverage.md). Reviewer paused; self-review only. Remaining gates: tight projector intersection/shared clipping, bounded disjoint screen coverage, explicit unknown-coverage policy, collection cost and rendered-choice acceptance before enabling benefit ranking. Standalone glTF and original Linden trees remain live-unverified.


Coverage checkpoint validation complete: final Release SHA256 `f78d5cc3ac42347920eadb7e45e0a4b298afe640d889ab5b4a6ba8bda81aca0c`, nine targeted suites and 13 MCP-only fixed-Midday captures / 720 frames pass. No dropped evidence or admission/selection/content-validity errors; 1,274 fade recurrence checks pass. Known opaque rows: 2,504; ground fog: 810 positive and 120 known-empty zero; 840 partial near-plane rows. Unknown opaque/hardware evidence still exists but affects zero peak-selected sets here. Peak/luminance disagree in 157 frames; no alternate-score quality acceptance yet. Changed 3440×1369 viewport/fog settings prevent a controlled old/new comparison. All 152 graphics values, pre-restart camera and Shared Environment restored. [Full evidence and next gates](../doc/performance/2026-10-17-lighting-p1-coverage.md).


### P1 completion sprint: beam intersection and coverage confidence (2026-10-17, in progress)

Replaced whole-AABB projector rejection/near-plane-only clipping with bounded convex intersection of receiver/radial bounds, projector half spaces and all six view planes. New cap faces preserve beams contained inside receivers. Projection and attenuation bounds now derive from the intersection. The shader-compatible projector-plane construction is shared with alpha receiver selection; its radial far cutoff remains distinct from a conventional frustum far plane. Geometry version 3 preserves invalid/overflow outcomes instead of publishing plausible coverage.

Opaque unknown reasons now distinguish missing bounds, storage overflow and unaudited face-pool geometry. Offline policy explicitly keeps baseline projected-area choices for an entire frame containing relevant unknown coverage (or incomplete evidence), instead of treating an unknown upper bound as measured benefit or dropping the source. Known-only frames can compare benefit. This deliberately conservative policy is diagnostic, not a new default; it still needs rendered-choice and cost acceptance.

Native tests cover narrow beam inside receiver, offscreen intersection, plane order/scaling, planar receivers, near-plane/camera-inside cases, shared plane validity and existing selection/admission contracts. The exact clipping CPU fixture is approximately 3–5 microseconds/query on this run; this is not a viewer benchmark. Hundreds of queries may be material, so runtime integration must not simply turn on the diagnostic loop. P1 remains open until collection cost, disjoint coverage and rendered-choice acceptance are resolved. Reviewer paused; self-review only.


Sprint follow-up: live unknown reasons identified face-pool geometry. Terrain/tree agent-space culling-bound producers and region-matrix submissions were audited; submitted nonempty buffers now contribute those existing bounds. Unsupported types remain unknown, and dedicated Linden-tree live acceptance remains unverified. Identical opaque bounds are deduplicated before clipping. The first exact collector measured approximately 0.10 ms receiver preparation without shadow diagnostics versus 2.77–2.80 ms with diagnostics in three short matched pairs; this includes diagnostic overhead and is not a shipping performance benchmark. Do not wire this loop directly into default selection. Final build/captures and detailed closure gates are in the [intersection report](../doc/performance/2026-10-17-lighting-p1-intersection.md).


Final intersection checkpoint: ten connected suites and Release pass. Final 13-case matrix / 720 frames has complete evidence, zero unknown opaque records, zero omissions or admission/selection/depth-validity errors and 1,277 valid fade recurrences. Hardware unknown policy correctly retains baseline choices in 60 frames. Three final cost pairs show ~0.10 ms receiver preparation without diagnostics and ~2.22 ms with diagnostics; this includes recording, not just clipping. All 152 settings, pre-restart camera and Shared Environment restored. Full P1 remains open for the production collector, disjoint coverage decision and actual rendered metric acceptance; production ranking is unchanged. [Final report](../doc/performance/2026-10-17-lighting-p1-intersection.md).


## Production receiver-benefit integration (2026-10-17, in progress)

The renderer now owns a bounded typed frame collector, independent of capture serialization. It caches source parameters, deduplicates receiver boxes, sorts conservative contribution bounds and prunes exact convex queries that cannot beat the current maximum. Limits are 128 sources, 4096 unique source/receiver pairs and 256 exact queries per main frame. Unknown relevant coverage, invalid data, missing admitted producers or exhausted work limits preserve projected-area selection for the entire frame. Admission, physical slots, current-frame depth validity, resident retention and elapsed-time fades remain shared.

Nonpersistent `RenderProjectorBenefitMode` enables rendered comparisons: 0 projected area (current default), 1 peak linear RGB benefit, 2 linear luminance benefit. Diagnostics serialize the finished collector; they never own selection data. Geometry-v4 rows expose completeness, unknown relevance, requested/effective mode and collection/pruning counters. `lighting.benefit_evaluate` isolates evaluation within inclusive `lighting.receivers`.

Native checks cover exhaustive/pruned equivalence, duplicate bounds, randomized conservative bounds, pair/source/exact limits, unknown/empty coverage, scored nomination and existing admission/fade contracts. Windows Release rebuild and rendered acceptance are underway. **This checkpoint does not yet close P1.**


## P1 closure and P2 handoff (2026-10-17)

**Current checkpoint (2026-10-17, uncommitted): P1 complete for the scoped two-slot implementation.** Production-owned bounded receiver-benefit collection and rendered scoring comparisons are validated. Peak linear RGB benefit is the worktree default; unknown relevant coverage, invalid/missing input or exhausted work budgets fall back to projected area for the whole frame. Current-frame receiver admission, stable retention, time-only fades and owner/frame/resource depth validity remain shared. Final Release/native checks and 23 matrix/default/handoff captures / 2340 frames pass (4248 fade recurrences, 1 owner change), plus a separate 60-frame smoke. Nine non-debug captures / 5400 samples measure ~0.105 ms receiver preparation for projected area versus ~0.601 ms for peak benefit. Maximum contribution's disjoint-coverage limitation is explicitly accepted; no universal quality or FPS gain is claimed. glTF/tree live cases are complete by user visual acceptance (no issues observed); broader P0 scene/device gates remain open. Two maps and per-frame depth rendering remain; P2 depth-array parity is next, P3 variable capacity and P4 caching are unimplemented. [Validation and policy decision](../doc/performance/2026-10-17-lighting-p1-production.md). Earlier checkpoint narratives below are historical.

The five closure items after intersection validation are resolved: renderer-owned typed collection, conservative ordering/pruning and bounded fallback, maximum-versus-tile decision, actual peak/luminance rendered comparisons, and Release/native/live acceptance with restoration. Peak mode is nonpersistent default 1; mode 0 provides rollback and mode 2 comparison. P2 should preserve this selection/validity policy while proving two-slot depth-array sampling and allocation-failure behavior before P3 adds capacity. Cache validity/invalidation remains P4 work.


## glTF/tree live acceptance closure (2026-10-17)

The user explicitly requested marking the glTF/tree live cases complete, reporting no observed issues. These P1 live acceptance items are now **complete — user visual acceptance**. This supersedes the historical waived/unverified status above; it does not add automated capture evidence or change earlier measurement results. Broader P0 device/scene gates remain separate.


## P2 started: two-slot depth-array parity (2026-10-17, in progress)

P1 is complete, including user visual acceptance of glTF/tree cases. P2 keeps two owners and the P1 score/fade/content-validity policy. Scope includes LLTexUnit array binding/cache cleanup, sampler mapping, atomic layered depth allocation, PCF/PCSS/SSS/fog consumers, previews, shader cache variants, resource failure reporting and legacy comparison fallback. No variable count or caching is included in this phase.

Initial changes add a 2D-array texture target and map both raw and comparison array samplers through the existing reserved/indexed channel allocator. The native production-mapper fixture passes for sampler arrays and indexed offsets. A depth-array allocation path validates hardware dimensions/layers and overflow-safe accounting including old-plus-candidate storage, checks every layer framebuffer in Release, initializes all layers to depth 1, restores bindings/depth/scissor state, and only replaces an existing target after success. Per-layer rendering uses the existing render-target stack. Allocation/failure fixtures, consumer integration, Release build and live parity are still pending; the running viewer remains the validated P1 build.

Acceptance remains the implementation plan's full P2 matrix: PCF/PCSS subtexel/edge/bias/thin/high-altitude/motion parity, layer isolation, startup/reload/recreation, previews/probes/toggles, actual sampler-resource audits and safe allocation failure. Self-review only; separate reviewer remains paused.

### P2 integration checkpoint (2026-10-17, in progress)

Shared texture access supports legacy 2D maps and two-layer arrays without duplicating PCSS/SSS algorithms. GPU checks passed: 1,064 PCSS cases (including 288 array/legacy test renders, GLSL 330/430, with opposite depths in the other layer), 461 mesh/horizon/cascade cases, 1,794 SSS checks, 180 alpha-projector cases plus 36 lighting cases, and 396 lit-fog checks on RTX 5090. Synthetic correctness results are not performance evidence.

Pipeline integration includes layer attachment, content layer/resolution metadata, raw/comparison binding types, neutral arrays for inactive shadows/previews, shader define/cache separation and legacy shader retry, and backend diagnostics. RenderProjectorShadowArray is a nonpersistent development switch, default off pending validation. Array allocation retains old storage on failure; legacy replacements are prepared before ownership swaps. Dimensions are validated before integer conversion; allocation results are handled explicitly. Native allocator and sampler tests plus the existing no-shadow/validity/retention suite pass.

Release compilation is underway. Live parity, lifecycle/reload/resource audits, and final failure-path review remain open. P2 is not complete; no performance or full fallback claim is made. Reviewer remains paused; this is self-review.

### P2 live integration finding (2026-10-17, in progress)

The first debug Release launch completed its cold compile after the MCP launch timeout; reconnect/login succeeded. Both 273-program sampler assignment audits passed, but the requested array run still reported legacy shader defines while storage diagnostics reported an array. The driver then reported incompatible shadow sampling. These captures are rejected as array parity evidence. Root cause: loadBasicShaders rebuilt the global define map after the array define was set. The array define now enters that authoritative map. MCP stopped the run and restored temporary settings/environment. Artifacts: output/lighting-p2-2026-10-17; initial-smoke-reconnect captures.

Further resource review consolidated owner/pending owner/fade/content into ProjectorShadowSlot, added Release sampler-capacity enforcement, transactional directional replacement and whole-shadow peak accounting, compatible neutral 2D depth for missing maps/previews, and explicit inactive array layer clearing. The updated native no-shadow/retention and MCP CPU fixtures pass after slot migration. The new Release build and repeated live checks are pending; P2 remains in progress.


### P2 live validation follow-up (2026-10-17, in progress)

Corrected storage/global defines pass the core main/auxiliary invariants over 1,080 frames, but the complete sampler-type audit found a second integration error: lit fog recompiled the shared texture helper without the array permutation, replacing the helper used by later Exact OIT programs. These runs are diagnostic only, not final parity acceptance. Fog now supplies the matching permutation, and the MCP shader audit rejects mixed projector types or leftover second-projector samplers in array variants. Eight audit tests pass.

Cold in-world shader compilation also exposed the 30 Hz Windows timer filling the bounded main-thread callback queue. Timer callbacks now coalesce until consumed, preserving watchdog behavior without running renderer/UI callbacks reentrantly during compilation. A native fixture passes 30,000 ticks across three stalled/drained cycles. Final Release rebuild and repeated live acceptance are pending. Separate reviewer remains paused; this is self-review.


### P2 corrected complete-program audit (2026-10-17)

Release build succeeds (`output/p2-build-cache-revision.log`). Both final 273-program audits pass, including explicit projector storage types. PBR alpha and Exact OIT PBR alpha reduce from 32 to 30 sampler elements/unit span; lit fog reduces from 12 to 11. Array programs expose only `shadowMap4` as `SAMPLER_2D_ARRAY_SHADOW` and `pcssDepthMap4` as `SAMPLER_2D_ARRAY`; no separate projector-5 sampler remains. The cold in-world array reload completes without a watchdog expiry. A cache assembly revision prevents reuse of binaries created before the fog/helper correction. Final rendered/lifecycle captures are underway; P2 remains in progress.


## P2 closure and P3 handoff (2026-10-17, uncommitted)

P2 is complete for the two-slot storage scope. `RenderProjectorShadowArray` defaults to 1 (nonpersistent); 0 selects the legacy reference. Final Release build and 26 accepted live captures / 2130 frames / 2070 auxiliary views pass. Warmed scene pairs preserve owner identity and shadow appearance. PCF/PCSS edges, bias, thin geometry and isolated layers have fixed-input GPU parity; live captures cover subtexel/camera movement, probes, disabled modes, local-count zero, scale changes, shader reload/resource recreation and cached default startup. The default startup audit passes all 273 programs (272 loaded from binary cache). Complete-program type checks also cover Exact OIT, fog and the preview program; the production preview neutral-binding override has native coverage.

The architecture work consolidated slot ownership/content state, made shadow replacements transactional, added compatible neutral resources and Release resource checks, fixed authoritative shader permutations/cache invalidation, strengthened MCP sampler-type auditing, and coalesced Windows timer events exposed by cold shader reloads. No variable count or cross-frame depth reuse was introduced.

Known limits are explicit, not hidden acceptance claims: RTX 5090 only; no actual driver-reset injection or preview UI exercise; debug timing is not controlled optimization evidence. Skybox projector-raster timing was roughly 0.28 ms higher in the paired smoke while whole-frame timing was lower, so controlled cost/device profiling remains a P0/P6 follow-up. Native fault injection covers capability/allocation failures. The chosen tradeoff is constant projector sampler cost with validated storage behavior. Separate reviewer remains paused; this is self-review.

P3 should extend the slot record and shared sampling path, generalize ownership/index/camera-ID contracts, then implement and validate arbitrary-count opaque/alpha/fog/skin/hair routing. Preserve the P1 selection and P2 resource/content contracts. The governing architecture directive remains unchanged. [Full evidence and limitations](../doc/performance/2026-10-17-lighting-p2-storage.md).


## P3 foundation: count-independent ownership (2026-10-17, in progress)

The first P3 milestone replaces pair-specific owner/pending-owner tests and sequential two-slot handoffs with one count-independent policy. Slots now use a vector; eligibility retirement, removal, nomination, matrix-validity iteration and diagnostics follow its size. Handoffs first retire all expired owners, then fill vacancies in ranked nomination order without duplicating retained/fading owners. A replaced or retired owner loses its captured-content identity. Current-frame guards and time-only fade stepping are preserved. Invalid publication/validity indices are rejected.

An explicit `PROJECTOR_SHADOW_RENDER_CAPACITY=2` remains at the receiver boundary. This milestone does **not** expose a larger budget or claim four rendered projectors: opaque packed visibility, six-entry shader matrix contracts, legacy targets and the remaining receiver adapters still support two. The generalized policy is exercised at zero through eight slots in native fixtures; eight is test coverage, not a promised supported ceiling. Budget control, variable allocation/camera capacity and receiver routing remain next P3 work.

The camera-state audit found NUM_CAMERAS-sized visibility/occlusion arrays in llvieweroctree, llspatialpartition and llvocache, with full-count initialization loops. Focused skin/hair shadow paths also use CAMERA_SPOT_SHADOW0-based IDs; projector IDs must not simply be extended into water IDs or silently overlap those independent captures. Reserve distinct IDs and account for per-object array growth together with the actual render-capacity change, rather than adding unused slots now.

Diagnostics now report slot capacity and receiver routing capacity separately. Per-slot events use the active shadow target, fixing zero legacy-target dimensions when arrays are active. No shader, texture allocation, setting or user preference changes are included in this milestone.

Validation follows the user's lighter cadence: focused native checks at this milestone (production ownership/eligibility/content policy including 0–8 nomination, duplicate suppression, reordering, shrink/grow, retirement, and existing 30/60/144 Hz fades; MCP CPU/diagnostic checks) pass. One Release build and a short MCP smoke remain pending. No broad GPU matrix rerun is planned because shader/storage behavior is unchanged. Separate reviewer remains paused; this is self-review.


### P3 ownership milestone validated (2026-10-17, uncommitted)

The count-independent ownership foundation passes focused native tests, the Release build, and two MCP smoke captures / 120 frames / 120 auxiliary views. Native policy coverage spans 0–8 slots including nomination, uniqueness, retained-owner stability, resizing and retirement. Live rendering remains capped at two; it retains valid current-frame owners and correctly retires them when local lights are disabled. The corrected active-target diagnostic dimensions pass 180 detailed events. All 154 graphics values and Shared Environment are restored; camera position is unchanged and unlocked. [Milestone report](../doc/performance/2026-10-17-lighting-p3-foundation.md).

This closes the ownership-policy portion only. P3 is still in progress: requested/effective budget controls, variable allocation/camera IDs, opaque visibility routing and remaining receiver integration/acceptance are not implemented. Continue testing at meaningful milestones; do not rerun broad GPU suites for unchanged shader/storage paths. The architecture directive remains governing.


## P3 variable allocation and camera identities (2026-10-17, uncommitted)

`RenderProjectorShadowCount` is a nonpersistent development budget (default 2). Requests clamp to the implemented receiver ceiling of two; negative requests become zero. Array storage allocates exactly the active layer count; legacy storage allocates only active maps. Zero releases projector storage and ownership. Successful replacement commits the new slot count; failure preserves previous storage and capacity, with content invalidated until rendered again. Probe allocation cannot change the main budget. Count changes do not reload shaders. Two-slot fade/fog adapters guard missing slots.

Focused hair and skin each have three dedicated camera IDs, separate from sun, projectors, and water. The projector range has an end marker and compile-time capacity guard. Existing NUM_CAMERAS initialization/release loops cover the expansion. Six IDs add 120 bytes per occlusion group (visibility plus four U32 arrays), 24 bytes per object-cache entry, and 24 bytes per traversal mask. No unused eight-projector range is reserved before routing supports it.

Architecture directive applied: allocation commits resource and ownership capacity together, and independent captures no longer share camera state. The two-projector receiver ceiling remains explicit. P3 still needs opaque visibility routing, all-receiver integration, persistent preferences, and four-projector acceptance. Focused allocation/failure, owner/content lifecycle and MCP diagnostics fixtures, Release and live transition checks pass. Reviewer paused; self-review only.


### P3 allocation/camera milestone validated (2026-10-17)

Focused native fixtures and the final Release build pass. MCP-only fixed-Midday smoke covers 2->1->0->2->8-requested (capped to two), 150 frames/150 auxiliary views, plus 30 final-build frames confirming the corrected effective-policy diagnostic. Expected map/owner counts, zero receiver-admission misses and unchanged auxiliary slot snapshots pass. All 155 settings, the full camera snapshot and Shared Environment are restored; the viewer remains running. [Report and raw evidence](../doc/performance/2026-10-17-lighting-p3-allocation.md).

Variable allocation and separate focused camera identities close this bounded milestone. P3 is not complete: next implement opaque visibility routing, then the remaining receivers, higher-capacity camera/matrix contracts, persistent budget UI and four-plus-projector acceptance. Allocation currently supports 0-2, with explicit receiver-cap reporting for larger requests. Legacy failure paths have native coverage; no live hair-specific or broad GPU/device rerun was added. Architecture directive continues to govern; reviewer remains paused.


## P3 opaque packed-pair routing (2026-10-17, in progress)

Opaque visibility now has a packed-pair route: pair zero retains existing deferredLight R/G sun/AO and B/A projectors. Additional pairs use per-view RGBA16F targets owned by each main/auxiliary/hero target pack. Only pairs with valid current-frame owners resolve. Their R/G lanes are neutral, so directional/AO work is not repeated. Pair resolves remap captured matrices and raw/comparison array layers; both volume and fullscreen spotlight variants rebind the source and local B/A channel on every light, including unshadowed and return-to-base transitions. Allocation failure leaves that pair unready and its lights unshadowed, with a bounded warning.

The existing separable PCSS/legacy filter is extracted into one implementation with explicit distinct input/scratch targets. Extra pairs reuse screen scratch before opaque lighting/MRT attachments are populated; filtered outputs remain separate until consumed. Target shrink/release and viewport changes follow each render-target pack. Base-pair PCSS debug is preserved; general higher-count debug remains open.

Design choice: use packed pairs as the minimal quality-preserving reference. At two slots it adds no target or resolve pass. At N slots it adds ceil(N/2)-1 RGBA16F images (8 bytes/pixel each) per participating view pack, plus a resolve/filter per active extra pair. Reusable per-light scratch bounds persistent memory but would require resolve/filter/consume interleaving with opaque blend/depth/MRT state and more resolves; no cost winner is claimed without matched 4/8-light measurements. Keep that comparison open before final P3 acceptance.

Focused native routing checks and production GPU resolve/cleanup checks pass, including offsets through eight layers and neutral sun/AO lanes. Release/live checks are pending. This is an opaque routing foundation, not four-light acceptance: global camera/matrix capacity, legacy storage ceiling, alpha/fog consumers, diagnostics and preferences still constrain live rendering to two. Architecture directive applied by sharing filtering and keeping source readiness explicit rather than bypassing cleanup. Reviewer remains paused; self-review only.


### P3 opaque routing foundation validated (2026-10-17, uncommitted)

The packed-pair reference and shared filter pass production native scheduling/binding tests through eight slots, 1,144 PCSS GPU cases including higher layer offsets, 16 cleanup/spotlight cases and six resolve-mode cases. Final Release build and all 273 live shader-resource audits pass. MCP smoke covers 180 new-build frames plus a 60-frame baseline, with expected 2/1/0 ownership, cleanup-off and disabled-shadow behavior, zero admission misses and isolated auxiliary views. Settings (155), pre-test camera and Shared Environment are restored. [Report, raw artifacts and limits](../doc/performance/2026-10-17-lighting-p3-opaque-routing.md).

Self-review added complete neutral fallback for missing base targets and guarded candidate memory against the existing accounting limit. The legacy color counter is not a format-aware VRAM budget; correcting total accounting is a P4 dependency. Additional pair outputs remain unready after allocation failure and cannot leak a previous view's image.

Next: generalize global camera/matrix capacity and the remaining alpha/glTF/fog receiver contracts, retaining the legacy backend ceiling. Then enable and validate four distinct simultaneous shadows and a competing fifth, extend debug/preferences, and measure packed pairs versus reusable scratch at 4/8 lights. Current live capacity remains two. Baseline/new login settling changed camera height and streaming, so this milestone does not claim live image/performance parity. Higher-count live, broader device and focused-hair checks remain open. P3 is still in progress; reviewer paused.


## P3 receiver/capacity integration (2026-10-18, in progress)

The array backend can now allocate and route up to eight projector shadows, while the legacy backend remains limited to two. The default budget stays two. Full global indices reach shared alpha/glTF shadow functions and fog; opaque lighting resolves additional packed B/A pairs. The two-slot assumptions retained in opaque pair-local matrices, legacy sampler units, and focused hair/skin capture budgets are intentional and independent of the global projector budget. No server-side light fields change.

Validation is in progress. Synthetic fog checks cover all eight independent layers and invalid masks; allocation fixtures cover odd counts, over-limit requests, zero, shrink/grow and failure retention in both backends. This is a bounded variable budget, not an unlimited light count or a performance claim. Extra camera IDs add six entries to per-camera occlusion/traversal arrays. Full VRAM accounting and caching remain later work.


**Live startup finding (2026-10-18):** the first build failed before login because explicit fog compilation lacked the capacity define. Fallback exposed stale shader-cache handles after program unload and GL-debug halted on invalid attachment. Both the define and cache ownership are repaired; a focused production-unload regression passes. Repaired Release/live validation is pending. See the [capacity report](../doc/performance/2026-10-18-lighting-p3-capacity.md).


### P3 capacity milestone validated (2026-10-18, uncommitted)

Final Release SHA256 `072eb966b8d1031ba77303e5e385a12c289a9fde425a915c16d25b3a794aac33` passes startup and full shadow-enabled reload. The fog permutation receives the backend capacity explicitly. Shader-cache ownership now survives program unload/fallback; full reload and replacement release cache-owned handles deliberately. The production-unload regression passes. This repairs the actual supporting system exposed by the startup failure rather than suppressing GL-debug errors.

Focused native allocation/ownership/diagnostics and opaque routing/scheduling pass; GPU validation passes 1,400 PCF/PCSS cases, 16 cleanup cases plus resolve checks, 412 array fog and 396 legacy fog cases. Both live 273-program audits pass. Under verified fixed Midday at 3440×1369, six captures of 30 measured / 120 warmup frames each validate budgets 2/4/8/3/0/2 with 2/4/5/3/0/2 sampleable owners, zero admission misses and unchanged slot records after views. At eight, only five scene projectors are available: this proves higher slots through index four, not eight simultaneous scene lights. Synthetic coverage reaches all eight. Alpha receivers and fog admissions are present; standalone glTF receivers are absent. Images show no obvious corruption, but do not isolate four distinct shadow silhouettes or a moving fifth-light handoff.

The initial 180 frames had shadows disabled in the loaded profile and are recorded only as disabled-path smoke. The enabled run followed an explicit temporary setting change; compilation completed beyond the MCP call timeout, so captures resumed only after the logged successful reload. All 155 original settings (including shadow detail zero), the exact camera, and Shared Environment were restored; the viewer was closed via MCP. No current-session GL/link/watchdog errors were found in the bounded-output log scan.

Remaining P3 work: debug/preferences, controlled distinct-shadow and competing-light visual acceptance, matched warmed 4/8 pair-versus-scratch measurements and broader device/focused-hair coverage. Default stays two, development budget remains nonpersistent, caching remains P4. [Report and raw evidence](../doc/performance/2026-10-18-lighting-p3-capacity.md). Reviewer remains paused; self-review only.


## P3 preferences and debug controls (2026-10-18, in progress)

The Shadows page now exposes a saved 0–8 maximum-projector budget, default two, with the active backend ceiling and cost guidance. Zero keeps projector illumination but removes its shadows. The legacy backend still limits allocation to two; the saved request survives fallback. The existing control hierarchy supplies Apply/Cancel, presets and category defaults; global graphics defaults also reset the budget.

The PCSS page selects four diagnostic pairs: sun/moon plus projectors 1–2, then projectors 3–4, 5–6 or 7–8. Selection is session-only, available through MCP, and disabled when the diagnostic is unavailable/off. This intentionally labels pair coverage rather than claiming to show all eight shadows at once. Opaque lighting and diagnostics share source-readiness lookup. Unavailable/incomplete/unready sources are neutral, and each channel applies its own valid owner's fade. Existing shader conversion, AO exclusion and background display stay shared.

Focused routing/readiness native tests, twelve diagnostic GPU checks, and XUI binding/range/persistence checks pass. Release and live debug captures pending. Self-review only; reviewer remains paused. Remaining P3 gates are controlled distinct-shadow/handoff visuals, packed-pair versus scratch measurements and broader hardware coverage. Caching remains P4.


### P3 preferences/debug milestone validated (2026-10-18, uncommitted)

Final Release build passes. Production shared-source native routing tests, twelve diagnostic GPU cases and XUI/persistence configuration checks pass. Six MCP captures (60 total measured frames, 60 warmup each) exercise all four pairs, budget shrink with a now-unavailable selected pair, and zero projector budget. The live scene has five projector owners; higher-pair images differ and unavailable pairs are neutral. No admission misses or current-session GL/link/watchdog markers. All 156 graphics settings, exact camera and Shared Environment restored; viewer closed.

Architecture self-review: shared source readiness replaces separate lighting/debug selection logic; no new shader permutations or debug targets. Existing transactional resize and preferences save/cancel/preset/default pathways are reused. The budget is now persistent; pair selection remains session-only. No broad unrelated tests repeated. Actual preferences UI interaction/layout and a saved UI edit across restart remain untested because viewer MCP lacks that UI surface. [Report and artifacts](../doc/performance/2026-10-18-lighting-p3-controls.md).

Remaining P3 gates: controlled distinct-shadow/fifth-competitor handoff acceptance, warmed packed-pair versus reusable-scratch measurements, broader device coverage and the noted UI validation. Reviewer paused; self-review only. Caching remains P4.

## P3 live capacity and handoff acceptance (2026-10-18)

**Current checkpoint (2026-10-18, uncommitted): P3 live 0–8 capacity and competing-owner checks pass; P3 remains in progress.** All eight slots now have live sampleable coverage. Across 3,990 detailed frames, owner uniqueness, current depth validity, receiver admission, auxiliary isolation and fade checks pass; the four-slot replay records 13 owner changes among eleven lights. Sorted alpha, local-light disable/re-enable, focused-system independence and eight-light ground-fog admission pass their bounded checks. Nine warmed captures (5,400 samples) establish the packed-pair cost baseline, not a scratch comparison. All 156 settings, camera and Shared Environment restored; viewer running. Next: isolated four-shadow visual attribution and an equivalent reusable-scratch comparison, plus outstanding preferences/source-change/device coverage. [Acceptance report](../doc/performance/2026-10-18-lighting-p3-acceptance.md).

## P4a equal-resolution budget foundation (2026-10-18, in progress)

The first slice adds session-only experimental controls: `RenderProjectorShadowResolution` (0 preserves viewport/sun-scale behavior; positive values request an independent 256–8192 pixel bank) and `RenderProjectorShadowMemoryMB` (1–1024 MiB, initial 64). They are available through Debug Settings and MCP. No default quality migration or mixed banks in this slice.

One production policy chooses a shared side/count, halves requested detail until the count fits, then reduces count only at the 256-pixel floor. Hardware texture size and backend capacity remain bounds. The allowance includes neutral fallback depth and replacement overlap; old projector storage is released before replacement when both cannot fit. Failure after that release yields unshadowed output, not an over-budget retained map. Sun, focused maps and screen-space visibility remain separate costs. Actual captured target dimensions already feed the shared receiver uniforms, alpha stipple and capture records; these contracts are retained.

MCP reports requested resolution, depth allowance, actual allocation including fallback images and the last attempted transition peak. Preferences status reports actual allocated maps/size. Existing defaults remain unchanged; no new preferences layout or server metadata. Production allocation/lifecycle tests pass, including 64→1 MiB shrink, count reduction, resize failure and viewport independence. Release/live validation pending. Architecture directive: budget compliance is enforced during replacement, not merely on the final bank. Reviewer remains paused; self-review only.

### P4a milestone validation and self-review

**P4a first milestone validated (2026-10-18, uncommitted).** Opt-in equal-resolution projector budget, peak-aware replacement and matching-bank reuse pass native tests, Release, 1,260 final-build detailed frames and a 266-program audit. Estimated depth storage at eight layers falls from ~361 MiB at 3440 to ~32 MiB at 1024; this is a quality tradeoff, and concurrent-game timings show no established FPS gain. All original settings/camera/Shared Environment restored. Defaults remain unchanged. Next: broader quality/dense-scene evaluation and default/preference decisions before closing P4a; mixed per-light assignment and caching remain later work. [Report](../doc/performance/2026-10-18-lighting-p4a-budget.md).

Live isolated diagnostics exposed unnecessary matching-bank replacement during snapshots under a tight overlap budget. Fixed storage reuse preserves texture and owners; production array/legacy regression cases and final live snapshots pass. Budget accounting reserves neutral fallback depth and counts old+new storage during real replacements. Explicitly releasing an old bank when it cannot coexist is safe but may reset selection/fades during quality changes; seamless mixed-tier migration is later work. Initial startup geometry was still streaming in one reference image; settled-scene normal and isolated parity captures supersede that visual comparison. No claim of bitwise parity or universal low-resolution quality.


### P4b spatial journal and deformation inputs (2026-10-18, in progress/uncommitted)

Added a bounded 4096-event membership journal and per-projector clip-volume AABB queries. Static world-space removals and texture-only changes carry bounds; unknown/local/deforming bounds, queued moves/rebuilds, origin shifts and journal gaps invalidate conservatively. This is selective where bounds are proven, not complete spatial selectivity: publishing resolved old/new movement bounds remains open. Capture-time and late diagnostic gates use the same query.

Submitted records now include immutable uploaded uniform arrays/matrices, joint palettes, tracked hair-guide compute/upload revisions, and glTF node/joint/material UBO revisions. Missing palettes or active hair transforms remain unknown. Nonfinite float payloads fail the observation gate; unobserved uploads and scalar overwrites discard old array observations. glTF buffer mutations contribute to the existing geometry/deformation late counter. Diagnostics allocate glTF snapshots only while observing.

Native dependency, submission, content revision, texture binding, diagnostic and depth-readback checks pass. Release build and 420 final MCP frames pass, with 2,639 fresh-depth comparisons and zero unknown deformation/binding draws in this scene. All 160 settings, camera and environment restored. Zero-radius hair bypass was added after live diagnostics exposed unnecessary dependencies. Every interval still had conservative membership invalidation, so dynamic old/new bounds remain the next step; no reusable-key or FPS claim. Active-hair/standalone-glTF live acceptance remains open. Self-review only; reviewer remains paused. Cache reuse stays disabled. Outstanding proof includes complete dynamic-bound publication, raw GL/sampler/raster policy, active-hair/glTF live coverage and frozen-state forced-refresh/final-receiver equivalence. See `doc/performance/2026-10-18-lighting-p4b-spatial.md` for this sprint's validation status.


## P4b queued movement and old/new bounds (2026-10-18, in progress/uncommitted)

Movement ownership now lives on the drawable, rather than in a pointer-keyed external table. Repeated queueing coalesces into one pending transaction. Pending movement invalidates conservatively even when a capture cursor is newer than the original event. Authoritative publication resolves the retained event when still present and appends a completion event, so captures made during movement are invalidated too. Queries test both old and new bounds; no destination-only check can miss a caster leaving a light. Ring overflow, missing previous bounds and origin shifts stay conservative. Destruction releases pending ownership and publishes removal.

Publication points: volume face bounding-box generation, non-volume spatial update, avatar bounding-box override and spatial-bridge rebound. Ordinary bridge envelopes provide agent-space moving-linkset bounds; static unrigged volume bounds are known. Avatar/attachment/animesh and unresolved local-space bounds remain unknown rather than treating culling proxies as complete deformation envelopes. Volume partition movement does not reopen a transaction after geometry already published. Group rebuild/insert/remove uncertainty remains conservative; this does not claim all dynamic invalidation is spatially resolved.

Native movement tests cover entry/exit, distant exclusion after completion, coalescing, captures during pending movement, origin changes, overflow and destruction. Submission/capture regression checks pass. Release and 420 MCP frames / 2,640 fresh-depth comparisons passed. Pending movements briefly reached three and returned to zero; zero unknown deformation draws, 420 conservative unknown texture-binding observations. All 160 settings, camera and environment restored. Every interval still had membership invalidation, so no cache-hit/FPS claim. Controlled live moving-caster and cross-partition/region acceptance remain open. [Evidence](../doc/performance/2026-10-18-lighting-p4b-movement.md). New MCP field `caster_pending_movements` reports outstanding movement ownership; it is diagnostic-only and reuse remains disabled. Self-review only; reviewer remains paused.
