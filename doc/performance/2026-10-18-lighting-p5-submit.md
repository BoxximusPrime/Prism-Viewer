# P5 shadow capture setup - 2026-10-18

Validated milestone, uncommitted. Scope: shared pipeline capture uniform setters, native transition fixture, existing SSS GPU fixture, docs/feature inventory. No new controls, class layout, scene policy, shader, batching order or cache changes. All callers use the same setters from draw model setup and face-pool shadow setup. Ordinary shadow shaders gate SSS identity/batches on `sss_depth_pass != 0`; hair capture exits immediately when `hair_depth_pass == 0`. Always upload/reset those selectors; skip the unused per-object values until an active pass initializes them again. Native tests assert six-to-two setter-call reduction, no inactive identity allocation/texture binding, and complete active re-entry. Actual production capture fragment tests retain nonzero stale object/batch values with zero selectors and match ordinary output exactly.

The initial SSS GPU fixture failed because its pre-existing projector validity uniform was never initialized. Set the two valid legacy bits in the fixture; no production validity change. Final 1,802 SSS GPU checks pass, along with hair setup/density and native capture transition checks. No GPU fixture ran during timing captures. Caching stays parked and mode 0. Baseline/candidate captures use saved skybox pose, fixed Midday, unchanged graphics quality, frozen TAA jitter, diagnostics off, 300 warmup / 600 measured frames each. CPU/GPU scopes are inclusive and must not be added. Release build and final measurements pass.


## Build and capture evidence

Release build passed: [build log](E:/BoxxyViewer-Lighting/output/lighting-p5-submit-2026-10-18/build.log). Executable: [Release viewer](E:/BoxxyViewer-Lighting/build-vc170-64/newview/Release/secondlife-bin.exe).

Baseline executable SHA-256: `14c9869430562198018d0b619f7167f337607ea73a097a6cf33a7492ce409364`.

Candidate executable SHA-256: `dd649f36f6b09f10e9ad8b148c70fec047e64996564cd8433ceaaf7cf68e6832`.

Scene: Brianconnais skybox, saved global camera position (289292.97753334045, 278771.3439941406, 1367.813232421875), vertical FOV 60 degrees. RTX 5090, NVIDIA OpenGL 4.6.0 driver 617.14. All six timing captures are foreground, 3440 x 1369 viewport / 2580 x 987 internal rendering, with eight sampleable projector maps. Fixed Deterministic Midday 2 is verified in environment/capture metadata. Original quality is retained; cache mode 0, diagnostics/comparison disabled, TAA jitter frozen. Saved settings and complete camera/environment evidence are in [session artifacts](E:/BoxxyViewer-Lighting/output/lighting-p5-submit-2026-10-18).

Each timing run uses 300 warmup and 600 measured frames. CPU scopes are main-thread inclusive elapsed time (including waits), not utilization.

| Build/run | Frame ms | Projector submit CPU ms | Raw capture |
|---|---:|---:|---|
| baseline 1 | 12.734 | 1.466 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T033428Z-profile-ad5e9b3c.json) |
| baseline 2 | 12.511 | 1.372 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T033440Z-profile-27d62a30.json) |
| baseline 3 | 12.647 | 1.394 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T033453Z-profile-d6a5dc72.json) |
| candidate 1 | 12.289 | 1.107 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T034102Z-profile-5380f5eb.json) |
| candidate 2 | 12.002 | 1.093 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T034115Z-profile-64e3b64b.json) |
| candidate 3 | 12.127 | 1.100 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T034128Z-profile-c35e3490.json) |

Means: projector submission CPU **1.411 -> 1.100 ms (22.0% lower)**; total shadow CPU **3.254 -> 2.804 ms (13.8% lower)**; frame interval **12.631 -> 12.139 ms (3.9% lower)**. Projector raster GPU is 1.428 -> 1.393 ms; no raster optimization is claimed. These scopes overlap and must not be added. Retain the change based on reduced deterministic setter work, passing correctness checks and the observed frame-time improvement.

## Validation and limits

Native capture-transition and hair-setup tests pass. [SSS GPU log](E:/BoxxyViewer-Lighting/output/lighting-p5-submit-2026-10-18/sss-tests.log) records 1,802 checks, including eight real capture fragments with inactive selectors and deliberately stale object values. [Hair checks](E:/BoxxyViewer-Lighting/output/lighting-p5-submit-2026-10-18/hair-tests.log) also pass. The Release build passes. Self-review confirms only the two shared setters changed in production; no header/layout, shader, material/order or quality changes.

The [functional capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T034131Z-profile-ddb06ccb.json) uses 60 warmup / 120 measured frames; all 120 retain eight sampleable shadows. [Baseline image](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T033453Z-p5-baseline-759b81f7.png) and [candidate image](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T034132Z-p5-candidate-05b1db4a.png) show consistent static floor/wall/plant shadows with no obvious regression; avatar animation differs.

This is sequential before/after measurement separated by a rebuild/restart, not randomized A/B/A. Scene animation, streaming and other system load are not fully controlled. Only one skybox and one GPU/driver were measured; do not extrapolate the observed frame gain to every scene. Live custom hair capture was not exercised; native transitions and shader fixtures cover the changed pass gating.

All 161 original graphics values were verified equal after restoration. Camera position/FOV match exactly, forward/up differ by less than 1e-5, and camera is unlocked. Shared Environment is restored with no local override/pending change. MCP quit succeeded and no secondlife-bin process remains. Verification artifacts are saved in the session directory.

This completes the bounded P5 capture-setup milestone, not all possible P5 work. Caching remains parked/off. Any next submission batching or worker preparation change must first demonstrate remaining CPU cost and preserve serial rendering equivalence; do not expand the renderer speculatively.
