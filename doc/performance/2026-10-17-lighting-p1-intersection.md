# P1 beam/receiver intersection and unknown coverage — 2026-10-17

Status: coverage refinement built and validated, full P1 still in progress, uncommitted; self-review, separate reviewer paused. Worktree `E:\BoxxyViewer-Lighting`, branch `codex/lighting`. P1 is not declared complete by this checkpoint.

## Architecture and implementation

The opening plan/current-state summaries and P1 milestone table now reflect validated receiver-union selection, depth validity, retention/fades and coverage work. Historical entries remain explicitly historical.

Geometry version 3 computes a convex receiver/radial-box intersection with shader-compatible projector half spaces and all six view planes, using fixed-capacity polygon faces and generated clipping caps. This handles a narrow beam fully contained in a receiver and intersections outside the view. Perspective bounds and closest enclosing-box attenuation derive from that intersection. Invalid geometry/overflow stays invalid. Half spaces expand by a small numerical tolerance; no sampled points substitute for intersection. Bounds are still conservative projected rectangles, not actual visible/shadowed surface area. Duplicate/disjoint receiver aggregation remains a maximum.

Projector-plane construction is shared with alpha receiver selection. Texture X/Y are in [0,W], near Z and positive W are required; radial cutoff supplies the far bound (no erroneous Z<=W test). Existing fallback hemisphere selection is retained.

Unknown coverage now distinguishes missing bounds, storage budget and unsupported face pools. The offline `coverage_policy` preserves the existing whole-frame ranking when relevant unknown coverage or incomplete evidence exists; complete known-only frames can compare benefit. It neither promotes unknown upper bounds as measured benefit nor silently removes their lights. This policy remains diagnostic-only.

First live captures identified the residual unknowns as face-pool geometry. Source audit: `LLVOSurfacePatch::updateSpatialExtents` constructs agent-space position/scale bounds (including flat-land padding); `LLVOTree::updateSpatialExtents` uses agent-space render position, scale/billboard envelope and rotation. Their deferred submissions apply region matrices to region-space buffers. Final collection consumes their existing drawable culling bounds only for submitted nonempty buffers. Other face-pool types still remain unknown. No new borrowed-pointer lifetime. Tree bounds remain a coarse existing culling envelope, not triangle-accurate foliage coverage; dedicated live Linden-tree acceptance remains unverified.

Identical opaque receiver bounds across passes/material batches are deduplicated before expensive clipping. Maximum-based benefit is invariant to those duplicates; receiver counts now represent unique opaque boxes plus the known-empty seed. Terrain/tree bounds are collected into the existing capped vector.

## Native validation and build

Ten targeted suites pass: benefit geometry, offline confidence/comparison, alpha selection, opaque traversal, alpha bounds, receiver admission, capture serialization, shadow validity/fades, hardware admission and alpha binding. Narrow beam coverage has an analytic expected value; plane permutation/scaling, planar receiver, camera-inside/near-plane, invalid planes and offscreen intersections pass. Alpha selection includes 5,000 brute-force comparisons and 1,000 GLM transforms. Final traversal fixture covers terrain/tree buffers and deduplicated boxes; it supplies producer bounds via adapters rather than executing terrain/tree generation.

[Test log](../../output/lighting-intersection-2026-10-17/tests.log). The exact clipping native microbenchmark was approximately 3–5 microseconds/query on this machine; not a viewer performance claim.

Release command: `cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2`. Initial build SHA256 `ad9b477bad2642cd7af3c86f65fe5f366f3fe8b9a79246caf3199e88d6161c6b`; [build log](../../output/lighting-intersection-2026-10-17/build.log). Shared helper/header edits compile without a class-layout change or compile failure. Final bounds/deduplication build is recorded separately below.

## Live protocol and intermediate evidence

MCP only, GL debug checks, remembered login, verified fixed Midday, viewport 3440×1369. Same skybox/platform/west poses and 24-step replay as the prior coverage checkpoint. Shadow resolution scale was already 1 on entry (previous session 2), so GPU/frame comparisons against the previous checkpoint are not controlled. Other 152-setting comparison values matched. User gaming may contend for resources.

First matrix: 13 captures / 720 measured frames; skybox 1200 warmup/60 samples, caps 0/1/2/4096 each 60/30, hardware and three fog cases each 120/60, platform 600/60, motion 120/120, west and return 120/60. Three additional alternating diagnostic-off/on pairs each use 240 warmup/240 measured frames at the same restored skybox camera. These are bounded collection-cost checks, not the longer optimization acceptance protocol. Both variants retain CPU/GPU instrumentation; delta includes all shadow diagnostics/serialization, not geometry alone. At this bound the row budget remains complete for diagnostic-on captures.

Initial median `lighting.receivers` milliseconds, off/on: 0.1035/2.8042, 0.1041/2.7654, 0.1047/2.7691. This demonstrates a material collection overhead and rules out simply enabling this diagnostic loop as the production selector. Final deduplication measurements follow. [Initial capture manifest](../../output/lighting-intersection-2026-10-17/v1-capture-plan.json), [invariants](../../output/lighting-intersection-2026-10-17/v1-validation.json), [comparison](../../output/lighting-intersection-2026-10-17/v1-comparison.json), [full session](../../output/lighting-intersection-2026-10-17/session.log).

## Final validation

