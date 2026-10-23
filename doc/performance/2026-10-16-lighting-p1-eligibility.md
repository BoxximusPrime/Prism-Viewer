# P1 ordinary projector eligibility — 2026-10-16

The first P1 slice fixes the observed local-light eligibility failure (P0-R11). Disabling local lighting now clears both ordinary projector owners and pending nominations, resets fades, and stops their map generation. Re-enable requires fresh nominations. Release, native regressions and 26 prepared-scene captures pass; independent source and final evidence review accepts this eligibility slice. This is uncommitted work in `E:\BoxxyViewer-Lighting` on `codex/lighting`, not completion of all P1.

## Build and automated evidence

Base commit `db28461692d158f7dccdd87c2eb4f7e409a239b7`, with the earlier P0 working tree preserved. [Release executable](../../build-vc170-64/newview/Release/secondlife-bin.exe) SHA-256:

`dd0bbdee648077b7e8e1521e1a543302b4a2665296dcb235cbf863c301814cd1`

Built with `cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2`. [Final build log](../../output/lighting-p1-eligibility-2026-10-16/release-build-final.log), [build/source manifest](../../output/lighting-p1-eligibility-2026-10-16/build-manifest.json), [before-state manifest](../../output/lighting-p1-eligibility-2026-10-16/before-manifest.json), [final delivery manifest](../../output/lighting-p1-eligibility-2026-10-16/delivery-manifest.json). No class-layout or GLSL change was introduced in this slice.

- `python -X utf8 scripts/tests/test_no_shadow.py`: passes production-extracted eligibility, nomination, reset, transition and unlink code. Covers 15 hard exclusions, refusal before retirement, both current/pending slots and fade normalization, fresh re-enable, removal/missing volumes and five auxiliary-view modes. [Log](../../output/lighting-p1-eligibility-2026-10-16/eligibility-tests.log).
- Review exposed a residual null-volume cleanup in projection preparation that could mutate main owners from an auxiliary view. The strengthened test executes the real guarded fade block and projection-owner prefix. It [fails on the old bypass](../../output/lighting-p1-eligibility-2026-10-16/eligibility-regression-before-fix.log) and passes after replacing that bypass with a read-only shared-eligibility skip. See [review log](../../docs/LIGHTING-SHADOWS-REVIEW-LOG.md), P1-R1.
- `scripts/tests/test_viewer_mcp_cpu.py`: native capture/serializer/replay checks pass, including 100,000 optimized real-clock nested scopes. [Log](../../output/lighting-p1-eligibility-2026-10-16/capture-tests.log).
- [Artifact verification](../../output/lighting-p1-eligibility-2026-10-16/verification.json) passes all 26 captures: 4,080 ordinary frames and 600 GL-debug frames. Samples are complete/ordered, CPU/GPU durations finite and nonnegative, build/environment/settings/viewport stable within each capture, no duplicate owners, and end-of-main/end-of-views slot snapshots equal. [Verification script](../../output/lighting-p1-eligibility-2026-10-16/verify_live.py), [log](../../output/lighting-p1-eligibility-2026-10-16/verification.log).

## Scene and method

User-prepared three-projector platform in Brianconnais, region `a14ba253-7321-4ac6-b00b-48e277b1b43c`, around 3,000 m altitude, with cube casters and an animated avatar. Baseline camera global XYZ `[289293.5215740204, 278766.80531311035, 3005.3251953125]`, vertical FOV 60 degrees; complete orientation in the [saved replay pose](../../output/lighting-p1-eligibility-2026-10-16/baseline-pose.json). Viewport is **3440×1369**; the render buffer is **2580×987**. GPU NVIDIA GeForce RTX 5090; driver OpenGL 4.6.0 NVIDIA 617.14.

Used the lighting checkout's local prism-viewer MCP through its official SDK client; launch/login uses the remembered account. All measurement metadata confirms **Deterministic Midday 2**, reapplied after the debug restart. Original Shared Environment selection was observed before changing it. Initial baseline warms 1,200 frames and records 300. Functional cases record 180 frames; handoff records 360 with 240 warmup. Debug baseline warms 1,200/records 120, followed by four 120-frame checks. Individual warmups are listed below; one-frame warmups intentionally observe part of re-enable fading.

