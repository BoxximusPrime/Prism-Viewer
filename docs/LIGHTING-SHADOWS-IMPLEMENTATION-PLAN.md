# Variable projector shadows and lighting implementation plan

## Current profiling priority - 2026-10-29

The [Sanctuary profile](../doc/performance/2026-10-29-current-shadow-bottleneck.md) identifies ordinary shadow draw submission as the next measured P5 target: about 33 ms CPU wall time within 40 ms of shadow generation in a 74 ms frame. Prioritize repeated static legacy, blended and material-mask draw/state work across sun/projector views before benefit-ranking arithmetic (about 0.19 ms). Exact application-versus-driver cost still needs call-stack/draw evidence. This is a completed measurement, uncommitted documentation; no optimization or matched pre-rewrite comparison was performed. Existing FPS, cache and broader release gates remain open; reviewer remains paused.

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


### Parked cache alternatives (not current priority)

The current opaque-only split does not yet save enough raster work to cover validation plus full-map restoration. Do not keep adding copy-path variants without a measured reason. If caching is resumed, evaluate these architectural alternatives against the same camera and quality:

- Share authoritative material/sampler dependency snapshots across lights, then retain eligible stable masked/material casters; animated UVs and deformation must still invalidate exactly. Per-light GL sampler queries are already shown to be too expensive.
- Evaluate eliminating the full-map copy only if exact raw-depth union can be shared by every receiver. PCSS blocker search and filtered comparisons must combine nearest depths before filtering; taking the minimum of filtered visibility is not equivalent. Include alpha/fog/legacy paths and added fetch costs before choosing this design.
- Use measured per-map costs to decline unprofitable retention, including validation and memory overhead. Admission must not manufacture a gain by reducing resolution, caster count, or shadow freshness.
- Separate map-generation savings from receiver lighting costs. One matched uncached full-resolution capture measured projector raster at 1.288 ms and total lighting at 5.945 ms (inclusive, not additive). Even perfect map reuse would not remove most receiver shading cost.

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

Status: **P1/P2/P3 core implementation complete, uncommitted; P4a count-scaled quality/preferences implementation complete with Release and focused offline validation.** Release appearance/UI/device checks remain explicit. Caching remains experimental, parked and off after failed net-performance gates. The current delivery checkpoint above supersedes older summaries.

The intended result is a user-selectable number of ordinary shadowed projectors, chosen for their contribution to the visible scene, with stable transitions and bounded memory/work. Improve light coverage and consistency across opaque, transparent and volumetric receivers in later independently measurable steps. Preserve existing content's light parameters and material appearance while changing how rendering resources are assigned.

**Client-side constraint:** resolution assignments and cache decisions are automatic, transient viewer state. Expose global graphics preferences only; do not add server-side per-light resolution, object metadata, author-set static flags or protocol dependencies. Existing authored light parameters determine illumination and projection, while the viewer determines the resources used to render them.

## Governing architecture directive

**Build the right foundation throughout this project. Do not accept a fragile integration merely because it works in the first scene.** When an existing system limits the correctness, performance, resilience or maintainability of the lighting design, rework or replace that system as part of the implementation. For example, if improving resource ownership or shader binding makes variable shadows reliable, that foundation belongs in scope before increasing the count. Existing code is not exempt from review, and passing a narrow test is not a substitute for a sound design.

Base each structural change on a concrete dependency, failure mode or measured cost. Record the affected contracts, alternatives and validation before accepting it. Preserve content compatibility and useful behavior while simplifying obsolete paths. Small patches are welcome when they solve the underlying problem completely; a smaller diff is not a reason to retain a known architectural weakness.

The [review log](LIGHTING-SHADOWS-REVIEW-LOG.md) preserves independent findings and acceptance evidence. Per user direction on 2026-10-17, the separate reviewer agent is paused; the implementation agent performs connected-system checks and records unresolved findings. The architecture directive and validation gates remain active; untested scenes or devices are not accepted by inference.

## Recommended sequence

1. Establish repeatable integration tests, real program resource counts and a projector-heavy benchmark scene.
2. Improve eligibility, selection ownership and stability while retaining two shadow slots.
3. Prove a projector depth-array path with two slots and existing visual quality.
4. Add a bounded variable count and complete every receiver/lifecycle path.
5. Add a local resolution/memory budget and conservative caching; retain preparation for the first cache experiment, then evaluate skipping it using spatial invalidation.
6. Evaluate clustered receiver lighting and point-light shadows as separate extensions.

The working preference is **depth-array storage**, because the request is for a variable count rather than only four. The first experiment must validate it against the existing two-map path. If it fails capability, quality, complexity or performance gates, the revised four-texture approach can ship a useful smaller increment. Do not implement both complete architectures before comparing the constrained prototypes.

## Delivery contract and budgets

Proposed first expanded target: requested counts **0–8**, default **2**, with **4** as the first live acceptance milestone. Eight is an experiment ceiling, not a measured safe shipping value or a promise that every GPU can sustain it. Keep the algorithm bounded and count-independent so a later measured cap increase does not require another two-way rewrite. Publish only the range supported by completed device and performance tests.

Existing Shadows mode continues to control whether sun/moon and projectors are allowed. Count zero means no ordinary projector maps while retaining the chosen celestial mode. Do not hide point-light, cookie, forward-receiver or transmission limits behind this control.

| Budget | Meaning | Initial policy |
| --- | --- | --- |
| Requested projector count | User's maximum desired shadowed projectors | Persistent integer, default 2; validate/clamp on load and edits |
| Effective active capacity | What the device, compiled variant and successful allocations support | No greater than requested, validated shader capacity and resource budget; show fallback reason and current valid count separately |
| Resident map capacity | Allocated layers/slots, including any transition reserve | Allocate at configuration boundaries; reserve storage counts against memory even while unused and does not increase the active-light cap |
| Map texel budget | Total projector depth storage at chosen resolutions | Explicit safety bound; do not multiply today's output-width maps without checking memory |
| Maps updated this frame | Expensive generation work | Initially every occupied slot; with caching, every dirty/new slot. A strict update limit is optional and requires an explicit missing-shadow policy |
| Receiver-light and cookie limits | Lights a surface/fog sample actually evaluates | Existing values remain explicit until a separate receiver-lighting change |

Use one source of truth for requested/effective/allocated counts and validity. Names such as `RenderMaxProjectorShadows` are proposed implementation names, not existing settings. A global projector quality preset can choose a resolution ceiling and memory cap; it is not a resolution property on a light. Decision D3 now selects a 2048-pixel ceiling, automatic count scaling and 64 MiB depth allowance, with explicit window-relative compatibility mode; live default-quality tuning remains release work. Preserve the current two-slot resolution behavior for parity testing before intentionally changing defaults. Count and allocated bytes can be hard bounds; milliseconds are a measured target because draw cost is variable and already-submitted work cannot be preempted.

## Milestones and acceptance

| ID | Status | Work | Completion evidence |
| --- | --- | --- | --- |
| R0 | Initial audit complete | Trace current paths, review September proposal and October measurements | Current-state document, source map and 2026-10-16 validation record |
| R1 | Design and exact-cache experiments recorded; profitable reuse not accepted, parked | Local automatic budget, capture keys, mutation coverage and staged caching | Current-state cache dependency audit and detailed P4 design below |
| P0 | Foundation and prepared-scene follow-up validated; broader gates open | Cleanup/resource diagnostics, complete main/probe captures, monotonic timing, measured replay and bounded transport | Release/regressions; 45 ordinary follow-up captures, 18 longer comparisons, four handoffs, 273-program fresh/cached audits and separate GL-debug checks; full matrix pending |
| P1 | Scoped implementation complete, uncommitted; glTF/tree live cases complete by user visual acceptance | Current-frame two-slot admission, peak-benefit scoring, retention, validity and time-based fades | Production collector, bounded fallback, disjoint-policy decision, rendered comparisons and repeated non-debug cost checks; see production report |
| P2 | Complete, uncommitted; array default enabled | Two-slot array parity, transactional resources and legacy fallback | Native/GPU, 273-program audits, 26 live captures / 2130 frames; coverage limits in report |
| P3 | Scoped implementation complete, uncommitted; UI/device release follow-ups agreed | Variable count, complete receiver routing and preferences/debug controls | Prior 0–8/handoffs plus seven isolated shadows, 600 final frames, 266-program audit and 12,000-sample packed/scratch comparison; see closeout report |
| P4 | P4a core implementation complete with Release/offline checks; live default-quality validation remains; caching parked/off | Single-bank quality/memory controls complete the core resource policy. Mixed quality, time scheduling and profitable caching remain optional optimization | Current delivery audit plus historical P4a–P4f evidence; new default live-quality checks remain release work |
| P5 | Capture setup validated; broader work conditional | Cheaper submission and preparation | First bounded CPU improvement measured; further batching/workers require a remaining bottleneck, serial equivalence and full-frame improvement |
| P6 | Conditional | Clustered receiver lighting and cookie storage | Better alpha/fog light coverage and bounded overflow with existing material parity |
| P7 | Separate extension | Omnidirectional point-light shadows and other lighting quality work | Independent face/texel/work budgets and receiver validation |

P1 can proceed after the relevant P0 correctness baseline. P2/P3 do not require P5/P6. P4 caching is not a prerequisite for a correct initial four-projector implementation, and its first two-slot experiment can run before P3 to isolate reuse from count changes. P0 diagnostics must distinguish map generation, shadow sampling/filtering and unrelated lighting before choosing an optimization branch.

## P0 Establish the baseline

### Implementation checkpoint 2026-10-16

The first slice retains two ordinary projector slots and the existing selection policy. It repairs one actual legacy bump sampler collision discovered by the new audit. The [review log](LIGHTING-SHADOWS-REVIEW-LOG.md) records findings; the [P0 validation report](../doc/performance/2026-10-16-lighting-p0-foundation.md) ties evidence to this worktree.

