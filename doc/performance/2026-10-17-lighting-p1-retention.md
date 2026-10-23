# P1 stable retention and time-based fades — 2026-10-17

Status: implementation/native checks, final Release and bounded live verification complete. Lighting worktree only, uncommitted; reviewer remains paused, this is self-review.

## Scope and staging

This checkpoint separates transition policy from the plan's upcoming receiver-benefit score comparison. It retains current-frame union admission and the existing projected-area score. It does not claim that the legacy score now measures receiver benefit. The next scoring step must gather coverage/linear-strength/attenuation diagnostics against this stable baseline before enabling a new default.

Eligible current owners receive a 1.25 ranking multiplier. Raw projected priorities below one pixel are excluded before the multiplier; finite-range clamping protects diagnostic serialization. Ties use UUID. Existing hard eligibility/demand retirement, two physical slots and owner/frame/resource depth validity remain. A retained owner's physical slot does not change when target rank changes. Still-admitted ranking losers fade out, while hard source/demand exclusion retires immediately.

Fade increments are one unit per elapsed second, clamped to [0, 0.1] seconds per main frame. Nonfinite/negative intervals advance zero. Main-frame stamping excludes repeated generation; snapshots and probes do not advance fades. Camera velocity is no longer read. Every assignment explicitly resets fade to zero: a new native fixture reproduced the prior empty-slot startup bug (constructor fade could be inherited), then passed after the fix. Depth must be rendered/published before any new owner becomes sampleable; initial zero fade remains unshadowed.

The 1.25 multiplier, one-pixel floor and one-second fade are initial policy values, not universally validated perceptual tuning. The 100 ms step clamp intentionally stretches fades across long stalls.

## Native validation

`test_no_shadow.py` compiles production eligibility/nomination/transition functions. Passed: 24% challenger retention / 26% replacement; UUID ties; score floor/nonfinite handling; 30/60/144 Hz fade-in/out/replacement; fixed slot ownership under reversed target ordering; repeated main calls; snapshot/probe isolation; new assignment fade reset; old owner/frame/resource publication gates; hard invalidity/demand cleanup. `test_viewer_mcp_cpu.py` passed updated capture serialization and existing frame/replay regressions.

Diagnostics report effective retained priority as `ranked_receiver_union_with_retention`, selection policy/multiplier/floor, and `elapsed_seconds_once_per_main_frame` fade policy/max step. `fade_input` contains policy, bounded increment and original frame seconds; historical velocity metadata is not emitted for the new policy.

## Build and live evidence

Release command: `cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2`.
The startup-edge repair was followed by a forced pipeline.cpp recompile and successful Release link before launch. No compile failures occurred. Final SHA256: `E9BB00B53435D18FC7FDB48EA731D8BCFF5872E875160A24A8CDFAAF4F0B97C6`. [Final build log](../../output/lighting-retention-2026-10-17/build-final.log).

Live tests used the lighting-bound MCP SDK runner exclusively, including environment changes. The exposed Codex namespace still referenced the normal checkout and was not used. No desktop input. GL-debug Release 0.10.0.54546, Brianconnais, 1008x699 viewport; `Deterministic Midday 2` verified at both endpoints of every capture. Shadow detail 2, resolution scale 2, PCSS on, alpha projectors/receivers on, ground fog on, volume fog off, SSS on, hair off. Local caps 0/1/2/4096; MaxFPS limits 60 then 144 (limits are not measured rates).

Skybox global camera (289292.792707,278771.822876,1367.813232); platform base (289293.521574,278766.805313,3005.325195); FOV60. Prior six-metre west/return path: 24 quarter-metre steps every six measured frames from frame60. Full poses/settings/replay are in the [plan](../../output/lighting-retention-2026-10-17/plan.json) and [log](../../output/lighting-retention-2026-10-17/session.log).

Warmup/sample counts: skybox1200/240; each cap60/120; platform600/240; each of four replays120/600; return120/240. Functional smoke tests only: another game may compete for resources, no repeated performance comparison, GPU scopes inclusive.

## Live results

Eleven captures / 3,600 frames pass: no admission misses/unknowns; main/auxiliary isolation; owners/targets admitted; effective ranking correct; sampleable depth matches owner/frame/resource. All 6,620 adjacent same-owner fade recurrence checks pass. First 60-limit forward replay: one new owner assigned at zero and 59 intermediate fade frames. Later replays retain owners with no further transitions; these do not independently demonstrate 144 Hz fades. Native fixtures cover full 30/60/144 Hz fade-in/out/replacement. Retention changes target order versus reconstructed raw ranking in 2,139 frames; this is behavior evidence, not a quality metric.

| Capture | Frames | Intermediate owner frames | Owner changes | Artifact |
|---|---:|---:|---:|---|
| cap0 | 120 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T000751Z-profile-54ed4950.json) |
| cap1 | 120 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T000755Z-profile-9a1e985c.json) |
| cap2 | 120 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T000759Z-profile-46b335a7.json) |
| cap4096 | 120 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T000803Z-profile-c6fb80f9.json) |
| platform | 240 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T000819Z-profile-e7651b70.json) |
| return-skybox | 240 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T000909Z-profile-acedfd70.json) |
| skybox | 240 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T000747Z-profile-7689408b.json) |
| steady-handoff-forward-144 | 600 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T000857Z-profile-696bf0f3.json) |
| steady-handoff-forward-60 | 600 | 59 | 1 | [JSON](../../.logs/viewer-mcp/20261018T000834Z-profile-e422caa0.json) |
| steady-handoff-return-144 | 600 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T000904Z-profile-f5d32d70.json) |
| steady-handoff-return-60 | 600 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T000849Z-profile-2698d3a3.json) |

[Validation results](../../output/lighting-retention-2026-10-17/validation.json). Platform and skybox screenshots inspected without a matched before/after reference; not broad visual-quality acceptance. Screenshot paths/metadata: [platform](../../output/lighting-retention-2026-10-17/platform-image.json), [skybox](../../output/lighting-retention-2026-10-17/return-image.json).

Restoration verified: all 152 graphics values exactly match saved originals; camera position matches and forward/up within 1e-5, unlocked; Shared Environment selected with no local override/pending load. Viewer remains logged in, no crash during this session. Camera replay is not another avatar teleport retest.

Remaining: receiver-benefit score comparison; broader dynamic/visual scenes; dedicated glTF/Linden-tree live coverage (waived, not passed); repeated performance measurements. No storage expansion or caching activation. Reviewer paused, self-review only. Architecture directive remains governing: keep admission, score, transition and content-validity contracts separate as storage/caching evolve.
