# P4b conditional shader policy and caster membership — 2026-10-18

Status: implemented, uncommitted. P4b open; every projector still renders and cache reuse is disabled.

## Changes and scope

- Shared shader wrapper query excludes `hair_guides` only when the uploaded `hair_guide_active` cache value is known zero. It excludes `hairBoundsMap` only for a `deferred/shadow*` fragment source with known zero `hair_depth_pass`. Missing/nonfinite/nonzero controls and other shader families stay conservative. This reflects the shared GLSL early-exit branches; it does not infer inactivity from a user preference. No extra GL queries or shader changes.
- Draw observations include sorted scalar/vector cached uniforms, bounded to 1,024 entries. The controlling values participate in comparison. Skinning/object-skinning/glTF features produce explicit unknown-deformation counts. Matrix/array uniforms, active guide contents, glTF UBOs, raw uniform writes, effective sampler/raster policy and texture matrices still lack complete keys.
- Main-thread scene membership stamps count insertion, removal, movement, rebuild/retexture and origin-shift activity. Hooks reach octree add/remove/destruction, partition move/shift, pending pipeline move/rebuild/retexture, unlink and every direct glTF list insertion/erase/clear. Octree callbacks cover mutation that bypasses partition wrappers. Description/name/no-shadow/SSS batch changes flow through existing dirtySpatialGroup/markRebuild. Destruction does not retain pointers.
- Membership checks compare frames, preparation-to-completion, and preparation-to-diagnostic boundary, with explicit late reason names. Resource uploads alone do not affect this stamp. New casters can invalidate even if they were not previous dependencies. Conservative failed/no-op mutation requests can advance it. Scope is scene-wide, deliberately not a spatial-selectivity claim: moving unrelated scene content can block all candidates. Spatial relevance is required before profitable production reuse.

Architecture self-review: observe the shared shader wrapper and lifecycle callbacks; preserve rendering and resource ownership. No settings additions or server changes. Keep unknowns as blockers. Separate reviewer remains paused. Source-level shader-family classification is intentionally narrow and must be extended with a verified contract for additional families.

## Checks

[Native milestone log](../../output/p4b-policy-native.log): extracted production shader query covers inactive/active/missing/nonfinite controls and prevents receiver-shader exclusion. Tests pin its assumptions to the shared GLSL guards. Membership tests cover every reason, during-capture and next-frame changes, stable observations, scalar changes and unknown deformation. Source inventory asserts lifecycle integration. Existing submitted-resource, actual texture-binding fallback, revision publication, snapshot/depth and readback state restoration suites pass.

Release succeeds: SHA256 `0159AE80861DBCE0C377E1B54E369AD34FBE28D05A179DF6519BE669F09E1EF1`. MCP validation passes; results below.

## Live plan

Saved Brianconnais skybox pose at 1367.653 m (the user had moved since the prior platform session); MCP only, fixed Midday verified from capture metadata, matching 3440×1369 viewport. Eight occupied maps at 512: 240 warmup/120 measured frames; one-metre camera replay 120/180; two maps at 256: 240/120. Four separate timings at eight requested slots/1024 and readback off: alternating diagnostics off/on twice, 360 warmup/600 measured each. Restore only modified settings using declared types, then verify the entire original settings snapshot, camera/unlocked state and Shared Environment. Camera position must match exactly; orientation must remain within 0.01 degrees to allow the viewer's camera-set round trip. [Plan](../../output/lighting-p3-foundation-2026-10-17/p4b-policy-live-plan.json), [analysis script](../../output/lighting-p3-foundation-2026-10-17/p4b-policy-analyze.py).

Concurrent gaming, streaming and animation confound small timing changes. This is skybox integration/diagnostic-overhead coverage, not an old/new renderer FPS benchmark or a cache-speedup measurement. It is not directly comparable to the earlier platform captures. Controlled server-object edits, active guide-buffer mutation, standalone glTF/tree scenes, another driver, frozen-input double renders and receiver output with reused depth remain untested.

## Results and next work

420 detailed frames, 2,640 compatible full-depth comparisons and 2,400 separate timing samples pass. No stale owners/resources, duplicate owners, missing sampleable maps, receiver-admission misses, nonfinite records, overflow or readback failures. End-of-render/end-of-views capture records agree apart from intentionally boundary-sensitive mutation fields. All 160 original settings are restored; camera position is exact, forward/up angular differences are approximately 0.00017 degrees, original unlocked state and Shared Environment are restored. Diagnostics/readback off; viewer remains running. [Analysis and raw links](../../output/lighting-p3-foundation-2026-10-17/p4b-policy-analysis.json).

Eight-map stationary capture: six maps change depth each measured frame, slots 5 and 7 remain pixel-identical. Replay adds six changed pairs on slot 5 and four on slot 7. Two selected maps at 256 both change each frame. Draw counts span 119–299 per occupied map in the eight-map scene; compare owner IDs across capacity changes.

Across the detailed captures, 535,663 sampler-use observations are excluded by known inactive controls; 13,932 draw observations still have unknown bindings and 144,890 have unknown deformation. In the final stationary frame, seven maps have zero unknown-binding draws and one has a single unknown draw. Counts vary during the capture, so that final frame is not a blanket coverage claim. Unknown deformation remains an explicit blocker, not an explanation proven for every pixel difference.

Membership differs across frames in all 2,640 occupied-slot observations. A live replay rebuild is detected after preparation for six already-captured slots; no during-submission membership changes occur. Managed geometry/texture late counts remain zero, demonstrating why membership needs a separate guard. No complete unchanged candidate is accepted. The scene-wide stamp is too broad for profitable caching in this animated skybox; spatially relevant invalidation is a required next step. Zero unexplained-depth counts are not completeness proof while candidates are blocked.

| Diagnostics | Mean frame ms (runs 1 / 2) | Projector submission CPU ms (runs 1 / 2) |
|---|---|---|
| Off | 12.674 / 12.425 | 1.387 / 1.381 |
| On, readback off | 16.908 / 16.401 | 4.112 / 4.155 |

Opt-in submitted/uniform observation adds about 2.75 ms to projector submission in this denser scene. It remains off by default. This is instrumentation cost, not rendering acceleration; both modes include the same always-on resource and membership hooks. Do not compare this skybox directly with earlier platform timings. Inclusive GPU scopes are not summed.

[Visual smoke screenshot](../../.logs/viewer-mcp/20261018T163529Z-p4b-policy-eight-7ace1bf9.png) shows the furnished skybox, avatar, local illumination and shadows without obvious projector scrambling. This is not old/new visual parity.

Next: spatially relevant membership events (cover old and new bounds and new entrants), complete active deformation/matrix/array and binding-policy keys, and cheaper stable shader-state records instead of per-draw scalar-map copying. Preserve conservative unknown fallbacks. Then require controlled mutation tests, frozen-input forced refresh and reused-depth receiver parity before P4c activation. No caching/FPS improvement is claimed by this milestone.
