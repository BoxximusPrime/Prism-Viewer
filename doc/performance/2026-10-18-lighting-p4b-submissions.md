# P4b submitted-caster coverage and scoped late dependencies — 2026-10-18

Status: implemented, uncommitted; P4b remains open and P4c reuse stays disabled.

## Implementation and connected-system review

Main-view projector `renderShadow` scopes the shared indexed, fast-indexed and array vertex-buffer draw entry points. Zero-count draws are omitted; nested scopes restore correctly. Records hold ordered ranges/topology/index type, weak geometry revision, renderer view/projection matrices, shader name/hash and shader-mapped/indexed texture channels. Records stop at 2,048 draws per slot, with explicit overflow and finite checks. Prepared-batch observations remain separate for comparison. Direct glTF uses the covered fast indexed call; pools use the same shared vertex-buffer paths. Exact OIT's raw indirect draws are outside shadow submission.

`LLRenderContentRevision` owns a small shared atomic state. Watches retain only weak state, so GL resources and drawable pointers are never kept alive or dereferenced after destruction. Identity survives neither wrapper destruction nor address/GL-name recycling. Vertex/index and texture publication hooks from the previous milestone are retained. Texture bind overloads and fast binding carry the actual managed image, including default substitution; manual/cubemap/override names are unknown. The existing null texture check now precedes its dereference. Unbind clears identity. This adds one shared-state allocation per managed resource plus weak-reference work on texture binding even when diagnostics are off; old/new-build cost is not isolated here.

Completion and receiver diagnostic boundaries count changed submitted geometry/texture dependencies, including expiration. These are draw-dependency counts, not unique resources; the since-draw count also includes during-capture changes. Global activity remains separately visible. No diagnostic observation changes render scheduling or receiver sampleability.

Actual submission coverage does not imply complete input coverage. Manual/raw bindings, shader uniforms, glTF node/material/joint UBOs, skin/hair deformation, texture matrices and effective sampler/raster policy, raw GL writes, and late caster membership changes remain explicit gaps. Unknown bindings suppress unchanged-submission acceptance; the depth oracle's zero unexplained count is therefore not completeness evidence when unknowns are present. A frozen-input second render and reused-depth receiver parity are still required before P4c.

## Validation

[Focused native log](../../output/p4b-submit-native.log): production headers test nested scope restoration, zero-count draws, unrelated/relevant mutation, weak expiry/replacement, changes during capture and overflow. Extracted production texture-bind functions test both managed overloads, fast/default fallback, same-name binding, manual overrides and null input. Existing revision publication and pack-state/readback tests pass. Source audit covers all three actual vertex-buffer GL draw sites. Release succeeds, SHA256 `2C3EC3757FCF79A74B5BD7220E66EF79C8A7251783BCBEC20C02B8BAFB305A3B`.

MCP-only session: Brianconnais platform at approximately 3000 m, original camera saved/restored, 3440×1369 viewport, RTX 5090, fixed `Deterministic Midday 2` verified from each capture. Eight requested slots/seven occupied maps at 512; 240 warmup/120 measured. One-metre camera replay: 120 warmup/180 measured. Two slots at 256: 240/120. Readback off for four separate 360-warmup/600-measured timing captures at eight slots/1024, alternating diagnostics off/on twice. Camera, all settings and Shared Environment are checked after restoration. Gaming/streaming remain timing confounders; captures do not measure the skybox regression.

[Live plan](../../output/lighting-p3-foundation-2026-10-17/p4b-submit-live-plan.json), [restoration plan](../../output/lighting-p3-foundation-2026-10-17/p4b-submit-restore-final-plan.json), [analysis script](../../output/lighting-p3-foundation-2026-10-17/p4b-submit-analyze.py). Initial whole-settings restoration was rejected by MCP's 128-setting limit, then by a readback numeric type mismatch; the final plan restores only modified values with declared types and verifies the entire settings snapshot.

## Results

420 detailed frames and 2,340 compatible full-depth pairs pass: zero stale/sampleability/owner/resource errors, zero receiver admission misses, no readback errors, finite observations and no submission overflow. End-of-render and end-of-views records agree apart from intentionally boundary-sensitive mutation counters. All 160 settings, camera position/orientation/unlocked state and Shared Environment restored. Viewer remains running with diagnostics/readback off. [Raw artifact links and analysis](../../output/lighting-p3-foundation-2026-10-17/p4b-submit-analysis.json).

| Case | Occupied maps | Draws per map | Pixel-stable maps | Maps changing every measured frame |
|---|---:|---:|---:|---:|
| Stationary 512 | 7 | 46–75 | 3 | 4 |
| One-metre replay 512 | 7 | 44–75 | 3 | 4 |
| Two-slot 256 | 2 | 71–74 | 2 | 0 |

Slots 0, 1, 2 are pixel-stable in this build/session; slots 3–6 change. Compare owner IDs in the artifacts rather than slot numbers across restarts. The final stationary frame has 61–75 submitted draws versus 62–210 prepared batches. Every slot/frame reports global late activity, but zero watched geometry/texture late changes or during-capture changes. This demonstrates filtering of unrelated global activity; relevant live mutations were not deliberately injected. The native fixtures establish relevant mutation/expiry behavior.

Every recorded draw has at least one unknown binding, so no complete unchanged-submission observation is accepted. The shader resource audit identifies `hairBoundsMap` and `hair_guides` in the ordinary `Deferred Shadow Shader`; they remain linked even when runtime hair branches do not consume them. This is a concrete requirement for shared conditional shader/deformation dependency policy, not a reason to whitelist names or assume they are irrelevant. Some indexed draw channels may also be unpopulated. [Shader resource audit](../../.logs/viewer-mcp/20261018T162035Z-shader-resources-e29d64c2.json). The zero unexplained-depth count is vacuous while these unknowns block acceptance.

| Diagnostics | Mean frame ms, run 1 / 2 | Projector submission CPU ms, run 1 / 2 |
|---|---|---|
| Off | 8.915 / 8.978 | 0.477 / 0.490 |
| On, readback off | 9.922 / 9.839 | 1.000 / 1.030 |

The opt-in collector adds roughly 0.53 ms to measured projector submission in this scene. This is diagnostic instrumentation cost, not a renderer speedup. Both off/on builds contain resource-watch/binding bookkeeping; this experiment does not isolate its always-on cost. Inclusive GPU scopes are not summed, and concurrent gaming prevents clean attribution of small frame-time changes.

[Visual smoke screenshot](../../.logs/viewer-mcp/20261018T161801Z-p4b-submit-eight-2def68f6.png) shows the platform, projected colors and distinct cube shadows without obvious scrambling. It is not an old/new image-parity proof. Standalone glTF/tree assets, another driver, deliberately controlled world edits, frozen-input double renders and cache-reuse receiver parity were not tested in this sprint.

## Next acceptance gates

1. Model shader/deformation policy at its shared binding boundary, including conditional hair samplers, glTF UBOs, alpha cutoff/texture transforms and effective sampler/raster state. Distinguish linked resources from resources consumed by the current draw without duplicating ad hoc pass logic.
2. Track caster membership and non-buffer transform/policy changes across the late receiver boundary; test changed/removed/replaced resources with controlled mutations. Managed-resource watches already cover submitted buffer/image lifetime.
3. Compare complete candidate keys against frozen-input forced refresh and receiver output, with fail-closed overflow/unknown paths. Only then enable P4c reuse. Measure/trim collector and always-on bookkeeping before making it a production scheduling key.