- **Implemented and tested:** cleanup fixture links production hair helpers and passes its 16 existing cases, preserving independent projector channels, both spotlight variants and legacy/PBR receivers.
- **Implemented:** read-only real-program resource export and separate audit of actual unit assignments/active element counts. Synthetic complete GLSL 330/430 programs test arrays, offsets, optimized-out uniforms and deliberate incompatible aliases.
- **Implemented:** capture-only allocation/owner/nomination/generation diagnostics and separate ordinary directional/projector timing. Detail budgets and identity-checked sample pages strengthen the capture transport because long diagnostic captures exceeded its former single-response design.
- **Build and regression checks passed:** independent Release, shadow/selection/PCSS/alpha/fog regressions, capture lifecycle, 15 MCP tests, displaced bump binding and 281 hair GPU checks. Actual viewer export audits 273 freshly linked programs with zero errors and six inspectable explicit-assignment warnings.
- **Foundational repair:** the audit exposed static/rigged emboss samplers colliding with the hair-guide buffer. Both now use the engine's reserved-channel mapper throughout setup/drawing. Four PBR alpha programs already occupy all 32 viewer binding slots; this evidence strengthens the depth-array direction. See the report for stage counts and retained warning provenance.
- **Prepared-scene follow-up completed:** the user supplied three competing projectors. The [live baseline](../doc/performance/2026-10-16-lighting-projector-baseline.md) records 19 captures, repeated Midday comparisons, actual per-frame diagnostics, camera/mode smoke and all 2,000 samples at the transport limit. The final scene audit has 266 programs, zero errors and 265 cached-binary restores. The original camera/settings/Shared Environment were restored.
- **Follow-up validated:** schema 4 pairs CPU completion with a final GPU fence after post-main views while preserving main timing boundaries. All four handoffs and 289 intermediate fades match their inputs. Three alternating 1,200-frame pairs per feature meet the longer protocol in this scene. Bounded-record overhead, mode/size/alpha/OIT/probe/SSS/hair/fog cycles, fresh reload and 2,000-frame transport are recorded in the follow-up report. A real GL-debug startup bug was fixed by using the existing dedicated depth guard for UI backdrop blur; checks remain enabled.
- **Still open:** exhaustive draw-time sampler/texture completeness; missing material/hair/volume, mirror/hero/preview/underwater/large-snapshot and broader lifecycle scenes; total capture-instrumentation overhead; macOS and physical lower-capability devices. Numeric fade coverage does not establish perceptual transition quality in every scene.

Do not mark P0 complete from automated foundation checks alone. Caching-specific dirty reasons, update ages, migrations and publication revisions belong with the systems that produce them; this phase does not invent those states for the current renderer. Resolve concrete architectural findings before extending count or reuse.

### Prepared-scene findings and required follow-up

In the initial-baseline configuration (before this follow-up), the unchanged two-slot feature adds **0.544–0.713 ms** to the GPU frame interval versus sun-only; shared PCSS adds **0.860–0.903 ms** versus the existing non-PCSS path. Viewer frame interval stays near 8.475 ms, so this is feature-cost evidence rather than an FPS improvement. Two 3440² projector maps have a **90.28 MiB** planning estimate. Use these distinct generation/filter/storage measurements when evaluating budgets; do not divide the feature delta by two to predict more lights.

The first baseline used shorter 300-warmup/600-sample comparisons and settled cameras. The follow-up meets the 1,200-sample protocol with three alternating pairs per variant and records actual handoff fades. It remains a three-projector scene on one device, not the full required-scene matrix. Its different settings and separate build identities are explicit in the report.

**P0-R7 resolved for this scene:** schema 4 deliberately separates the pre-present main close from all-view finalization. CPU/frame pairing, final-query readiness, post-main GPU scopes, event phases and owner snapshots now agree in live probe captures; bounds/cancellation retain native coverage. The historical schema 3 baseline retains its original meaning. **P0-R8/R10:** measured handoff replay and monotonic CPU timing are validated. See the review log for precise scope and the later UI depth-state repair.

**P1/P4 ownership regression:** mode 0 releases maps while retaining two owner IDs and fades. Define disabled/released state explicitly and require current rendered depth before receiver publication on re-enable. Owner identity must never imply valid content. This is measured lifecycle state, not a demonstrated visible stale-shadow defect. The follow-up also confirms `RenderLocalLightCount=0` leaves pending nominations intact and continues two projector renders per frame after local illumination disappears. Add a local-light 4096→0→4096 regression to P1: disabled receiver policy must revoke projector eligibility, and restoration must collect current candidates rather than revive stale nominations.

### Repair and preserve useful tests

- Completed in the first P0 slice: repair `test_projector_cleanup_gpu.py` so its controlled production spotlight variants link the newer hair helpers. Preserve its independent B/A patterns, cleanup/lighting assertions and legacy/PBR checks. Do not replace the failing production path with a stubbed always-lit result.
- Reuse `test_no_shadow.py`, `test_alpha_light_selection.py`, `test_pcss_gpu.py`, `test_alpha_lighting_gpu.py`, fog tests and shadow batching tests. The [initial validation record](../doc/performance/2026-10-16-lighting-research-validation.md) preserves the earlier failure; the [P0 report](../doc/performance/2026-10-16-lighting-p0-foundation.md) records repaired coverage and reruns.
- Implemented: repeatable hidden-GL audit tests plus actual viewer program reflection. The first physical-device report passes after the bump repair; remaining permutations and device coverage stay open. The old temporary probe and historical fragment-only counts are insufficient.

### Inspect actual linked programs

Record fragment and combined texture limits, maximum 2D dimensions, array layers, relevant uniform limits, GLSL version, vendor/driver and actual assigned sampler units. Account for the viewer's own `LL_NUM_TEXTURE_LAYERS=32` binding capacity. Link real representative viewer programs with their normal helper objects and indexed material offsets. Include legacy/PBR opaque, indexed alpha, material alpha, PBR alpha, direct glTF, avatar/skinned paths, sorted transparency and Exact OIT, with PCSS on/off, skin/hair helpers, fog/water, probes, SSR and mirrors as supported.

Record optimized-out samplers separately from live ones. Validate sampler types, unique incompatible bindings, uniform-array agreement and render-target completeness. A successful separable fragment link is not proof that a complete draw has a valid channel assignment. Check GLSL 330 and physical lower-capability devices; compiling a 330 shader on the RTX 5090 is not a test of a 16- or 24-unit device.

### Add focused diagnostics

Extend existing capture/debug mechanisms with requested/effective counts, occupied/valid slots, selected light identity, candidate score and rejection reason, fade, map dimensions/bytes, update age/reason, and per-main/probe-view work. Add capture-only counts/timing for projector versus directional cull, preparation, submission, depth raster, opaque resolve and cleanup. Avoid per-draw timing overhead in normal operation and synchronous GPU query readback.

P0-R7 now has paired probe evidence: keep main/post-main boundaries explicit for future changes. Extend the same ownership/lifecycle checks to mirrors, hero probes and other auxiliary views before accepting those paths; ordinary cubemap coverage is not a substitute.

For caching, distinguish maps that are resident, valid, dirty, actually rendered and reused; count validation/preparation time even on a hit. Record invalidation reasons, caster categories, texture/geometry publications, pending rebuilds, resolution migrations and late-frame changes. An age counter alone cannot explain whether a cache is correct or beneficial.

Use the existing PCSS debug view as the starting point for visualizing arbitrary projector slots and light influence. Keep the diagnostic readable: selected/rejected sources and their reasons are more useful than only a texture-grid display. Treat captured scene IDs as local diagnostic data; do not publish private scene/avatar information unnecessarily.

### Required scenes

Create or select controlled scenes only within the user's permitted in-world content/workflow. Capturing an existing scene does not authorize purchasing, uploading or modifying other residents' content.

Current coverage: the user-prepared three-projector platform with an animated avatar supplies repeated fixed-camera comparisons, measured camera handoffs/fades, ordinary probe reuse, mode/size cycles, fog/configuration checks and separate GL-debug validation. It does not substitute for the four/five/eight-light, material, volume and auxiliary-view cases below.

| Scene | What it resolves |
| --- | --- |
| Neutral room with four distinguishable projectors and a fifth competitor | Correct source identity, all indices, intensity/coverage ranking and handoff |
| Eight projectors with overlapping and disjoint beams | Scaling, receiver coverage, map cost versus screen cost |
| Bright narrow light versus large dim light, including offscreen emitters illuminating visible surfaces | Weakness of the old area heuristic; conservative coverage |
| Camera motion, camera inside a beam, light motion and fast camera cuts | Ranking stability, projection/bounds correctness, transition delay |
| Avatar, cutout foliage, layered glass and hair | Skinning, alpha casting, transparent receiver selection and OIT |
| Fog beams with few/no opaque receivers | Independent volume relevance and the current directional early-return hazard |
| Mirrors/probes, underwater views, material preview and large screenshots | Auxiliary view ownership and resource lifetimes |
| Static room plus animated crowd | Cache opportunity versus invalidation rate; CPU/GPU scaling |

## P1 Improve selection at the existing count

### First slice: shared eligibility and ownership authority

Implemented and validated, uncommitted: centralized hard source/policy exclusions and all ordinary projector receiver lookups. Run main-view retirement before generation early returns; clear pending nominations before deferred-lighting early returns. Only the main view may nominate, retire or advance ordinary owners; preserve eligible opaque probe reuse and the alpha path's existing no-cubemap-shadow rule. A zero/negative local-light count removes both owners and pending nominations and resets fades. Re-enable starts from fresh nominations. Production policy/transition tests cover invalid auxiliary owners; 26 live captures confirm zero/restore, mode cycling, sky-only retirement and unchanged handoffs. The [P1 report](../doc/performance/2026-10-16-lighting-p1-eligibility.md) separates source/native guarantees from sampled live evidence.

This is the first P1 checkpoint, not P1 completion. Keep current-frame candidate collection, positive cap reductions, deterministic ranking/hysteresis, time-only fades below open. Strict current-frame content validity is covered by the subsequent checkpoint; full cache/input-revision validity remains separate. Separate SSS/hair focused depth systems retain their current policy.

### Content-validity checkpoint (2026-10-17)

Implemented and validated in the bounded prepared scene, uncommitted: per-slot captured owner/frame/resource generation and immutable capture matrices, invalidation before main early returns and allocation/release, publication after depth flush, shared receiver lookup and PCF/PCSS validity mask. Auxiliary reprojection runs before directional early returns and uses captured matrices. This establishes the strict no-cross-frame-reuse baseline for P2/P4. Native policy/GLM and PCF/PCSS/alpha/cleanup GPU checks pass; Release and 15 prepared-scene GL-debug captures pass, including sky-only invalidation, map release/reallocation, handoffs, fog and probe snapshot invariance. Broader acceptance gates remain open.

