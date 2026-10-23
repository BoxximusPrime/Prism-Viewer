# Projector optimization — 2026-10-23

Status: bounded optimization sprint complete, uncommitted; caching remains parked/off. The user explicitly authorized launching the lighting viewer after the previous offline-only goal. MCP operations use the lighting worktree's own `scripts/viewer_mcp/server.py` and client because the registered connector points to the normal checkout. Original settings, camera and environment are saved under `output/lighting-optimization-2026-10-23/`; no server-side scene edits.

## Baseline

Release SHA-256 `1a7ae900d2aab19a3495b49c7b9bdc7ad69b9ad63e79abf9e3eb0b5a2eddf762`, RTX 5090 / driver 617.14. Brianconnais skybox, camera `[289294.74683094025, 278772.7389984131, 1367.81396484375]`, forward `[-0.7480353116989136, -0.626945972442627, -0.21767447888851166]`, vertical FOV 60 degrees. Output 3440×1369, internal 2580×987. Fixed Deterministic Midday 2 verified in start/end metadata. PCSS quality 0, cleanup 3; eight occupied/sampleable maps at the eight budget. Viewer pacing settings are uncapped (MaxFPS 0, VSync false, BackgroundYieldTime 0, YieldTime -1); external pacing/workload remains uncontrolled.

Initial capture: 600 warmup/1200 samples. Count/quality series: 360 warmup/1200 samples per run, 11 interleaved runs, diagnostic snapshots off. [Raw capture manifest and stage statistics](../../output/lighting-optimization-2026-10-23/baseline-series.json), [initial capture](../../output/lighting-optimization-2026-10-23/baseline-first.json), [original Midday image](../../.logs/viewer-mcp/20261023T162758Z-optimization-original-midday-be84e7c7.png). Inclusive scopes must not be summed.

| Count / resolution policy | Runs | Mean frame ms | Mean per-run p95 ms | Extra pair resolve GPU ms | Projector raster GPU ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| 2 / automatic 2048 | 2 | 8.474 | 9.208 | 0 | 0.151 |
| 3 / automatic 1664 | 2 | 8.476 | 9.289 | 0.311 | 0.236 |
| 4 / automatic 1408 | 2 | 8.475 | 9.324 | 0.528 | 0.360 |
| 8 / automatic 1024 | 3 | 9.114 | 10.376 | 1.444 | 0.342 |
| 8 / legacy window 3440 | 2 | 10.161 | 11.389 | 1.543 | 1.192 |

Automatic sizing reduces eight-shadow frame time about 10.3% here, with an explicit resolution/quality tradeoff. This is not a quality-preserving algorithm speedup. The flat 2/3/4 frame interval means additional GPU stage work need not translate directly into frame-time loss; it does not establish a universal cost or bottleneck.

The initial eight-shadow CPU sample shows receiver preparation 1.109 ms inclusive (benefit evaluation 0.515 ms), projector culling 0.089 ms, preparation 0.146 ms and submission 0.384 ms. Extra-pair resolve/filter remains a larger GPU target than further micro-optimizing ordinary submission.

## Candidate: reject irrelevant PCSS pairs before receiver setup

Extra opaque pairs currently reconstruct a PCSS receiver plane, including eight neighboring position fetches, even when neither projector can shadow that point. A shared conservative predicate applies the same active-mask, distance and light-space bounds as existing PCSS before that setup in both ordinary and SSAO resolve shaders. Rejected pixels explicitly write neutral white, preserving subsequent cleanup boundaries. Base directional/AO processing and non-PCSS behavior remain unchanged. No sample counts, bias, filtering radius, resolution or material behavior are reduced.

The predicate guards finite-difference receiver reconstruction; the base directional derivative path was unchanged. Production PCSS GPU parity passed 2,072 cases; cleanup/resolve integration passed (16 cleanup cases plus resolve checks). Matching static scene images showed no obvious shadow regression; animated avatar poses differ.

The candidate is **rejected and reverted**. Three candidate captures averaged 9.141 ms/frame (mean per-run p95 10.719 ms), extra-pair GPU 1.468 ms. Three restored-reference captures averaged 8.820 ms/frame (p95 9.910 ms), extra-pair GPU 1.417 ms. The initial reference was 9.114/1.444 ms. There is no measured benefit and no reason to retain the extra per-pixel matrix work. External workload and sequential timing limit exact regression attribution. Original source/tests and staged shader bytes were restored. The initial reload exceeded the client timeout but subsequently answered MCP and completed rendering; the reference reload explicitly succeeded with source version `9c892f86-b9c9-e181-b21b-22be046cf93c`.

