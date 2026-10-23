# Bounded projector resolve and PCSS cleanup - 2026-10-23

Status: implemented and validated for this scene, uncommitted. The broader noticeable-FPS objective remains open. Caching remains parked/off. Reviewer paused; self-review.

## Contract and implementation

Extra opaque pairs share the existing resolve and cleanup shaders. The candidate projects the actual shadow-map unit volume through the current camera matrix, clips at the camera near plane using the existing convex clipping implementation, and unions the two channels. Nonfinite/uncertain projection uses the full viewport. Bounds round outward with a two-pixel guard. The PCSS path guarantees neutral visibility outside this light volume; PCF, probe/impostor and unsupported hardware retain full-screen work. PCSS sample counts, filter weights and depth resolution are unchanged.

A bounded resolve clears its full target to neutral white each frame before scissored drawing. Horizontal cleanup expands support by 24 pixels horizontally; vertical cleanup adds 24 vertically, matching the shader maximum ceil(2*sigma). Scratch is cleared fully. The final target retains its already-cleared neutral exterior, preventing stale moving/shrinking support. Scoped GL scissors restore both rectangle and enable state. Full-viewport fallback avoids the added resolve clear. Existing allocation/readiness and main/auxiliary isolation remain intact.

A nonpersistent debug/MCP switch, RenderProjectorShadowBoundedResolve, permits same-build alternating reference comparisons. No preferences UI or server-side light controls are added. Scope: shared filter caller/signature, extra-pair scheduler, projection helper, settings/MCP allowlist, production scheduler fixture, native projection fixture and GPU cleanup fixture.

## Validation to date

- Native helper: 200,000 projected interior samples across translated/rotated light volumes and camera near-plane crossings, invalid/empty coverage, pair union and support expansion pass.
- Production pair scheduling fixture: 0-8 capacity, odd masks, invalidation, allocation failure/retry and auxiliary isolation pass.
- Production cleanup GPU parity: moving/shrinking/edge regions at the maximum 24-pixel close-up radius match full-screen output within 0.001; existing 16 legacy/PBR cleanup integration cases pass on RTX 5090.
- Baseline captures completed at 3/4/8 shadows, 360 warmup + 1200 samples each, fixed Midday, saved skybox pose and 3440x1369 output. [Manifest](../../output/lighting-bounded-2026-10-23/baseline-series.json). One earlier attempt was cancelled during normal GPU draining; excluded, and the runner now handles draining correctly.

## Release and live comparison

Release passed: SHA-256 `be38ac513153b6edce8d4a4da28669aea3e37a0f0f2a44a2fb0ad6c21b3556ad`. RTX 5090, driver 617.14; Brianconnais skybox at global camera `[289294.74683094025,278772.7389984131,1367.81396484375]`, forward `[-0.7480353116989136,-0.626945972442627,-0.21767447888851166]`, FOV 60 degrees. Output 3440x1369, internal 2580x987. PCSS quality 0, cleanup 3. Count-scaled 2048 ceiling, automatic sizing on, 64 MiB allowance: 3/4/8 budgets use 1664/1408/1024 maps respectively. Caching remains zero.

Eighteen same-build alternating captures, three repeats per mode/count, each 360 warmup + 1200 measured frames (21,600 measured total). Order reverses on the middle repeat. Start/end sky and viewport match; end-owner sets match across all repeats at each budget, with 3/4/8 sampleable slots as requested. Timing diagnostics are disabled; functional checks are separate. Inclusive GPU scopes must not be added.

| Shadows | Full-screen extra-pair GPU ms | Bounded GPU ms | Reduction | Full-screen frame ms | Bounded frame ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| 3 | 0.3082 | 0.2107 | 31.7% | 8.4844 | 8.4758 |
| 4 | 0.5152 | 0.4906 | 4.8% | 8.4769 | 8.5057 |
| 8 | 1.4316 | 1.4102 | 1.5% | 8.9564 | 8.9450 |

**Keep the implementation for its clear three-shadow stage-cost reduction (about 0.098 ms), but do not claim a noticeable skybox FPS improvement.** Four/eight shadow savings are small (about 0.025/0.021 ms); whole-frame timings remain effectively unchanged. Mean per-run frame p95 is 9.266/9.290 ms at three, 9.319/9.302 at four and 10.037/10.047 at eight (full/bounded). External gaming/workload remains uncontrolled. No wider device or scene claim follows from this run.

The bounded design still uses one enclosing rectangle for each packed pair; broad light volumes and gaps between separated volumes can leave much of the screen inside that rectangle. This limits potential savings. Actual rectangle areas were not recorded, so the precise higher-count coverage breakdown remains unmeasured. Avoid presenting the expected limitation as a measured explanation. A future coverage study should quantify this before adding more scheduling complexity. The larger full-screen-cost/FPS gate remains open.

[Raw paired capture manifest](../../output/lighting-bounded-2026-10-23/paired-series.json), [comparison and metadata checks](../../output/lighting-bounded-2026-10-23/comparison.json), [Release log](../../output/lighting-bounded-2026-10-23/build.log), [complete candidate patch](../../output/lighting-bounded-2026-10-23/candidate.patch).

## Functional and visual acceptance

Six 120-frame diagnostic captures cover both modes at 3/4/8 shadows; a further 180-frame bounded eight-shadow camera replay turns 0/+0.5/-0.5/0 radians and translates 1.5 metres forward before restoring the pose. All 900 frames have zero receiver-admission misses. Every sampleable slot has the current owner, rendered frame and resource generation in main/end-of-auxiliary snapshots. Minimum sampleable counts remain 3/4/8 respectively, including all eight throughout camera replay.

All six paired rendered images were inspected: no obvious static lighting/shadow regression. Avatar/plant animation and TAA mean these are visual comparisons, not bitwise equivalence. Native random coverage and production-filter GPU parity provide the deterministic checks. PCF and probe/impostor full-screen behavior is preserved in code and native scheduling checks; no new live PCF/device claim is made.

[Functional capture/image manifest](../../output/lighting-bounded-2026-10-23/functional-series.json), [native bounds](../../output/lighting-bounded-2026-10-23/bounds-test.log), [production scheduling](../../output/lighting-bounded-2026-10-23/pairs-test.log), [production GPU cleanup](../../output/lighting-bounded-2026-10-23/cleanup-test.log).

## Restoration and follow-ups

All 163 candidate graphics controls verified restored, including every one of the original 162 controls. Camera position/orientation/FOV restored within 1e-5 and unlocked; Shared Environment restored with no local override or pending load. Viewer closed through MCP. [Restoration evidence](../../output/lighting-bounded-2026-10-23/restoration.json).

The scoped implementation/validation sprint is complete; noticeable higher-count skybox FPS improvement is not achieved. Caching remains parked. Other GPU/driver coverage and actual preferences UI interaction remain prior release follow-ups. No resolution/sample-count reduction or new light-authoring UI was introduced. Reviewer remains paused; this is self-review.