Next, continue current-frame receiver admissions and selection below. The directional empty-point-cloud exit still suppresses projector generation; current validity prevents stale sampling but does not yet provide fog/transparent-only shadows. Late same-frame mutations require the later explicit input-revision/publication design. Do not infer cache safety from this frame stamp.

### Current-frame source/admission checkpoint (2026-10-17)

Implemented and validated in the bounded scene, uncommitted: `prepareLocalLights()` refreshes the nearby list once per main frame after main culling and before shadow generation, then records opaque admission. Deferred lighting and post-deferred lighting call the same guarded boundary as fallback; they do not refresh twice. `collectDeferredLights()` is the shared opaque query, preserving cap-before-filter semantics, distance-list order and probe light scaling while rejecting dead/type-disabled/HUD/non-finite entries. Main opaque submission consumes the prepared list. Auxiliary views and snapshots query their own frustum and do not replace main admission; tiled snapshots must not reuse a different main frustum from the same frame. Unlink/cleanup remove retained references. Diagnostics report preparation frame/currentness and admitted IDs, separately from shadow nomination.

Scope: display ordering, nearby-light preparation, opaque receiver traversal, unlink/cleanup, capture serializer/tests and docs. This deliberately does not move `generateSunShadow()` after `stateSort()` yet: sorting clears face-pool draw orders, so restoring only `sCull` would leave an invalid main draw state. Native tests cover caps -1/0/1/2, cap-before-filter behavior, repeated preparation, next-frame movement/source changes, probe isolation, removal/type/attachment policy and invalid numeric inputs. Positive shadow residency caps, alpha/fog union and scoring remain open, not accepted by opaque-list evidence.

Next connected work:

1. Extract alpha's draw-bound query once, preserving avatar extent caching and invalid-bound fallback to hardware lights. Include `GLTFSceneManager::render(Asset&, variant)`, whose skin/primitive bounds are currently computed inside submission; do not omit standalone glTF transparency or copy its bounds math into the selector.
2. Extract fog admission with its volume/ground intersections, eight-light/four-cookie limits and valid-projector filtering. Separate demand ranking from already-shadowed preference so selection is not circular; consume the same result in fog binding.
3. Prepare these receivers after texture publication and main sorting. Preserve both cull references and face-pool draw orders when generating shadows afterward; avoid a second full stateSort as an unexplained cost/workaround. Independently generate projector maps for transparent/fog-only demand.
Face-pool detail: `LLFacePool::resetDrawOrders()` clears `mDrawFace`; `LLPipeline` is already a friend and can preserve these lists in a scoped view-state boundary. Account for pools created during caster preparation and face lifetime during geometry rebuilds; restoring a saved pointer alone is insufficient. Validate terrain/tree/avatar face pools, not only prim receivers. glTF demand should traverse the same lit alpha variants (rigged/unrigged, single/double-sided, multi-UV), reuse `getGLTFAssetToAgentTransform()` and the exact primitive/joint-bound helper, and honor shader availability.

4. Compare the union/benefit diagnostics against actual receiver bindings before switching nomination from drawing to preparation. Then validate positive-cap retirement, deterministic ties/hysteresis and time-only fades. A local-light cap is a receiver admission policy, not automatically a projector-residency count: two distinct alpha receivers may each admit a different light at cap one. Retire sources absent from the complete active union; do not infer useless residency from absence in the opaque list alone.

### Selection policy

**Frame-order findings, 2026-10-17:** `display()` currently generates shadows before texture publication and main `stateSort()`. Before the source/admission checkpoint, the only normal `calcNearbyLights(camera)` call was in `renderGeomPostDeferred()`, after opaque lighting consumed the prior list. The checkpoint now refreshes it once before shadows and reuses opaque admission. Move/refactor the preparation boundary deliberately: establish current scene updates and receiver demand before shadow selection, reuse the resulting nearby-light snapshot instead of calculating it twice, and preserve texture streaming priority. `renderShadow()` changes the global `sCull`/draw state; moving generation after main receiver preparation must save/restore the main references and account for draw-pool mutations, as the focused depth paths already do. Do not simply move the call and assume state is preserved.

Alpha demand must use the same receiver bounds, six-light query and enabled/projector policy as the actual alpha paths. Fog demand must account for active volumes/ground fog, local/cookie limits and its existing preference for shadowed lights; separate demand from that preference to avoid circular selection. A shared preparation/query boundary is preferable to duplicated approximations that admit a different light set. Keep the first benefit estimate inexpensive and replaceable by later cluster coverage; defer elaborate heuristic tuning and wholesale receiver rewrites.

Build a current main-view candidate snapshot before projector shadow generation, after the necessary scene updates. Stop using `setupSpotLight()` drawing as the producer of desired owners. Preserve projected-texture streaming priority separately. Avoid invoking full `calcNearbyLights()` twice or relying on stale main-view sort results: explicitly place the collection step in the display flow and reuse it for later lighting where practical.

Respect the actual light set admitted by at least one active receiver path and the global local-light enable/count policy. A source omitted from opaque lighting may still matter to alpha or fog, but a source evaluated by no receiver should not reserve a shadow. Share the eligibility snapshot with consumers rather than allowing the shadow selector to invent a different unbounded illumination set. Initially record estimated cost separately from benefit; cost-aware selection can follow reliable per-light measurements.

The initial score should be an inexpensive estimate of **visible lighting benefit**:

```text
benefit = estimated visible receiver coverage
        × linear light strength
        × existing distance attenuation at relevant receivers
```

Coverage starts with conservative projected beam/radius bounds intersected with the view and coarse receiver bounds. Handle the camera inside a light and near-plane intersections explicitly. Reuse the existing projector-plane and receiver-bound math; do not perform a synchronous depth readback or an all-lights × all-triangles search. A visible light emitter is not required: offscreen lights can illuminate visible receivers. Preserve conservative candidates when receiver evidence is unavailable, including transparent/fog-only coverage.

Choose and document a bounded strength metric. Existing code offers luminance for skin/hair and peak RGB for alpha; compare saturated lights as well as white lights before deciding. Use existing SL attenuation instead of inventing a new falloff. Start without CPU cookie readbacks or guessed occlusion savings. Coverage and strength are proxies for benefit, not an exact estimate of how much of a light's illumination would be shadowed.

For stable ownership:

1. Discard invalid/dead/disabled sources, forbidden attachments/avatars and `[no-shadow]` immediately; an empty candidate set is a valid outcome every frame.
2. Rank eligible candidates deterministically by score and persistent object identity.
3. Retain an incumbent when a challenger is only marginally better. Start evaluation with the existing focused-light 1.25 multiplier as a reference, not a fixed final tuning value. Add an absolute floor so near-zero scores cannot sustain useless shadows.
4. Keep a retained light in its physical slot; rank order must not reshuffle depth ownership.
5. Fade ordinary score-driven replacement using elapsed time independent of camera velocity. Invalidity and cap reduction release immediately. Bound unusually large time steps.
6. Keep fading-out owners within the same cap. A replacement acquires a free slot, renders valid depth, and only then contributes shadow visibility. One slot cannot simultaneously hold two different lights' maps.

Add a mode 2→0→2 and resource-release regression based on the live baseline: disabled mode has no sampleable map even if a light record survives, and re-enable cannot publish that record until current depth exists. Use explicit resource generations/validity rather than checking only owner or fade. Keep this contract shared with later caching.

Do not add fairness round-robin that periodically replaces useful shadows merely to visit every light. Separate optional update fairness/age from which sources deserve residency. Do not add arbitrary author priority tags or a manual pinning UI in this phase.

**Files:** `pipeline.cpp/h`, `llviewerdisplay.cpp`, a minimal testable policy helper only if it prevents duplicating production logic in tests; reuse `llalphalightselection.h` principles and the existing native test pattern. Preserve `llvovolume.cpp`'s texture priority use.

**Acceptance:** two-slot output remains correct; stable ties independent of allocation/draw order; no duplicates; no stale nominations after zero local lights; deterministic 30/60/144 Hz transition behavior; no flash from a newly assigned uncleared map. Test selected/moving-light ordering, disabled/type-changed sources, removal/teleport, caps 0/1/2, and static-camera/camera-motion comparisons. Use a staged diagnostic comparison before changing the default score.

## P2 Prove storage and resource safety with two slots

**Complete (2026-10-17), uncommitted.** See the closure below and [validation report](../doc/performance/2026-10-17-lighting-p2-storage.md) for evidence, chosen tradeoff and coverage limits.

Implement equal-resolution projector layers in a 2D depth array. Initially render exactly the same two owners with the same projections/resolution/frequency as the reference path. Keep four directional maps separate. Bind the projector array once for comparison sampling and once for raw PCSS/fog sampling as needed; this targets a constant projector sampler cost.

Use a per-slot record containing owner identity, fade, valid flag, layer, captured light transform/projection and resolution metadata. Do not introduce a renderer-wide resource graph. Separate directional and projector matrix contracts where that removes incorrect six-entry assumptions, or retain an explicit shared bounded layout during the parity step. All helper objects in one linked program must agree on declarations.

**Resource work:** extend existing texture-type/binding and target ownership code only as required. Match GL binding caches and sampler cleanup; attach one layer for each depth render; clear new/inactive layers to depth 1; check framebuffer completeness; account for memory; restore framebuffer, viewport/scissor and previous state. A count of zero still needs complete compatible fallback bindings if the linked shader retains live array samplers; use a cleared minimal layer or an established equivalent. Validate dimensions, finite scale values and overflow-safe texel/byte calculations before allocation. Validate the depth-array format and comparison/raw sampling combination on target drivers. Ordinary fragment depth can address a layer without a geometry shader or an indirect draw rewrite.

**Failure behavior:** check the currently ignored `allocateShadowBuffer()` result. Construct a complete usable resource set before exposing it. On failure, release partial allocations, invalidate affected ownership, and fall back to a previously validated capacity/path or disable projector shadows with an explanatory status. Do not continue with incomplete maps or disable unrelated lighting effects silently. Account for temporary peak memory while old and new resources coexist. A Release build must enforce this behavior; assertions alone are insufficient.

**Compatibility:** query capabilities and linked-program resource use rather than assuming 32 units guarantees success. Preserve a validated two-projector path where needed. Array support in the API does not prove `LLTexUnit`, uniforms, previews and driver state are wired correctly. Add the currently missing 2D-array and 2D-array-shadow types to `mapUniformTextureChannel()` and test actual unit assignment, including indexed offsets. Verify global/per-program defines and source hashes select the correct cached shader variants.