Artifacts: [candidate captures](../../output/lighting-optimization-2026-10-23/coverage-candidate-series.json), [restored reference captures](../../output/lighting-optimization-2026-10-23/coverage-reference-repeat-series.json), [rejected patch including tests](../../output/lighting-optimization-2026-10-23/coverage-rejected.patch), [GPU parity](../../output/lighting-optimization-2026-10-23/coverage-pcss-gpu.log), [cleanup/resolve](../../output/lighting-optimization-2026-10-23/coverage-cleanup-gpu.log), [reference image](../../.logs/viewer-mcp/20261023T163810Z-coverage-reference-35f638c7.png), [candidate image](../../.logs/viewer-mcp/20261023T164539Z-coverage-candidate-2bd38620.png). Revisit only with a substantially cheaper coverage mechanism or evidence of larger empty beam coverage; do not repeat the same early-out.

## Candidate: calculate cap angles once

Receiver-benefit clipping previously recalculated two atan2 values on every sorting comparison. The candidate computes each cap vertex angle once, then sorts the same points with the same angle ordering. No coverage approximation, freshness change, query-budget reduction or retained results are introduced. Shared production estimator is used by the viewer and native fixtures; no setting or new runtime subsystem is needed.

The existing fixture passes, and an isolated comparison against the saved original implementation matches every vertex and ordering across 80,000 sequential randomized clipping steps. A permanent randomized half-space fixture also checks retained vertices remain inside the clipping plane. Focused native microbenchmark: 3.325 us/query reference versus 2.223 candidate (single runs, not viewer performance). [Exact parity fixture](../../output/lighting-optimization-2026-10-23/benefit-parity.cpp), [parity result](../../output/lighting-optimization-2026-10-23/benefit-parity.log), [reference native](../../output/lighting-optimization-2026-10-23/benefit-reference-native.log), [candidate native](../../output/lighting-optimization-2026-10-23/benefit-candidate-native.log).

Release passed; accepted executable SHA-256 `7a23769bde6134979cdadc4377ac063e801d40c10d0e0fd56ab9577b20caa406`. Three matching candidate captures used 360 warmup/1200 measured frames each after restart, with the saved camera, all original graphics values, identical viewport and verified Midday. All 162 settings matched the reference after restart. An attempted full settings replay exceeded MCP's 128-key guard without changing settings; setup then compared settings and needed no overrides beyond the benchmark/environment controls.

| Series (three captures each) | Benefit CPU ms | Receiver CPU ms, inclusive | Frame ms |
| --- | ---: | ---: | ---: |
| Initial reference, eight automatic maps | 0.5166 | 1.1012 | 9.1137 |
| Restored shader reference before CPU rebuild | 0.5179 | 1.1148 | 8.8200 |
| Cap-angle candidate | 0.4849 | 1.0813 | 9.0287 |

Retain this small shared-estimator change: roughly **6.4% less benefit-evaluation CPU time (0.033 ms)** against the immediate reference, with exact native result parity and unchanged selection rules. It is not a demonstrated whole-frame/FPS improvement: full-frame values vary with GPU timing and uncontrolled external workload. This is a sequential comparison across a restart, not a CPU binary A/B/A or cross-device result. The larger skybox cost remains.

The final 180-frame functional run kept eight occupied/sampleable maps, zero receiver-admission misses, matching content owners, current rendered frames and resource generations in both main and end-of-auxiliary-view snapshots. Cache mode stayed zero. The final image shows no obvious static geometry/shadow regression; avatar animation differs. No standalone glTF/tree/UI/device claims are added by this session.

Artifacts: [accepted patch](../../output/lighting-optimization-2026-10-23/benefit-accepted.patch), [Release log](../../output/lighting-optimization-2026-10-23/benefit-build.log), [capture manifest](../../output/lighting-optimization-2026-10-23/benefit-candidate-series.json), [comparison](../../output/lighting-optimization-2026-10-23/benefit-comparison.json), [functional capture](../../output/lighting-optimization-2026-10-23/benefit-functional.json), [functional assertions](../../output/lighting-optimization-2026-10-23/benefit-functional-checks.json), [final image](../../.logs/viewer-mcp/20261023T165532Z-benefit-final-midday-9d962e2d.png), [final native fixture](../../output/lighting-optimization-2026-10-23/benefit-final-native.log), [opaque receiver fixture](../../output/lighting-optimization-2026-10-23/benefit-opaque-native.log).

## Restoration and remaining work

All 162 original graphics values verified restored. Camera position/orientation/FOV restored within 1e-5 and unlocked; Shared Environment restored with no local override/pending request. Viewer closed through MCP and no secondlife-bin process remains. [Restoration evidence](../../output/lighting-optimization-2026-10-23/final-restoration.json). Reviewer remains paused; this is self-review.

This bounded sprint is complete. New automatic-resolution behavior now has a skybox visual check and repeated live quality/cost comparison, but the lower resolution is an explicit quality tradeoff, not a free optimization. Preferences UI interaction and other GPU/driver coverage remain release follow-ups. Future substantial gains need a measured reduction in fullscreen receiver/filter work or repeated geometry work; do not reopen parked caching or repeat the rejected early-out without new evidence. Broader lighting extensions and P5's overall performance gate are not closed by this small CPU saving.
