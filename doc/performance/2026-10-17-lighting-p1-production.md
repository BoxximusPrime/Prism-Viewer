# P1 production benefit collector and rendered policy comparison — 2026-10-17

Status: P1 scoped implementation and acceptance complete, uncommitted. Worktree `E:/BoxxyViewer-Lighting`, branch `codex/lighting`, uncommitted. Separate reviewer paused; self-review only. All viewer operations use the worktree-bound prism-viewer MCP session; no desktop input.

## Implementation

Frame-local typed collection replaces capture-owned estimation. Source projection/color are computed once; identical receiver bounds are deduplicated. Conservative upper bounds sort work and permit safe maximum-contribution pruning. Work is limited to 128 sources, 4096 pairs and 256 exact queries per main frame. Whole-frame projected-area fallback handles unknown relevant bounds, invalid data, missing producers and exceeded work limits. No mixed-score ranking or silent source omission. Local admitted strong references protect source lifetime through evaluation/publication; no borrowed draw records survive their traversal.

Nonpersistent `RenderProjectorBenefitMode`: 0 projected area, 1 peak linear RGB, 2 linear luminance. Existing eligibility, receiver union, UUID tie-break, 1.25 residency factor, score floor, physical-slot stability, elapsed-time fades and owner/frame/resource depth validity are shared. No map-count, shader sampling or caching changes.

## Native checks and policy decision

The production collector matches exhaustive maximum contribution for 300 distinct boxes with 300 duplicate submissions, using two exact queries and 298 prunes. Another 2000 randomized boxes validate the conservative upper bound across projector/near-plane intersections. Source/pair/exact-budget exhaustion, relevant unknown and known-empty coverage pass. Scored nomination overrides legacy scores while retaining shared stable selection. Existing receiver, hardware, local-light, draw-lifetime, alpha-bounds and environment fixtures pass.

A Windows `near` macro collision was found during Release compilation. The identifier was corrected and all 708 affected target object/PCH files removed before rebuilding, per AGENTS.md. The fixture now includes the header with that macro defined.

The separate `test_projector_coverage_policy.py` decision fixture compares maximum contribution with conservative 16x16 tile maxima. Duplicate rectangles remain 0.0625 in both; two disjoint weighted rectangles give 0.0625 versus 0.09375; overlap gives 0.0625 versus 0.078125. Two thin separated bounds give a maximum of 0.000049 and tile estimate 0.00390625, over 39 times their total rectangle contribution. These are synthetic bounds, not visible-fragment measurements or runtime benchmarks.

Decision: retain maximum receiver contribution for this P1 comparison. Tiles solve disjoint undercount but introduce quantization overcount atop already conservative draw bounds, and require evaluating contributions the maximum collector prunes. A future union must preserve fractional coverage/attenuation and demonstrate an actual scene improvement within the work budget. Maximum remains an explicit proxy; it can underestimate separated receivers and cannot detect occluded surfaces. No summed-area or independently maximized-factor shortcut is used.

## Live evidence

The GL-debug matrix completed 18 captures / 1560 frames with zero admission, ranking, auxiliary-state or content-validity errors and 2699 passing fade recurrences. A separate 60-frame smoke also passed. All 1620 collector frames were complete; no score mismatch or work-budget exhaustion occurred. The largest frame had 591 source/receiver pairs and 19 exact queries. Hardware fallback produced 60 explicit unknown-policy frames, all using projected area. Local caps 0/1/2, enabled fog and camera replay passed. Debug log scan found no GL-invalid/error/assert or fatal entries. Raw plans, original camera/settings/environment and analysis tools are under [production artifacts](../../output/lighting-production-2026-10-17/). Fixed Midday, matching 3440x1369 viewport and warmed captures are required. Debug captures are functional evidence only; production-cost comparisons must use a separate non-debug launch and diagnostics disabled.

glTF/tree live acceptance is complete based on the user’s subsequent visual confirmation: “I’m not seeing any issues.” This is user-observed acceptance; no additional automated capture or dedicated fixture run was performed for this status update.