Baseline: shadow mode 2, local-light count 4096, shadow scale 1 (two 3440² maps), PCSS on/quality 0/cleanup 3, Exact OIT on, receiver/projector alpha lights on, reflection-probe level 3, SSS on, hair lighting on, hair physics off, volume fog off, saved Ground Fog on. VSync/MaxFPS are off; other controls retain saved values. The only initial quality changes are shadow scale 2→1 and hair lighting false→true, matching the previous test configuration. [Original settings](../../output/lighting-p1-eligibility-2026-10-16/original-settings.json), [baseline settings](../../output/lighting-p1-eligibility-2026-10-16/baseline-settings.json).

The first fog setup retains fade-in 25 m, which limits visible nearby contrast. A follow-up uses the previously verified visible configuration: density 0.15, fade-in 0, altitude 3000 m, height 50 m, strength 1 and environment-follow off. Sorted-alpha/PCF checks temporarily disable Exact OIT and PCSS together. These are integration checks, not isolated feature-cost comparisons.

## Findings

| Check | Evidence and limit |
| --- | --- |
| Local lights 4096→0, repeated twice | Each 180-frame disabled capture has zero current/pending owners, zero fades, policy capacity 0 and **zero ordinary projector renders**. P0 recorded 360 unnecessary renders in 180 frames. The two allocated maps remain resident (90.28 MiB D24 planning estimate at this scale); allocation policy is unchanged. |
| Re-enable, twice | Each restored capture renders 360 maps; first sampled fades are approximately 0.06074/0.06757 and reach 1. Native/source evidence covers fresh nomination and acquisition at fade 0; the live captures begin after those earliest acquisition frames. |
| Shadow mode 2→0→2 | Disabled capture has zero owners/pending/fades, zero maps allocated and no generation. Lighting still visits candidates, recording policy rejection rather than nomination. Restored capture renders 360 maps, starting at sampled fade 0.02025. |
| Sky-only early return | Every sky capture records 180 main empty-directional-cloud exits and zero main projector generation. Disabling local lights still clears owners/fades before that return. Re-enable while still looking at the sky leaves slots empty; returning to the platform nominates and renders two again. Eligible owners retained in the initial enabled-sky case still expose the separate, unresolved depth-freshness issue. |
| Auxiliary authority | Every captured main/post-main slot snapshot agrees. Native tests additionally exercise preview, cube, reflection, impostor and HUD contexts with null-volume, disabled-light and tagged owners. `projector_auxiliary_reuse` counts entry to that path, not actual valid maps reused: the empty-owner sky-restored capture records 120 such entries. |
| Handoff replay | 24 camera moves produce two replacements, at frames 85 and 133. Each has fade 0 and a matching same-frame generation event. 82 intermediate fades, zero recurrence errors, held-camera velocity 0. Ordinary ranking and camera-dependent fade remain unchanged. Replay restores the locked baseline pose. |
| Fog, sorted alpha and PCF | Enabled/disabled/restored captures and matching screenshots pass. Zero count clears ordinary owners and generation in each variant. Visible fog washes the platform as expected. This scene does not isolate every alpha material, fog occlusion, authored box volume or receiver-only case. |
| GL-debug and program audit | Five separate captures run with both existing debug flags enabled. Baseline/zero/restore/mode-zero/mode-restore complete, with an empty test-failure log and no GL/FBO/tracked-state or ERROR/FATAL severity signatures. Both ordinary and debug audits pass 273 programs with zero errors and six existing explicit-binding warnings. Six material-asset fetch misses in the debug log limit content coverage; startup/network diagnostics are preserved separately. These checks do not establish exhaustive draw-time texture completeness. |