Final Release SHA256 `d9fd2b8f4d1b1ce0f800dbcf433af2d2eb3b6b7b62fc57994a90f18aa3dbe47e`; [successful build](../../output/lighting-intersection-2026-10-17/build-final.log). The final matrix repeats all 13 cases / 720 frames (initial skybox warmup reduced to 600; all other sample/warmup counts unchanged), plus three 240/240-frame on/off pairs. Across both builds: 26 functional captures / 1,440 frames and 12 cost captures / 2,880 frames, 4,320 measured frames total. Final capture evidence below is authoritative for the final binary.

All final functional frames are complete at fixed Midday, 3440×1369, with zero admission/selection/depth-validity errors, zero dropped evidence, no auxiliary mutation and 1,277 passing fade recurrences. Maximum queries/frame: 589. No unknown opaque rows remain in these final captures. Hardware fallback remains explicitly unknown in its disabled-receiver-selection case (60 frames). The conservative policy retains baseline choices in those 60 frames.

| Final capture | Frames | Peak differs | Luminance differs | Unknown-policy frames | Raw artifact |
|---|---:|---:|---:|---:|---|
| final-skybox | 60 | 60 | 60 | 0 | [JSON](../../.logs/viewer-mcp/20261018T011717Z-profile-8cbd9c8e.json) |
| final-cap0 | 30 | 0 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T011721Z-profile-d541e01b.json) |
| final-cap1 | 30 | 30 | 30 | 0 | [JSON](../../.logs/viewer-mcp/20261018T011723Z-profile-8784f716.json) |
| final-cap2 | 30 | 30 | 30 | 0 | [JSON](../../.logs/viewer-mcp/20261018T011726Z-profile-c9432478.json) |
| final-cap4096 | 30 | 30 | 30 | 0 | [JSON](../../.logs/viewer-mcp/20261018T011728Z-profile-8a04692d.json) |
| final-hardware | 60 | 60 | 60 | 60 | [JSON](../../.logs/viewer-mcp/20261018T011732Z-profile-a1587ecd.json) |
| final-fog-ground | 60 | 60 | 60 | 0 | [JSON](../../.logs/viewer-mcp/20261018T011736Z-profile-250d2357.json) |
| final-fog-ground-empty | 60 | 60 | 60 | 0 | [JSON](../../.logs/viewer-mcp/20261018T011739Z-profile-22b6f3dd.json) |
| final-fog-volume-only | 60 | 60 | 60 | 0 | [JSON](../../.logs/viewer-mcp/20261018T011743Z-profile-871b70e5.json) |
| final-platform | 60 | 0 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T011755Z-profile-0390ac7c.json) |
| final-motion | 120 | 1 | 19 | 0 | [JSON](../../.logs/viewer-mcp/20261018T011800Z-profile-5c51e637.json) |
| final-west | 60 | 0 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T011804Z-profile-5ce7e10f.json) |
| final-skybox-return | 60 | 60 | 60 | 0 | [JSON](../../.logs/viewer-mcp/20261018T011809Z-profile-45a0fa28.json) |

Totals: peak changes 451 sets, luminance 469; metrics disagree in 19 frames. Explicit unknown handling reduces policy-peak changes to 391. These are counterfactual rankings using baseline residency, not rendered alternative-policy quality acceptance. [Comparison](../../output/lighting-intersection-2026-10-17/comparison.json), [invariants](../../output/lighting-intersection-2026-10-17/validation.json), [coverage](../../output/lighting-intersection-2026-10-17/final-coverage-summary.json), [exact final plan](../../output/lighting-intersection-2026-10-17/final-suite-plan.json).

Final median receiver-preparation milliseconds off/on: 0.1030/2.2224, 0.1026/2.2165, 0.1030/2.2181. All diagnostic-on pairs have no omissions. Deduplication reduces collection work, but the remaining ~2.1 ms diagnostic delta is material. This is CPU-scope evidence for collection architecture, not an FPS improvement or isolated geometry cost. [Paired raw artifacts and medians](../../output/lighting-intersection-2026-10-17/overhead-summary.json).

Final skybox and west screenshots were inspected: expected material/scene geometry and projector footprints/shadows remain present, without obvious broken rendering. No alternate-score rendering was performed.
[skybox screenshot](../../.logs/viewer-mcp/20261018T011717Z-final-intersection-skybox-6c6c5087.png).
[west screenshot](../../.logs/viewer-mcp/20261018T011804Z-final-intersection-west-e1c3992c.png).

Restoration verified: all 152 pre-restart graphics values match, exact pre-restart global camera position/FOV and orientation within float tolerance, camera unlocked, Shared Environment active without local override. Viewer remains connected/logged in. [Camera](../../output/lighting-intersection-2026-10-17/restored-camera.json), [settings](../../output/lighting-intersection-2026-10-17/restored-settings.json), [environment](../../output/lighting-intersection-2026-10-17/restored-environment.json).

Decision: accept the geometry/unknown-handling refinement for diagnostics. P1 remains incomplete: a bounded production-owned collector, disjoint-coverage decision and actual rendered-score acceptance are still required. Retain existing production ranking. The plan now contains concrete closure steps; this checkpoint does not silently redefine P1 completion.

## P1 closure gates

Do not confuse diagnostic coverage completion with an accepted production selection policy. Remaining: a production-owned bounded collector independent of LLSD serialization, explicit handling of duplicate/disjoint screen coverage, peak-versus-luminance rendered-choice acceptance, measured collection cost, then validated integration with existing retention/fades. An unknown/incomplete frame must keep the conservative baseline policy. Default projected-area ranking and two-slot per-frame rendering remain unchanged until those gates pass. No depth-array, variable-count or caching work is represented as complete.