**Files:** `pipeline.cpp/h`, `llrender.cpp/h`, `llrendertarget.cpp/h`, `llglslshader.cpp`, `llshadermgr.cpp/h`, `llviewershadermgr.cpp`, `shadowUtil.glsl`, `pcssUtil.glsl`, fog bindings/shader and preview overrides. See the current-state source map for exact entry points.

**Acceptance:** two-slot hardware-PCF and PCSS reference comparisons at subtexel positions, clamped edges, bias, thin blockers/receivers, high altitude and camera movement; no cross-layer contamination; old/new slot identity agrees; context loss/recreation, startup/reload, preview, probe and mode toggles pass. Measure actual program assignments and image parity before adding count variation.

## P3 Make the count variable and complete receivers

### CPU and view lifecycle

Generalize assignment/uniqueness using loops over the effective budget and stable records, replacing pairwise handoff logic. Update construction, release, removal, all lookup/upload loops, temporary view/projection arrays, cull-result storage and validity checks. Add enough distinct camera IDs for the validated capacity, and audit `NUM_CAMERAS` storage and per-view culling before reusing any ID sequentially.

Keep sun cascades, directional debug cameras, six forward lights and independent skin/hair budgets separate. Recheck source validity on each main frame, even with no deferred local-light draws. Isolate projector maintenance from directional empty-receiver early returns. Define local shadow distance explicitly; preserve current distance behavior for parity, then test decoupling it from `shadow_clip` as a separate change.

### Choose opaque visibility routing

Compare a minimal packed-pair reference against a reusable per-light scratch resolve/filter and, if justified, per-light visibility layers. Prefer preserving existing PCSS cleanup for the first complete implementation. Direct in-light sampling is an experiment only if it preserves acceptable quality; removing cleanup is not a like-for-like speedup.

If using packed pairs, resolve only active pairs, omit repeated directional/AO work for extra pairs, and route every spotlight to the correct pair/channel. Bind/rebind on every source transition including unshadowed lights and both spotlight variants. Preserve the original R/G directional/AO contract and prevent scratch read/write feedback. Mirror allocations and lifetimes in main/auxiliary/hero target packs where consumed.

If using reusable scratch, resolve one light, filter it, consume it, then reuse it. Bound work by the projected light influence but expand scissor regions for the filter halo. Clear the sampled domain so a previous light cannot leak into the next. Prepare derivatives/receiver planes before divergent branches where required. Store no later consumer's required data in scratch that has already been overwritten.

### Complete the consumers

- **Opaque legacy/PBR and both spotlight variants:** arbitrary valid shadow mapping, sun/AO preservation, skin/hair branches and SSGI outputs unchanged.
- **Sorted alpha and Exact OIT:** generalized shadow-index lookup in `bindAlphaProjectors()` and shared `projectorUtil`/`shadowUtil`; retain receiver-depth sampling and correct six-light selection. Include direct glTF and skinned variants.
- **Fog:** generalized matrix/layer mapping, validity and fading; complete sampler validation and cleanup. Retain its four projected images and eight local lights as explicit limits. Avoid a circular policy where “already shadowed” fog preference alone determines which sources can obtain a shadow.
- **Skin and hair:** ordinary surface shadow indices follow the new map system; focused entry/exit and density captures retain their own owners and budgets. Validate independent disabling and fallbacks.
- **Probes/mirrors/reflection views:** preserve deliberate reuse of main projector maps, view transforms and existing exclusions. Auxiliary views must not overwrite main nominations or captured metadata.
- **Water, preview, diagnostics and post-processing:** audit all shared shadow helper users; maintain preview neutralization, generalized PCSS debug and scratch lifetimes. Do not assume `deferredLight` remains shadow data after post-processing reuses it.

### Preferences and persistence

Add **Maximum shadow projectors** to the existing Shadows page with requested/effective status and capability explanation. Enable it only for a mode allowing projectors. Use existing saved controls, graphics preset collection, Default/Cancel and change callbacks. Test old saved settings missing the new key, out-of-range values, rapid edits, 2→4→2, zero, unsupported settings restored on another machine, restart, and failed allocation. Compile for a bounded capacity so normal count changes need not create a shader permutation for every number if the selected design permits it.

Update `FEATURES.md` and user-visible descriptions of fog/transparency limits when implementation begins; mark the feature in progress until validated and committed. Update MCP settings allowlists/metadata where the current bridge requires explicit support for a new control.

**Acceptance:** each of four lights produces a distinct correct shadow simultaneously; a fifth competes predictably; then test every supported cap through the experimental ceiling. Check unshadowed fallback, fading owners, all receiver types, light deletion/type changes and settings/resource transitions. Complete the build and validation matrix below before claiming feature completion.

## P4 Bound resolution and update cost

The scheduler answers three separate questions: which lights deserve shadows, which storage/quality each receives, and which depth maps need new work. A cached static light consumes residency and receiver-evaluation cost even when it needs no new depth render. Keep those costs visible rather than treating a cache hit as a free light.

| Slice | Scope | Gate |
| --- | --- | --- |
| P4a | Global projector memory/quality budget and automatic assignment | Fixed-resolution parity, allocation bounds, quality and transition tests |
| P4b | Capture records and diagnostic-only invalidation tracking | Forced-refresh comparisons identify all tested input changes; rendering still runs every frame |
| P4c | Reuse depth after current cull/sort/preparation | Correct output and measured saving after validation overhead, initially at two slots |
| P4d | Skip preparation for proven unchanged maps | Spatial invalidation covers entrants/exits and preserves preparation side effects |
| P4e | Optional measured work scheduling | Stable behavior under sustained overload, no stale shadows, separate CPU/GPU evidence |
| P4f | Optional static/dynamic split | Static depth reuse beats copy/merge, validation and extra-memory costs |

### Local storage and automatic resolution

Start P4a with one equal-resolution bank independent of window width and sun-map resolution. Given requested active count `N`, bank side `R`, and projector byte allowance `B`, use overflow-safe arithmetic to check the requested layers against hardware limits and `floor(remaining_depth_bytes / bytes_per_layer(R))`. Subtract other budgeted depth images before using that formula. Physical allocation may include explicitly budgeted reserve layers; active owners remain bounded by `N` and validated shader capacity. Use conservative format accounting and GL allocation checks; do not assume a portable free-VRAM query or infer a default from the research machine. Count fallback images, transition reserve and optional static-cache depth in the allowance. Track opaque screen-space scratch separately in the renderer's total memory accounting.

If the chosen quality cannot fit the requested count, the automatic policy can choose a lower preset tier before reducing effective capacity. Preserve an explicit quality floor so it cannot meet a number by creating unusably small maps. This is all local policy. Existing `RenderShadowResolutionScale` remains the reference/celestial setting; introduce the independent projector mode as an opt-in experiment before choosing migration/default behavior for existing preferences.

For mixed per-light quality, prefer a **two-bank prototype** before implementing a general atlas: one lower-resolution array and one higher-resolution array, with each slot identifying its bank/layer. Both resolutions are preset values; no authored per-light setting exists. Two banks require up to four projector bindings when both raw and comparison sampling are active. Re-run the full-program audit: the benefit is bounded binding cost as count grows, not necessarily fewer bindings than today's two projectors. Avoid adding more banks without measured need.

Example allocation, **not a proposed shipping default**, assuming four bytes per depth texel:

| Bank | Allocated layers | Side | Planned bytes |
| --- | ---: | ---: | ---: |
| Higher quality | 2 | 2048 | 32 MiB |
| Lower quality | 8 | 1024 | 32 MiB |
| Total | 10 physical layers | Mixed | 64 MiB |

With an active-light cap of eight, two high-quality and six low-quality maps use 56 MiB of that allocation; two low-quality layers remain available as transition reserve. They still consume memory. Spare low-quality layers do not guarantee that a high-quality destination is free. Bank capacities stay fixed between configuration changes; unused high-quality capacity cannot magically become additional low-quality layers. Compare the utilization loss with an atlas before committing to mixed banks. Merely shrinking the viewport inside a 2048 layer does not reduce its storage.

Automatic assignment proceeds as follows:

1. Build the P1 receiver-relevant candidate set and retain stable owners within the active cap. Keep benefit scoring separate from resolution demand.
2. Estimate required detail from conservative beam/receiver projection in the current **output** viewport. A first diagnostic can compare `quality_factor * sqrt(covered_pixels)` with the preset tiers. It is only a heuristic: a visible crop of a large beam, grazing surfaces, near-plane intersections and a camera inside the beam can underestimate required light-space texel density. Keep the previous/conservative tier in ambiguous cases; compare against projected receiver spans in light UV space before enabling this heuristic generally. TAA jitter alone must not change tiers.
3. Assign the high bank to the greatest visible quality benefit among lights needing it; maintain stable UUID ties and an incumbent advantage. Use different promotion/demotion thresholds and a minimum dwell interval. Thresholds are benchmark tuning, not protocol data.
4. Render a replacement into available budgeted storage before switching its published bank/layer. A still-valid lower-quality map remains usable during a quality-only upgrade. Defer an upgrade when no destination or work allowance exists. If a setting change removes storage, migrate within the new bound or release the affected shadow; do not pretend the old resource is still available.
5. Upload the **actual captured** dimensions/texel size per map to opaque, alpha/OIT, fog and debug consumers. Update the common `proj_shadow_res` assumption, PCSS footprints and alpha-stipple target width together. Recompute bias/filter scaling according to the existing shader conventions and verify appearance across tier changes. For two banks use explicit bounded sampler dispatch and a layer coordinate; sampler-uniform arrays have constant-index restrictions in [GLSL 3.30 section 4.1.7](https://registry.khronos.org/OpenGL/specs/gl/GLSLangSpec.3.30.pdf). Raw `texelFetch`/gather and `textureSize` helpers must use the selected array's layer and dimensions correctly.

A resolution change needs fresh rasterization. Increasing size and resampling the old depth cannot recover missing geometry detail. If moving between equal-size storage regions, copying depth is an optional later optimization with unchanged capture keys. Atlas alternatives additionally need stable placement, padding, bounded PCSS footprints and matching tile transforms.

### Cache record and validity rules

Extend the P2 slot record rather than creating a renderer-wide cache framework. The minimum conceptual data is:

| Data | Purpose |
| --- | --- |
| Owner UUID plus validated drawable lifetime and assignment generation | Prevent recycled slots/objects from inheriting a previous source's depth |
| Bank/layer, resource generation, actual dimensions and format | Identify the captured image and its sampling contract |
| Captured light view/projection, projection inputs and agent-origin epoch | Reconstruct receiver matrices from the same light-space image |
| Caster/input revisions, dynamic/unknown reasons and capture serial | Establish whether the image still represents current depth inputs |
| Validity, fade, desired tier, last rendered frame and last use | Separate missing/stale data, selection transitions and quality changes |
| Benefit and delayed generation/validation cost estimates | Diagnose policy and later schedule updates without conflating it with correctness |

The projection key includes actual rendered position/rotation, scale, FOV and radius, which affect the current origin/near/far/aspect calculations. Validate finite, usable projections and compare the actual capture inputs; do not introduce a movement epsilon that silently freezes small shadow motion. Color, intensity, focus/ambiance, falloff and cookie appearance generally change lighting/selection, not geometric depth; keep them out of a narrowly audited depth key. A change of projector type/eligibility still releases the owner. Material changes to the emitting object can independently affect its role as a caster for other lights. Begin with conservative invalidation where a shared setter cannot yet distinguish these cases.

Use a resource/policy epoch for origin changes, world replacement, shadow-caster visibility policy, incompatible shader changes and context/storage recreation. Invalidate all relevant records on those events before consumers can access them. No cache is persisted to a server or reused across a viewer restart.

| Event | Depth validity and action |
| --- | --- |
| New owner or recreated storage | Invalid until a complete capture succeeds; receivers use an unshadowed result |
| Proven unchanged capture inputs | Valid; retain depth and recompute receiver-space matrices |
| Light projection or relevant caster content changes | Invalid immediately; render again or do not sample this shadow |
| Desired resolution changes only | Existing image can remain valid at its captured resolution until replacement is ready |
| Ordinary selection replacement | A valid old owner's fade may finish while it owns storage; never attach its depth to the new owner |
| Deletion, disabled source, `[no-shadow]`, forbidden source or cap reduction | Release/invalidate immediately according to P1; no stale fade from forbidden depth |
| Unknown dependency, invalid bounds or lost mutation history | Fail closed to fresh rendering, or unshadowed output if work is withheld |

A clean exact cache has no arbitrary refresh deadline. A debug forced-refresh comparison can detect mistakes, but periodic refresh does not make missed invalidations correct. Deliberately showing an old moving shadow is a separate approximation and is outside the initial design.

### First cache stage retains preparation

P4b/P4c should initially retain each occupied light's `updateCull()`, `stateSort()` and necessary lazy geometry preparation. Separate preparation from depth clear/submission within the current `renderShadow()` flow without changing the skin/hair paths that reuse prepared lists for compatible captures. Then compare the prepared view with the inputs that generated its previous depth.

Build a conservative caster manifest from **all actual ordinary depth paths**, including volume batches, avatar/terrain/tree pools, masks/blends, rigged paths and direct glTF. Compare stable identities, depth-relevant transforms/material state and geometry/alpha-content revisions. Existing group dirty bits, a buffer pointer, a texture UUID or `mGeneration` alone are inadequate. A hash can accelerate comparison but cannot replace a collision-safe equality/revision contract. Bounds or membership changes that cannot be described reliably force rendering.

Start reuse with supported rigid geometry. If the light volume contains an unproven dynamic caster, continue rendering the whole map. Treat rigging/animesh, flexible geometry, hair deformation and relevant animated-alpha/media paths as dynamic until their specific revision paths are complete. This automatic classification does not require an author to mark objects static. Fresh preparation discovers new entrants and policy changes; the initial optimization saves clear/draw/raster work, not the retained cull/sort cost.

Use the [current-state dependency table](LIGHTING-SHADOWS-CURRENT-STATE.md#existing-dirty-flags-do-not-establish-cache-validity) as the hook inventory. Add depth-input generations at actual geometry/texture publication or mutation points, not only rebuild requests. Same-format texture replacement needs a content generation when it becomes visible to the render thread. Reuse existing face lists for ordinary alpha-texture users; cover direct glTF and in-place media separately or bypass caching for them. Avoid invalidating every shadow for unrelated opaque color/probe texture updates once coverage is proven.

Record the serial after preparation and before the capture's draw inputs are consumed. Mark valid only after successful submission with no intervening incompatible input change. Keep newer events dirty; do not stamp the end-of-frame serial onto an earlier capture. Preserve resource ownership without waiting synchronously for GPU completion; normal same-context command ordering handles later sampling.

### Skipping traversal requires spatial invalidation

P4d can bypass cull/sort only after the prepared-view cache is correct and profiling shows that preparation remains material. For the initial bounded light count, start with direct tests of changed conservative caster bounds against resident light frusta. Complexity is approximately changed bounds times resident lights; a new global spatial index is unnecessary at eight lights unless measurements disagree.

Every relevant mutation supplies the old and new bounds in a consistent agent-space epoch. Test both against the **full light capture volume**, not the main camera's visible set. A wall outside the eye frustum can cast a visible shadow. Insertion tests new bounds, removal tests old bounds, and changing a parent/bridge must cover transformed child extents. Motion inside one group must still notify. A previously empty light volume is a required insertion case.

A coalesced main-thread change list can carry reason bits and a monotonically increasing serial. Keep it bounded: overflow or an unknown old bound invalidates all affected candidate caches conservatively. Retain removals as bounds/identity values, not pointers to destroyed objects. Notifications from upload workers are published through the existing main-thread handoff. Validate finite bounds and use a generation/epoch to prevent comparing old-origin events against new-origin frusta.

Do not depend only on last frame's caster dependencies: they cannot discover a newly arriving object. Do not broadly regard `LLDrawable::isStatic()` as proof against material animation, alpha streaming or view-dependent LOD. Maintain a conservative dynamic-intersection check until those paths have reliable notifications. Only bypass traversal when membership, revisions, pending rebuilds and policy permit it. Audit skipped visibility, streaming, LOD and lifetime side effects before enabling this stage.

### Frame publication and receiver transforms

The current display flow permits image and geometry changes after shadows. Keep a per-frame validity publication immediately before projector visibility/lighting is consumed, after the relevant texture/main-sort work. If a late mutation invalidates a map, the correctness-first prototype masks it to unshadowed output for the remaining consumers and schedules a fresh capture. This is a deliberate possible quality cost; frequent late invalidations fail the visual gate. A later tested reordering or bounded final recapture can remove that gap. Do not add an unbounded repair loop inside rendering.

Mutations triggered by preparing another map must also be visible to this check. Withhold publication of a captured generation if its inputs changed again. Use a consistent validity table for opaque resolve, alpha/OIT and fog; prevent deferred and forward consumers from disagreeing about which generation is valid. Auxiliary views consume published records and recompute transforms, without replacing main-view ownership. Resource/scene changes after publication must invalidate bindings at a safe boundary; no worker directly mutates the table during submission.

For each consuming view compute `clip_to_texture * captured_projection * captured_light_view * inverse(current_eye_view)` and its PCSS inverse, with the existing high-altitude precision safeguards. Initially flush on agent-origin shifts. Cache only light-space depth: screen-space visibility/cleanup and receiver lookups run for the current view every frame. Preserve current camera/caster policies until deliberately changed and tested.

### Work scheduling and overload

P4c initially updates every new/dirty selected map, preserving current update quality. Exact caching opportunistically removes redundant work; it does not guarantee a frame-time ceiling. In P4e an optional target can limit additional generation work:

1. Retain valid cached maps without consuming a depth-update quota. Their preparation and receiver costs still count in performance reporting.
2. Rank required captures by visible benefit, retained ownership and time since a valid result. Use deterministic ties. Optional quality upgrades follow missing/invalid important shadows.
3. Admit updates within both a hard map-count cap and conservative predicted CPU/GPU generation allowances. Keep CPU submission/validation and GPU depth/resolve estimates separate; do not add overlapping durations into an asserted frame cost. New lights start with conservative estimates based on prepared geometry/category and resolution, not a zero-cost assumption.
4. When a new/invalid map is not admitted, keep the light illuminated but omit its shadow. Never sample stale depth to meet the budget. Fade-in can resume after a valid capture. Fade-out using stale depth is not an exact-cache policy.
5. If sustained demand exceeds the target, damp resolution/count changes over a measured window. Prefer a stable smaller set of regularly updated dynamic shadows over round-robin shadow flicker. Report sources whose single update exceeds the allowance; an age bonus cannot make their work fit. Avoid claiming fairness, complete shadow coverage and a hard time limit can all be guaranteed under arbitrary overload.

Use delayed, availability-checked GPU queries and bounded storage, following the pattern in `llviewerautomation.cpp` without turning capture recording into a prerequisite for ordinary rendering. Associate results with the light assignment/resource generation and actual dimensions that produced them; discard obsolete results after replacement. Start with capture-only cost estimates and a fixed policy before introducing an always-on controller. Sample selectively to limit overhead; never block the rendering thread waiting for a timing result.

This permits eight unchanged selected lights to need zero new depth renders, while eight moving lights may need eight. It does not avoid eight lights' receiver shadow evaluation. Lowering resolution mainly helps raster/storage cost; culling and many draw submissions can stay similar. Include those differences when deciding whether to lower resolution or active count.

### Optional static and dynamic depth

P4f is useful only when a map repeatedly contains expensive stable geometry plus a smaller moving population. A practical design keeps static depth per resident light, copies it into that light's ordinary combined depth target, then draws dynamic casters with the same projection and nearest-depth test. This produces one combined image for the existing receiver paths. An equivalent explicit nearest-depth merge is another candidate; taking the minimum of already-filtered visibility values is incorrect for PCSS blocker search and generally for filtering.

Static membership is inferred locally and revocable. When an object starts moving, invalidate the static image to remove its old silhouette before drawing its new dynamic silhouette. Its exit and return to the stable set need the same care. Light motion invalidates both portions. Include static-source texture/LOD/material changes, copy bandwidth, extra target storage and depth-format compatibility in the cost. Measure on rooms and crowds; postpone this slice when whole-map cache hits or cheaper geometry make it unnecessary.

### Cache and budget acceptance

Add narrowly scoped tests using production policy/GLSL, with a cache-bypass reference and frozen inputs where needed. Debug forced refresh compares freshly rendered depth against reused depth; compare final receivers as well, with matching PCSS sample phase and view. Expected quality-tier changes are evaluated separately from exact-cache parity.

| Case | Required result |
| --- | --- |
| Static rigid room, moving/rotating/zooming camera | Reuse where captured inputs remain identical; correct rebased receiver transforms; LOD/tier changes invalidate or migrate correctly |
| Caster enters/exits an empty or occupied light volume; deletion/region unload | No missing new shadow or persistent old silhouette; old and new bounds handled |
| Root/child/linkset interpolation, animated avatar at rest, animesh/flexible/hair | Update whenever rendered depth changes; unknown deformation bypasses reuse |
| Alpha mip arrival, same-ID content update, animated UV, media, alpha/cutoff/sidedness edit | Correct depth refresh even without object motion or a geometry rebuild |
| Terrain edits, vegetation LOD, direct glTF animation/local reload | Complete caster-path coverage or explicit conservative bypass |
| Hidden-selection, mouselook attachments, mute/friends/impostor/slow-avatar changes | Captured set matches the current policy; no forbidden stale contribution |
| Mutation after capture or during another view's preparation | New serial retained, invalid generation not published; no dirty-event loss |
| Reassigned layer, recreated drawable, resource resize, shader reload, origin shift, teleport | No cross-owner depth; valid state cleared or correct capture transforms preserved |
| Quality-only promotion without a spare high layer | Valid old quality retained; upgrade deferred without exceeding memory or active count |
| All lights dynamic, expensive new light, delayed timing results, budget reduction | Stable, visible overload policy; no blocking readback, stale depth or silent capacity overflow |
| Many unchanged maps with small on-screen beams | Validation and receiver costs reported; cache savings survive full-frame measurement |

Record per-reason invalidations, potential versus actual hits, skipped submissions, retained traversal cost, migrations, late invalidation gaps, allocated/peak bytes and CPU/GPU frame p95. Compare fixed quality and fixed total memory independently. A faster result achieved by losing required shadows fails parity; a deliberate lower-quality budget mode must be reported as that tradeoff.

## P5 Reduce submission only where measurements justify it

Re-instrument actual ordinary shadow draws/state transitions and compatible buffer groups at the new counts. Existing static/masked batching, skin palette reuse and inactive-hair setup skips already exist. The October 15 multi-bind experiment failed to improve timings; do not reintroduce it based on API-call count alone.

The larger route is an immutable shadow draw description after required scene/geometry updates, a serial per-view packet/list builder, then selective batching or worker list preparation. Preserve transforms, alpha cutoffs/textures, double-sided state, material differences, skin palettes, deformation and special capture IDs. Distinct vertex buffers and per-draw state constrain multi-draw; shared geometry storage is a separate cost. Keep GL submission on its owning thread.

Only add workers after serial caster/depth equivalence. Test object removal while jobs run, cancelled views, resource lifetime, main/probe views and dirty geometry. Record job overhead, waits, main-thread cost and full-frame p95. Reuse the existing work queue rather than adding another job system. Conservative light-frustum culling can be explored independently; eye-camera occlusion is not a valid substitute.

## P6 Improve many-light receiver coverage

Before replacing receiver selection, quantify cases where six local lights per alpha receiver or four fog cookies visibly omit important lighting. Prototype a common immutable light table and a clustered lookup used first by the affected receiver path. The existing deferred G-buffer can remain; a full Forward+ conversion is not required.

Compare CPU cluster construction against a capability-gated compute path. Include construction/upload time and small-scene overhead, not just fragment time. Use conservative 3D light intersections, a bounded per-cell/total index capacity, a defined overflow policy and diagnostics. Transparent fragments and fog samples must select by their own position; opaque depth-only tile bounds can exclude their lights incorrectly. Preserve classic/PBR falloff, projector focus/ambiance, emission, skin/hair and color-space behavior.

A cookie atlas/array is a separate prerequisite for many simultaneous projectors per receiver. Preserve image aspect, color space, streaming, mip/focus behavior, missing-image fallback and update lifetime. Variable-size images may require resampling or packing; evaluate visual loss and upload cost. Keep shadow residency indices independent of light-list indices and cookie indices.

**Acceptance:** cross-material lighting continuity in scenes beyond six relevant lights, sorted/OIT parity, volume/alpha depth correctness, no overflow-driven corruption, and a demonstrated full-frame benefit or an explicit measured quality tradeoff on representative devices. The original [clustered shading research](https://research.chalmers.se/publication/161725) is architectural guidance, not a viewer speedup forecast.

## P7 Broader lighting extensions

| Candidate | Benefit | Dependency and decision gate |
| --- | --- | --- |
| Point-light shadows | Occlusion for currently unshadowed omnidirectional lights | Budget faces/texels/update work; implement cube coverage, depth conventions, seam filtering and every receiver; do not price one point source as one projector view |
| Directional stability and contact quality | Less swimming/acne/peter-panning and stronger contact at current counts | Protect current warp, receiver-plane and altitude fixes; test cascade changes separately from projector work |
| Probe and indirect-light consistency | Better interior/material agreement | Neutral-scene comparison of ambient/probes/SSGI/AO; avoid double-counting or treating direct shadows as an ambient fix |
| Optional screen-space contact shadows | Small detail below map resolution | Offscreen/disocclusion fallback, transparent depth limitations and temporal stability; supplemental only |
| Better blended/colored shadow transmission | More plausible foliage/glass/cloth | A different visibility representation and compositing model; ordinary OIT is not sufficient |
| Area lights or new physical light units | New authored lighting possibilities | Explicit content/compatibility model; separate from preserving existing SL lighting |
| Virtual maps or ray tracing | Potential long-term scalability/quality | Backend, residency/acceleration, streaming, deformation and broad hardware support; no dependency for P3 |

## Validation matrix

Use production logic in small native tests and production GLSL in controlled hidden-context tests. Keep fixtures narrow and meaningful. Add tests for newly introduced branches and lifecycle behavior, not textual assertions that merely mirror array sizes.

| Layer | Required checks |
| --- | --- |
| Policy | 0/1/2/3/4 and all validated larger counts; ties; no duplicates; no stale owners; cap reduction; invalid/non-finite lights or projection parameters; missing cookie; frame-rate-independent fades; replacement without exposing old depth |
| Resource | Exact limits, below-limit fallback, failed allocation/partial cleanup, resize, rapid setting edits, reload/context recreation, device limits, stable binding cache and sampler types |
| Depth sampling | Every layer with unique depth patterns; PCF/PCSS; raw/comparison coexistence; edges, nonaligned UV, bias, steep slopes, thin occluders, far/near bounds, high altitude, disabled/invalid indices |
| Opaque resolve | Every pair/layer/scratch source; volume/fullscreen spot variants; distinct patterns; no sun/AO contamination; cleanup off/on; no feedback; transitions between shadowed/unshadowed lights |
| Receivers | Legacy/PBR, material masks/blends, direct glTF, terrain, static/rigged/avatar, sorted alpha/OIT, hair/skin independent captures, fog and water |
| Views | Main camera, probe and hero/mirror views, HUD/impostor exclusion, material preview, high-resolution/tiled screenshots and TAA/TAAU jitter |
| Persistence | Old settings, defaults, Cancel, preset save/load, restart, count/mode combinations and fallback status |
| Regression | Existing shadow batching/alpha submission, receiver selection/binding/bounds, PCSS, skin/hair, fog, OIT and relevant temporal tests |

Build with:

```powershell
cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2
```

The canonical output is [secondlife-bin.exe](../build-vc170-64/newview/Release/secondlife-bin.exe). If a compile fails after changing class layout in a header, discard the affected target's compiled objects and precompiled header before rebuilding, following [AGENTS.md](../AGENTS.md). Verify staged shaders/XML and a fresh full shader startup as well as live reload; an incremental link is not enough.

## Measurement protocol and release gates

Use the local Prism MCP for launch, remembered login, camera save/replay, screenshots and captures, following [viewer-mcp.md](../doc/viewer-mcp.md). Never request/read passwords. A direct capture starts without camera or graphics changes. Planned comparisons save the original camera/settings/environment, apply the fixed Midday environment, reapply it after restarts, verify sky metadata, and restore temporary changes afterward. Keep viewport and world-render dimensions identical.

Begin with 1200 warmup frames after a loaded-scene restart and 240 between already-warmed repeats, then at least three 1200-sample runs per variant; increase warmup when streaming or shader compilation has not settled. These are starting protocol choices, not a guarantee that a live scene is stationary. Prefer alternating A/B order where a same-build switch is available. Keep animation, streaming, exposure and background/foreground state recorded. Run separate night/interior visual checks when appropriate without mixing their timings into the Midday comparison.

Compare 0/1/2/4/8 **only where implemented**, keeping sun settings fixed. First vary count at fixed map resolution and filter settings; separately compare fixed total texels and proposed adaptive policies. Repeat with PCSS off/on and cleanup off/on to attribute cost. Include zero-projector controls so directional work and independent skin/hair captures are not assigned to projector cost.

Report per-run frame median/p95/mean, CPU projector cull/preparation/submission, GPU maps/resolve/filter, occupied and updated maps, actual resolutions/bytes, fallback state and identical-camera visual checks. GPU scopes are inclusive and must not be added. CPU/GPU intervals overlap; subtracting them is not a utilization measurement. Short captures are smoke tests only.

Every measurement session gets a dated report under `doc/performance/` with build/source and executable identity, scene/camera, complete relevant settings, sky metadata, viewport, warmup/sample counts, raw artifact links and limitations. Synthetic tests and live performance must be labeled separately.

Release gates:

- **Correctness:** no missing/cross-wired shadows, invalid resources, stale-map flashes or new receiver inconsistencies in the accepted matrix.
- **Compatibility:** two-slot fallback and complete programs work on the tested hardware tiers; untested platforms stay explicitly unverified.
- **Cost:** publish the measured marginal cost of additional slots. For equivalent two-slot output, require no repeatable regression beyond run variability; an initial review trigger of 5% frame p95 regression can flag investigation but is not a universal noise threshold.
- **Quality:** judge selection using captured selected sets and visible receiver coverage; judge transition/caching in motion, not only stills. More FPS obtained by missing a required shadow fails the quality gate.
- **Delivery:** update settings/UI/docs and `FEATURES.md` together; mark work in progress until its evidence is recorded. Do not promise an eight-projector shipping cap before these gates pass.

## Decisions still requiring evidence

| ID | Working preference | Evidence that settles it |
| --- | --- | --- |
| D1 Depth storage | Equal-size array layers; retain four-texture route as fallback | P0 full program audit and P2 real-driver parity/integration |
| D2 Opaque visibility | Preserve filtered visibility; compare packed-pair reference with bounded scratch | Matched quality/cost at 2/4/8, beam overlap and full-screen coverage |
| D3 Resolution and memory | Chosen: equal-resolution bank, 2048 ceiling, automatic count scaling, 64 MiB; 0 restores window matching. Mixed banks require measured benefit | Native monotonic count/memory/failure/transition checks and staged controls; new defaults still need live quality/performance tuning |
| D4 Shipping count | Default 2; prove 4, explore 8 | Complete receiver matrix and repeated full-frame costs |
| D5 Selection metric | Coverage × linear strength × existing attenuation, deterministic retention | Bright-small/dim-large, saturated, fog-only and camera-motion scenes |
| D6 Temporal policy | Full updates first; prepared-view exact reuse before skipping traversal or imposing an update cap | Complete depth-input revisions, late-event handling, validation cost, hit rate and animation/streaming stress tests |
| D7 Many-light receiver path | Keep current selector until its limitations are measured | Alpha/fog coverage failures plus cluster construction/shading benchmarks |
| D8 Hardware scope | Preserve existing compatibility paths | Physical NVIDIA/AMD/Intel and relevant macOS/OpenGL results; no inference from one high-end GPU |
| D9 Mixed resolution storage | Two fixed array banks before a general atlas | Bank utilization, transition headroom, full-program sampler counts versus atlas padding/filter complexity |
| D10 Cache publication boundary | Late dirty maps become unshadowed until refreshed in the first prototype | Frequency/appearance of late updates; whether safe reordering or a bounded final recapture is necessary |
| D11 Static and dynamic split | Mode 4 prototype implemented after animated skybox inputs blocked whole-map reuse; keep opt-in until net gain is measured | Classified draw share, additional depth bytes, copy/merge and validation cost, correct membership transitions |

## Next implementation slice

P1 source eligibility, current-frame opaque preparation, shared alpha/glTF/fog/hardware queries, safe post-sort scheduling and receiver-union nomination are implemented. The teleport draw-record lifetime repair passed the user's actual teleport retest. Union selection passes six native suites, Release and eight fixed-Midday GL-debug captures / 1,920 frames, including cap changes, hardware fallback, fog and camera cuts. Dedicated standalone glTF/Linden-tree live coverage is waived by the user for this stage, not verified; broader scene and dynamic face-pool coverage remains open. The earlier ground hang did not recur after the repair, but its original cause lacks a captured stack.

Retention/time-only fades and the first receiver-benefit comparison now pass their bounded checkpoints. The comparison rejects enabling the new default yet: conservative unknown receiver bounds dominate. Next improve the prepared receiver evidence and near-plane/beam coverage, define explicit treatment of unknown coverage, and rerun staged scoring comparisons. Peak versus luminance remains undecided; do not tune multipliers to hide missing receiver data. Preserve physical slots, immediate hard/demand exclusion, current-frame depth validity and main/probe ownership. Capacity remains two; storage expansion and cache activation retain their own gates. See the [union report](../doc/performance/2026-10-17-lighting-p1-union.md) for exact evidence and limitations.

The first caching experiment is P4b at the existing two-light count: identify the complete prepared caster inputs, record mutation/late-change reasons, and compare would-be cache hits with forced depth refresh while still drawing every map. P4c enables depth reuse only after that evidence passes. Do not combine initial cache activation, mixed resolution and a strict update quota in one comparison; each changes a different correctness or quality contract.

Research decisions recorded 2026-10-16: all budget/quality assignment stays client-side; automatic per-light tiers are permitted; count, allocated storage and update work remain separate; prepared-view reuse precedes full traversal skipping; invalid maps never remain sampleable merely to satisfy an update limit. No renderer implementation or live cache-performance claim accompanies these decisions.

After each milestone, update its status with the commit/build and validation report, revise the current-state description to match implemented behavior, and record changed decisions in a dated note here. Keep future ideas conditional rather than expanding every experiment into a mandatory renderer rewrite.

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

### MCP environment prerequisite (2026-10-17, in progress)

By user direction, scoring/retention/time-only fades are deferred until after a Codex restart. First add viewer MCP environment inspection and local preset/shared/original restoration, eliminating desktop input for Midday. The implementation retains the original local environment instance/selection, detaches it before changes, guards asynchronous loads with request generations, and blocks capture mutation races. Production lifecycle fixtures, 19 MCP tests, capture regressions, Release and MCP-only live validation pass. Midday start/end metadata, all presets, active-capture rejection and both restoration paths were verified; 152 settings unchanged. See [environment report](../doc/performance/2026-10-17-lighting-mcp-environment.md). Ready for Codex restart using the lighting worktree MCP configuration, then resume scoring/retention/time-only fades. Separate reviewer stays paused. No selection/fade changes in this prerequisite.

### P1 retention and time-based fade checkpoint (2026-10-17, in progress)

This bounded slice establishes stable transitions before the plan's staged receiver-benefit score comparison. The default score remains projected area. Resident owners receive a 1.25 ranking multiplier; sub-one-pixel raw priorities are excluded before the multiplier; ties remain UUID-deterministic. Retained lights stay in their physical slots. Still-admitted ranking losers fade out, replacements start at zero, and sampling still requires current owner/frame/resource depth. Source invalidity and complete demand loss release immediately.

Projector fades now advance by elapsed seconds (one unit per second), clamped to 100 ms per main frame. Invalid/negative intervals advance zero. A frame stamp excludes repeated main submissions and snapshots; probes remain read-only. Camera velocity is no longer read. Native production checks pass marginal/material challenger thresholds, fixed slots, duplicate submissions, 30/60/144 Hz fade-in/out/replacement, invalid intervals, snapshot/probe isolation and existing eligibility/content validity. Release and eleven fixed-Midday GL-debug captures / 3,600 frames pass, including 6,620 fade recurrence checks. First 60-limit forward replay: one new owner, 59 intermediate fade frames; later replays retain owners. Native tests cover full 30/60/144 Hz fade-in/out/replacement. All 152 graphics values, camera and Shared Environment restored via MCP. See the [retention report](../doc/performance/2026-10-17-lighting-p1-retention.md). Reviewer remains paused; self-review only. Receiver-benefit scoring is deliberately not enabled without the plan's diagnostic comparison.

### P1 receiver-benefit comparison (2026-10-17, in progress)

Capture-only benefit evidence now follows actual opaque/alpha/glTF/hardware/fog admission, without changing default ranking or texture streaming priority. A native estimator intersects radial/coarse receiver AABBs, conservatively rejects projector planes, clips to the view, and treats near-plane/camera-inside boxes conservatively. It compares bounded peak RGB with Rec.709 luminance using linear light color and shared existing SL attenuation. Unknown opaque/ground-fog bounds remain explicit fallbacks. No guessed depth/occlusion or cookie reads. Evidence has independent per-frame/capture limits and omission counts; offline comparison rejects incomplete frames, uses max contribution to avoid duplicated-draw inflation, and exposes fallback dependence. Max aggregation can underestimate disjoint receivers; coarse boxes can overestimate actual lit surfaces. This is comparison evidence, not a new default.

Native estimator, brightness/color comparison, truncation/duplicate/fallback checks, alpha-selector brute-force regression, admission/hardware and existing shadow/capture suites pass. Release and MCP-only live validation complete: twelve fixed-Midday GL-debug captures / 660 frames, all complete, no admission/selection/content-validity errors and 1,158 passing fade recurrence checks. Actual paths observed: opaque, alpha, hardware, ground fog and volume fog; standalone glTF remains live-unverified. Peak/luminance change selected sets in 391/549 frames and disagree in 159. Fallbacks affect peak selection in 570 frames; near-plane/full-radius bounds dominate much of the estimate. This does not establish better visual choices. Decision: retain current default, improve receiver evidence before enabling benefit scoring. All 152 graphics values, camera and original Shared Environment restored through MCP. [Report](../doc/performance/2026-10-17-lighting-p1-benefit.md). Reviewer remains paused (self-review). Governing architecture directive: if fallbacks dominate, repair receiver evidence rather than tuning a misleading score into production.

### Receiver-benefit refinement required by the comparison

1. Extend prepared main-view receiver evidence with useful conservative opaque receiver bounds/coverage and ground-fog relevance. Reuse actual lit submission/admission data; do not infer opacity from the alpha union or add a second unbounded light set. Respect the repaired draw-record lifetime and auxiliary-view ownership contracts.
2. Share projector clipping with receiver selection and tighten intersecting beam/view bounds, particularly near-plane cases. Evaluate a bounded screen-space coverage union or tile maximum so duplicate draws do not inflate benefit and disjoint receivers are not collapsed to one maximum. Measure collection cost independently of serialized diagnostics.
3. Represent unknown coverage explicitly through selection policy. Preserve conservative candidates without pretending missing distance/coverage is measured full-screen benefit. Keep eligibility, coverage confidence, strength, retention and depth validity separate.
4. Repeat diagnostics and then compare rendered choices using bright-narrow/dim-large, saturated, offscreen-emitter, alpha/fog-only and camera-motion cases. The current three-projector platform demonstrates peak/luminance disagreement but has no known opaque-receiver contribution. A different selected set is not acceptance. Only then switch default scoring; capacity/storage/caching remain separate phases.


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


### Concrete P1 closure work after intersection validation

1. Replace capture-driven scoring with a typed, main-frame-owned benefit accumulator. Cache source projection/planes/color once, canonicalize shared receiver bounds, and keep LLSD emission downstream and optional. Do not make automation state a renderer dependency. Preserve prepared-view lifetime and probe/snapshot isolation.
2. Bound expensive intersection work using inexpensive conservative contribution bounds and a deterministic evaluation budget; cache repeated source/receiver pairs within the frame. An exhausted budget must publish incomplete confidence and retain the established whole-frame selection, not label unvisited receivers empty. Validate the collector without serialization, and measure it separately from capture overhead.
3. Evaluate bounded screen-tile maxima against the current max-receiver policy on duplicate, overlapping and disjoint receivers. Preserve per-tile attenuation/strength association; do not multiply independently maximized factors. Choose the simplest policy with demonstrated scene benefit and acceptable cost.
4. Drive a temporary rendered comparison through this same production collector (peak and luminance), preserving UUID tie-breaking, 1.25 retention, same physical slots and time-only fades. Compare bright/narrow versus dim/large, saturated, offscreen-emitter, alpha/fog-only and motion cases. Keep unknown/incomplete-frame fallback explicit in telemetry.
5. Select/document the accepted metric, integrate it at final receiver-union nomination and rerun policy/lifecycle/GPU and live regressions. Only then mark full P1 complete. Broader P0 device/scene gates remain separate, and user-waived live cases remain unverified.

This is implementation work, not a request for additional permission. The measured exact-collector overhead is a concrete architecture constraint; avoiding that cost requires reorganizing collection, not weakening validity or hiding missing coverage.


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


## P3 bounded capacity and remaining receivers (2026-10-18, in progress)

- Projector camera range is eight independent IDs; focused hair/skin and water remain disjoint. The camera range supplies the CPU maximum and shader compilation capacity. Four sun matrices precede up to eight projector matrices; initialized identity state prevents undefined unused transforms.
- Array allocation accepts 0–8; legacy allocation/commit stays at two. Default remains two and the development setting remains nonpersistent. Diagnostics report the effective backend ceiling rather than the size of the legacy target array.
- Shared surface PCF/PCSS/ordinary SSS helpers use the global projector index and validity mask; alpha and glTF inherit this shared contract. Fog uses the same global matrix/layer index without altering its independent four-projector/eight-light admission budget. Sampler binding remains four directional textures plus the existing projector binding contract, not one sampler per layer.
- Opaque pair resolves deliberately keep six local matrices and remap their selected two layers; ordinary binds reset the layer base. This preserves the previous packed-pair work and avoids duplicating receiver logic.
- Milestone checks: Release build; deterministic allocation/fallback/shrink/grow; ownership/diagnostic regressions; production GLSL 330/430 layer isolation/validity; fog eight-layer routing; MCP shader audit and higher-capacity smoke if the live scene permits. No broad unrelated suites.
- Remaining P3 gates: distinct four-shadow/fifth-competitor scene acceptance, expanded debug/preferences, and warmed 4/8 packed-pair versus reusable-scratch comparison. Default-budget and legacy parity must remain intact. No caching or automatic resolution policy in this sprint.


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

## P3 closed (2026-10-18, uncommitted)

**Previous checkpoint (2026-10-18, uncommitted): P3 scoped implementation complete.** The 0–8 array budget (default two; legacy ceiling two), receiver routing, preferences and diagnostics are implemented. Final Release passes 600 detailed fixed-Midday frames, seven independently inspected projector shadows plus neutral unused slot, and a 266-program audit. A real reusable-scratch implementation was compared over 12,000 warmed samples across two scenes, then removed: packed pairs retain quality with lower measured cost. All 156 settings, the user's platform camera and Shared Environment are restored. Preferences UI interaction/persistence and another GPU/driver remain release follow-ups by explicit user agreement; source deletion/type coverage is production-native, not live object editing. Next: P4a independent projector resolution/memory budget. [Closeout evidence](../doc/performance/2026-10-18-lighting-p3-closeout.md). Earlier checkpoint narratives below are historical.

The final diagnostic selector preserves pair choices 0–3 and adds individual slots at 4–11. Production readiness, fade and neutral fallback remain shared. Native eligibility/removal/type tests pass; no server objects were edited. The final captures are smoke/attribution checks, not a new optimization benchmark. Release follow-ups cover Preferences interaction (including Cancel/Default and saved-budget restart) and another GPU/driver; this is scoped phase completion, not universal content/device certification. P4a begins separately, with fixed-resolution parity and memory accounting before caching.

## P4a equal-resolution budget foundation (2026-10-18, in progress)

The first slice adds session-only experimental controls: `RenderProjectorShadowResolution` (0 preserves viewport/sun-scale behavior; positive values request an independent 256–8192 pixel bank) and `RenderProjectorShadowMemoryMB` (1–1024 MiB, initial 64). They are available through Debug Settings and MCP. No default quality migration or mixed banks in this slice.

One production policy chooses a shared side/count, halves requested detail until the count fits, then reduces count only at the 256-pixel floor. Hardware texture size and backend capacity remain bounds. The allowance includes neutral fallback depth and replacement overlap; old projector storage is released before replacement when both cannot fit. Failure after that release yields unshadowed output, not an over-budget retained map. Sun, focused maps and screen-space visibility remain separate costs. Actual captured target dimensions already feed the shared receiver uniforms, alpha stipple and capture records; these contracts are retained.

MCP reports requested resolution, depth allowance, actual allocation including fallback images and the last attempted transition peak. Preferences status reports actual allocated maps/size. Existing defaults remain unchanged; no new preferences layout or server metadata. Production allocation/lifecycle tests pass, including 64→1 MiB shrink, count reduction, resize failure and viewport independence. Release/live validation pending. Architecture directive: budget compliance is enforced during replacement, not merely on the final bank. Reviewer remains paused; self-review only.

### P4a milestone validation and self-review

**P4a first milestone validated (2026-10-18, uncommitted).** Opt-in equal-resolution projector budget, peak-aware replacement and matching-bank reuse pass native tests, Release, 1,260 final-build detailed frames and a 266-program audit. Estimated depth storage at eight layers falls from ~361 MiB at 3440 to ~32 MiB at 1024; this is a quality tradeoff, and concurrent-game timings show no established FPS gain. All original settings/camera/Shared Environment restored. Defaults remain unchanged. Next: broader quality/dense-scene evaluation and default/preference decisions before closing P4a; mixed per-light assignment and caching remain later work. [Report](../doc/performance/2026-10-18-lighting-p4a-budget.md).

Live isolated diagnostics exposed unnecessary matching-bank replacement during snapshots under a tight overlap budget. Fixed storage reuse preserves texture and owners; production array/legacy regression cases and final live snapshots pass. Budget accounting reserves neutral fallback depth and counts old+new storage during real replacements. Explicitly releasing an old bank when it cannot coexist is safe but may reset selection/fades during quality changes; seamless mixed-tier migration is later work. Initial startup geometry was still streaming in one reference image; settled-scene normal and isolated parity captures supersede that visual comparison. No claim of bitwise parity or universal low-resolution quality.

### P4b next implementation boundary after content/depth validation

The measured seven-map platform has three identical fresh-depth maps despite changing broad prepared metadata; four maps change every sampled frame. Use these as positive/negative fixtures for a submission-time caster manifest. Extend the shared ordinary-depth draw paths to record the actual rigid geometry, transform/material and bound alpha-content revisions consumed, including insertion/removal and lifetime. Keep avatar/animesh/flexible/hair and unproven pool/direct-glTF paths explicitly unsupported until covered. Do not classify a map from the light's motion alone or infer static output from a global mutation counter.

Replace the diagnostic global late-activity indication with dependency-scoped publication at the receiver boundary, retaining newer mutations after capture. Track material/media binding overrides, policy/shader epochs and direct GL writes before considering a map reusable. Then test controlled geometry/alpha changes plus frozen-state forced refresh and final receiver equivalence. This sprint's oracle compares consecutive fresh maps only; it does not close that gate. P4c stays disabled.


### P4b spatial journal and deformation inputs (2026-10-18, in progress/uncommitted)

Added a bounded 4096-event membership journal and per-projector clip-volume AABB queries. Static world-space removals and texture-only changes carry bounds; unknown/local/deforming bounds, queued moves/rebuilds, origin shifts and journal gaps invalidate conservatively. This is selective where bounds are proven, not complete spatial selectivity: publishing resolved old/new movement bounds remains open. Capture-time and late diagnostic gates use the same query.

Submitted records now include immutable uploaded uniform arrays/matrices, joint palettes, tracked hair-guide compute/upload revisions, and glTF node/joint/material UBO revisions. Missing palettes or active hair transforms remain unknown. Nonfinite float payloads fail the observation gate; unobserved uploads and scalar overwrites discard old array observations. glTF buffer mutations contribute to the existing geometry/deformation late counter. Diagnostics allocate glTF snapshots only while observing.

Native dependency, submission, content revision, texture binding, diagnostic and depth-readback checks pass. Release build and 420 final MCP frames pass, with 2,639 fresh-depth comparisons and zero unknown deformation/binding draws in this scene. All 160 settings, camera and environment restored. Zero-radius hair bypass was added after live diagnostics exposed unnecessary dependencies. Every interval still had conservative membership invalidation, so dynamic old/new bounds remain the next step; no reusable-key or FPS claim. Active-hair/standalone-glTF live acceptance remains open. Self-review only; reviewer remains paused. Cache reuse stays disabled. Outstanding proof includes complete dynamic-bound publication, raw GL/sampler/raster policy, active-hair/glTF live coverage and frozen-state forced-refresh/final-receiver equivalence. See `doc/performance/2026-10-18-lighting-p4b-spatial.md` for this sprint's validation status.


## P4b queued movement and old/new bounds (2026-10-18, in progress/uncommitted)

Movement ownership now lives on the drawable, rather than in a pointer-keyed external table. Repeated queueing coalesces into one pending transaction. Pending movement invalidates conservatively even when a capture cursor is newer than the original event. Authoritative publication resolves the retained event when still present and appends a completion event, so captures made during movement are invalidated too. Queries test both old and new bounds; no destination-only check can miss a caster leaving a light. Ring overflow, missing previous bounds and origin shifts stay conservative. Destruction releases pending ownership and publishes removal.

Publication points: volume face bounding-box generation, non-volume spatial update, avatar bounding-box override and spatial-bridge rebound. Ordinary bridge envelopes provide agent-space moving-linkset bounds; static unrigged volume bounds are known. Avatar/attachment/animesh and unresolved local-space bounds remain unknown rather than treating culling proxies as complete deformation envelopes. Volume partition movement does not reopen a transaction after geometry already published. Group rebuild/insert/remove uncertainty remains conservative; this does not claim all dynamic invalidation is spatially resolved.

Native movement tests cover entry/exit, distant exclusion after completion, coalescing, captures during pending movement, origin changes, overflow and destruction. Submission/capture regression checks pass. Release and 420 MCP frames / 2,640 fresh-depth comparisons passed. Pending movements briefly reached three and returned to zero; zero unknown deformation draws, 420 conservative unknown texture-binding observations. All 160 settings, camera and environment restored. Every interval still had membership invalidation, so no cache-hit/FPS claim. Controlled live moving-caster and cross-partition/region acceptance remain open. [Evidence](../doc/performance/2026-10-18-lighting-p4b-movement.md). New MCP field `caster_pending_movements` reports outstanding movement ownership; it is diagnostic-only and reuse remains disabled. Self-review only; reviewer remains paused.