[Baseline image](../../.logs/viewer-mcp/20261016T194141Z-p1-baseline-238b1753.png), [local lights disabled](../../.logs/viewer-mcp/20261016T194207Z-p1-local-zero-1-d75d95ae.png), [restored](../../.logs/viewer-mcp/20261016T194216Z-p1-local-restored-2-1b49df22.png), [visible fog](../../.logs/viewer-mcp/20261016T194501Z-p1-visible-fog-enabled-524e9bd0.png), [shadow mode zero](../../.logs/viewer-mcp/20261016T194220Z-p1-mode-zero-ee9ab78d.png). Avatar animation prevents pixel-identical images; fixed geometry/light behavior is the visual reference.

[Ordinary program audit](../../.logs/viewer-mcp/20261016T194141Z-shader-resources-45573109.json), [debug audit](../../.logs/viewer-mcp/20261016T194729Z-shader-resources-45e26afa.json), [GL verification](../../output/lighting-p1-eligibility-2026-10-16/gl-debug-verification.json), [debug viewer log](../../output/lighting-p1-eligibility-2026-10-16/gl-debug-viewer.log), [test-failure log](../../output/lighting-p1-eligibility-2026-10-16/gl-debug-test-failures.log), [MCP session log](../../output/lighting-p1-eligibility-2026-10-16/live-session.log).

## Restoration and remaining work

Restored all **152 effective graphics values**, including original scale 2 and hair lighting off. Settings serialization can represent numeric 2 as either a string or integer; comparison uses effective numeric values. Original camera global position is exact, maximum orientation component error is 0.00009421, and viewport matches. The original camera was unlocked; the restored pose remained locked until viewer shutdown. The lock is process-local. Shared Environment is checked again in the World menu. The restored viewer was quit through MCP, and the measurement helper exited successfully. [Restoration verification](../../output/lighting-p1-eligibility-2026-10-16/restoration-verification.json), [saved original camera](../../output/lighting-p1-eligibility-2026-10-16/original-camera.json), [restored camera](../../output/lighting-p1-eligibility-2026-10-16/final-restored-camera.json), [restored settings](../../output/lighting-p1-eligibility-2026-10-16/final-restored-settings.json).

The common predicate covers hard source/policy eligibility; it is not the union of current opaque/alpha/fog receiver admissions. Positive cap reductions, current-frame candidate collection, stable scoring/hysteresis, time-only fades and current-depth validity remain P1 work. `validity_tracking: not_implemented` is retained. Separate SSS/hair focused depth and unconditional opaque shadow-result sampling retain their existing policies. Zero ordinary map generation is not zero total local-shadow GPU work. Capacity remains two; budget, depth-array storage and caching are unimplemented.

Source-off/type changes, attachment/avatar exclusions and deletion have native coverage, not live server-object mutation coverage. Preview/HUD/impostor cases have native authority coverage, not a full live UI/content matrix. This single-device scene does not close broader P0/P1 acceptance. All timings below are functional smoke evidence: animated content and other system activity are uncontrolled, the scene is narrow, and these are not repeated matched before/after optimization measurements. GPU scopes are inclusive and are never added together.

## Raw captures

Frame/GPU columns are mean milliseconds for traceability, not an optimization claim. Debug timings are kept separate by label and must not be compared with ordinary captures.