### Rendered comparison and accepted policy

Matched skybox, platform and west views used all three scoring modes with 180–300 warmup frames (initial skybox smoke 600), 90 measured frames and screenshots. Hardware/cap/fog checks used 120 warmup / 60 samples; motion used 180 warmup / 180 samples. Initial platform visits had only one loaded admitted projector; those establish parity, not competing-light quality. After the west view loaded the remaining projectors, the platform was repeated with all three eligible sources and residency cleared between modes. This later loaded comparison is the relevant saturated-color evidence.

In the skybox, benefit selects the brighter `0e946286…` light instead of the dimmer `e3d14d05…`, retaining `668d721f…`. Loaded-platform peak chooses `0a441a89…` and red `b5b0c242…`; luminance instead chooses cyan `e1064f76…` and `0a441a89…`. Screenshots retain the expected colored illumination and coherent blocker shadows; changing the budgeted pair changes which colored contribution is shadowed. The skybox visual difference is subtle and avatar animation prevents a clean pixelwise quality metric. This is functional/selection acceptance, not proof of universally superior image quality.

**Decision:** peak linear RGB is the lighting-worktree default (`RenderProjectorBenefitMode=1`). It adds brightness/attenuation and receiver relevance while treating equally strong saturated channels consistently with the existing alpha selection convention. Luminance was compared but not selected because its large hue weighting can discard a prominent saturated red/blue contribution under a two-map budget. Mode 0 remains a nonpersistent diagnostic rollback and is the automatic unknown/incomplete fallback; mode 2 remains available for comparison. No author/server light property is added. Maximum receiver contribution and its disjoint-coverage limitation are accepted for this P1 proxy, not hidden as exact coverage.

### Runtime cost, diagnostics disabled

Separate non-debug launch (`gl_debug_session=false`, `gl_debug_checks=false`), fixed Midday, 3440×1369, skybox pose, 60 FPS cap, normal shadow detail 2 / scale 1, existing PCSS/SSS and ground fog settings. Three repeats per mode, reordered 0/1/2, 2/0/1, 1/2/0; each capture 300 warmup + 600 measured frames, totaling 5400 samples. The same Release binary was used throughout; [build identity](../../output/lighting-production-2026-10-17/build-identity.json) and [raw cost analysis](../../output/lighting-production-2026-10-17/cost-analysis.json) preserve provenance.

| Mode | Receiver preparation mean | Evaluation subset | Render submission mean | GPU frame mean |
| --- | ---: | ---: | ---: | ---: |
| Projected area | 0.105 ms | 0.0002 ms | 7.951 ms | 10.769 ms |
| Peak RGB | 0.601 ms | 0.223 ms | 8.322 ms | 10.911 ms |
| Luminance | 0.603 ms | 0.222 ms | 8.359 ms | 10.963 ms |

Peak adds approximately 0.496 ms of receiver preparation in this scene. Inclusive evaluation time must not be added to the outer scope. Frame intervals remained approximately 16.667 ms under the cap, so this is **not an FPS improvement claim**. The user was gaming concurrently; whole-frame/GPU differences are not isolated optimization evidence. The prior ~2.22 ms diagnostic collector result included serialization and used another build/run, so it is not a direct production speedup benchmark. Large/dense scenes may hit the explicit fallback budget; they need separate quality and cost testing before broader release.

Final default Release startup and score-switch handoffs pass. Combined matrix/default/handoff evidence: 23 captures / 2340 frames, 4248 fade recurrences, 1 owner changes, zero invariant errors. The separate initial smoke adds 60 frames. Final build changes from the cost/debug binary are the default setting and comments; [final identity](../../output/lighting-production-2026-10-17/final-build-identity.json), [validation](../../output/lighting-production-2026-10-17/validation.json) and [restoration](../../output/lighting-production-2026-10-17/restoration-check.json) record the final state. All 152 preexisting graphics values match, camera pose is restored/released and Shared Environment restored. The new nonpersistent selection mode remains at its default 1. Viewer remains running through MCP.