| Capture | Warmup / measured | Frame / GPU ms | Main projector renders | Artifact |
| --- | --- | --- | --- | --- |
| baseline | 1200 / 300 | 7.933 / 7.315 | 600 | [JSON](../../.logs/viewer-mcp/20261016T194140Z-profile-afb78149.json) |
| local-zero-1 | 1 / 180 | 6.674 / 5.912 | 0 | [JSON](../../.logs/viewer-mcp/20261016T194206Z-profile-85e713c8.json) |
| local-restored-1 | 1 / 180 | 7.707 / 7.149 | 360 | [JSON](../../.logs/viewer-mcp/20261016T194210Z-profile-c4802721.json) |
| local-zero-2 | 1 / 180 | 7.002 / 6.107 | 0 | [JSON](../../.logs/viewer-mcp/20261016T194213Z-profile-fd9607fc.json) |
| local-restored-2 | 1 / 180 | 7.776 / 7.173 | 360 | [JSON](../../.logs/viewer-mcp/20261016T194216Z-profile-b94dbf60.json) |
| mode-zero | 120 / 180 | 6.832 / 5.942 | 0 | [JSON](../../.logs/viewer-mcp/20261016T194220Z-profile-2d130b46.json) |
| mode-restored | 1 / 180 | 8.018 / 7.354 | 360 | [JSON](../../.logs/viewer-mcp/20261016T194224Z-profile-5e0c8563.json) |
| sky-enabled | 120 / 180 | 3.617 / 2.358 | 0 | [JSON](../../.logs/viewer-mcp/20261016T194226Z-profile-f07c6fa5.json) |
| sky-local-zero | 1 / 180 | 3.411 / 2.319 | 0 | [JSON](../../.logs/viewer-mcp/20261016T194228Z-profile-88e332c7.json) |
| sky-local-restored | 1 / 180 | 3.556 / 2.384 | 0 | [JSON](../../.logs/viewer-mcp/20261016T194230Z-profile-8ab83ef9.json) |
| scene-restored | 240 / 180 | 7.823 / 7.200 | 360 | [JSON](../../.logs/viewer-mcp/20261016T194234Z-profile-58163486.json) |
| handoff-forward | 240 / 360 | 7.629 / 6.722 | 720 | [JSON](../../.logs/viewer-mcp/20261016T194255Z-profile-f6ed81e2.json) |
| fog-enabled | 240 / 180 | 7.806 / 7.450 | 360 | [JSON](../../.logs/viewer-mcp/20261016T194351Z-profile-248cb873.json) |
| fog-zero | 1 / 180 | 6.947 / 6.483 | 0 | [JSON](../../.logs/viewer-mcp/20261016T194354Z-profile-a4830d5f.json) |
| fog-restored | 1 / 180 | 8.065 / 7.672 | 360 | [JSON](../../.logs/viewer-mcp/20261016T194357Z-profile-8ddec089.json) |
| sorted-pcf | 240 / 180 | 7.299 / 6.407 | 360 | [JSON](../../.logs/viewer-mcp/20261016T194402Z-profile-eb31d001.json) |
| sorted-pcf-zero | 1 / 180 | 6.435 / 5.092 | 0 | [JSON](../../.logs/viewer-mcp/20261016T194405Z-profile-b0d3c03b.json) |
| receiver-restored | 240 / 180 | 7.728 / 7.146 | 360 | [JSON](../../.logs/viewer-mcp/20261016T194409Z-profile-8b5fd045.json) |
| visible-fog-enabled | 240 / 180 | 7.928 / 7.544 | 360 | [JSON](../../.logs/viewer-mcp/20261016T194501Z-profile-6aa4b562.json) |
| visible-fog-zero | 1 / 180 | 6.999 / 6.396 | 0 | [JSON](../../.logs/viewer-mcp/20261016T194504Z-profile-aacfcf38.json) |
| visible-fog-restored | 1 / 180 | 7.922 / 7.541 | 360 | [JSON](../../.logs/viewer-mcp/20261016T194508Z-profile-edaa1292.json) |
| debug-baseline | 1200 / 120 | 8.750 / 7.737 | 240 | [JSON](../../.logs/viewer-mcp/20261016T194714Z-profile-60a530ab.json) |
| debug-zero | 1 / 120 | 7.716 / 6.147 | 0 | [JSON](../../.logs/viewer-mcp/20261016T194716Z-profile-7a7af744.json) |
| debug-restored | 240 / 120 | 8.874 / 7.769 | 240 | [JSON](../../.logs/viewer-mcp/20261016T194720Z-profile-d6be7a23.json) |
| debug-mode-zero | 120 / 120 | 7.993 / 6.129 | 0 | [JSON](../../.logs/viewer-mcp/20261016T194724Z-profile-43e8b3b9.json) |
| debug-mode-restored | 240 / 120 | 8.905 / 7.792 | 240 | [JSON](../../.logs/viewer-mcp/20261016T194729Z-profile-54138287.json) |
