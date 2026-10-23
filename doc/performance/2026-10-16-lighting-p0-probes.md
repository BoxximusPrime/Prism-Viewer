# Lighting P0 probe diagnostics and scene checks — 2026-10-16

Status: **prepared-scene follow-up complete and independently reviewed; P0 remains uncommitted and broader acceptance open**. Schema 4 now observes main and post-main probe work coherently, and bounded camera replay records actual projector handoff fades. The repaired monotonic clock removes the negative sub-microsecond CPU intervals found during review. The measurement build completed **45 ordinary captures / 28,760 measured frames**. The later depth-state repair passed **10 GL-debug captures / 1,200 frames** plus a **300-frame ordinary smoke**. All 56 captures have ordered complete samples and finite, nonnegative CPU/GPU timings; results remain separated by build and debug mode.

The [current state](../../docs/LIGHTING-SHADOWS-CURRENT-STATE.md), [implementation plan](../../docs/LIGHTING-SHADOWS-IMPLEMENTATION-PLAN.md) and [independent review](../../docs/LIGHTING-SHADOWS-REVIEW-LOG.md) track acceptance and the remaining work. Ordinary projector capacity and selection policy remain unchanged at two slots.

## Build, scene and method

The ordinary measurements use Release 0.10.0.54546 from `codex/lighting`, baseline `db28461692d158f7dccdd87c2eb4f7e409a239b7` plus the uncommitted P0 work. Executable SHA-256: `ac670156024668216739c41d7c5f0f13061980b575004de9304c27e32aefebe7`. The [measurement source manifest](../../output/lighting-p0-probes-2026-10-16/source-manifest.json) and [Release build log](../../output/lighting-p0-probes-2026-10-16/release-build-steady.log) preserve its identity. A subsequent one-line UI depth-state repair changes the delivered binary; its separate validation is recorded below. Do not relabel these timings as measurements of that later build.

Device: NVIDIA RTX 5090, NVIDIA 617.14 / OpenGL 4.6 / GLSL 4.60. Scene: the user's three overlapping colored projectors, platform and animated avatar in Brianconnais near 3,001 m. No scene objects were edited. Exact local location and original view are preserved in the [saved camera](../../.logs/viewer-mcp/20261016T151445Z-p0-probes-original-f6eee3d3.camera.json); the working view is in [baseline-pose.json](../../output/lighting-p0-probes-2026-10-16/baseline-pose.json).

Every ordinary capture uses fixed **Deterministic Midday 2**, a **3440×1369** viewport and **2580×987** timed world buffers. Start/end sky, water, dimensions and effective settings match within each run; performance pairs differ only in the intended control. Endpoint foreground state is true. Screenshots are taken outside measured frames. The animated avatar and live streaming are not frozen.

The main baseline uses shadow mode 2, scale 1, PCSS enabled/quality 0/cleanup 3, local-light cap 4096, alpha projectors/receiver selection/Exact OIT enabled, probe level 3, SSS/SSGI enabled, enhanced hair enabled but no active hair meshes, ground fog enabled and volumetric fog disabled. VSync is off, MaxFPS 0, YieldTime −1 and background yield 0. Complete original preferences are in [new-initial-settings.json](../../output/lighting-p0-probes-2026-10-16/new-initial-settings.json); captures include broader snapshots. The test baseline temporarily overrides saved shadow scale 2/hair-disabled preferences with scale 1/hair enabled.

This session differs from the [earlier baseline](2026-10-16-lighting-projector-baseline.md), including SSGI, Exact OIT, cloud and material settings. Cross-session timing changes cannot be attributed to the instrumentation repair. That historical report and its binary identity remain intact.

Performance protocol: three alternating pairs per comparison, **1,200 measured frames per run**, 1,200 initial warmup frames and 240 between warmed runs. This gives **18 captures / 21,600 measured frames**. The initial schema smoke also uses 1,200 warmup; each replay uses 240. Most functional checks use 240 warmup/180 measured; shader reload uses 1,200/300; maximum transport uses 240/2,000. Exact plans are linked in the artifact inventory. Short checks establish integration behavior, not performance improvements.

## Capture and replay contract

`endMainView()` preserves the historical pre-present GPU frame and render-submission boundary. `endFrame()` finalizes after reflection/snapshot scopes close. Post-main GPU names begin `post_main_view.`, events/candidates carry their phase, and `end_of_views` complements `end_of_render`. Collection waits for both the final GPU query and the matching completed CPU payload. GPU scopes remain inclusive elapsed intervals and must not be added together or interpreted as isolated hardware utilization.

All capture CPU scopes, intervals, submission durations, deadlines and replay elapsed values share one local `steady_clock` domain, identified by `capture_clock=steady_clock_local_seconds`. Old schema 3 and pre-clock schema 4 artifacts can contain negative sub-microsecond CPU scopes; do not use them for fine-grained CPU/overhead conclusions. The nonzero capture identity contract used by hair readbacks is retained.

Replay validates the entire 1–64-step list before mutation, requires an already locked camera and records actual pose, step/frame index and elapsed time. Measured moves stop camera animation/smoothing and are applied through the ordinary camera update so the velocity used by fades is real. Pilot/flycam conflicts are rejected. Success/cancellation restores the original locked pose; end metadata records the measured endpoint before restoration. Bridge-loss metadata truthfully distinguishes restored pose followed by lock release.

## Probe work and handoff fades

The 180-frame smoke records **360 main projector renders, 720 main directional renders, 320 auxiliary directional renders, 160 auxiliary projector reuses and 20 empty auxiliary directional point-cloud exits**. Auxiliary CPU/GPU scopes and event phases agree. Main/post-main slot snapshots remain identical throughout all diagnostics-enabled ordinary captures; the off variant intentionally omits those snapshots.

Two 360-frame replays move six metres west and back. Each one-way capture uses 24 steps of 0.25 m, every six measured frames from 60 through 198. They retain every relevant event without truncation:

| Replay | Replacement frames / slots | Intermediate slot-fade samples | Result |
| --- | --- | ---: | --- |
| West | 85/slot0, 133/slot1 |82|Both replacement maps render at fade 0|
| Return |163/slot1, 257/slot0|207|Both replacement maps render at fade 0|

All **289 intermediate fade samples** follow the recorded increment and previous nominations; no recurrence errors were found. Held-camera velocity is exactly zero. End metadata equals the last recorded pose, six metres from the restored starting pose. The reviewer independently verified orientation, pairing, phase, generation and restoration. Endpoint images establish scene continuity; these numbers do not establish ideal perceptual transition quality in every scene.

## Repeated feature costs

Three-pair ranges are descriptive repeat ranges, not confidence intervals. They measure the existing two-slot feature, not the marginal cost of another light. Main projector generation is 2,400 renders per enabled run and zero in sun-only; PCSS toggles retain 2,400. Auxiliary nonempty views vary between 760 and 768 per 1,200-frame run.

| Comparison / pair | Enabled GPU frame mean (ms) | Control GPU frame mean (ms) | Difference (ms) |
| --- | ---: | ---: | ---: |
| projector / 1 | 7.3747 | 6.9513 | 0.4234 |
| projector / 2 | 7.4197 | 7.0122 | 0.4075 |
| projector / 3 | 7.4032 | 6.9918 | 0.4115 |
| pcss / 1 | 7.3795 | 6.7280 | 0.6515 |
| pcss / 2 | 7.3865 | 6.7325 | 0.6540 |
| pcss / 3 | 7.3654 | 6.7216 | 0.6439 |

Projector shadows add **0.4075–0.4234 ms** to the measured GPU frame interval versus sun-only, with **0.3188–0.3329 ms** CPU-frame differences. PCSS adds **0.6439–0.6540 ms** GPU elapsed time; CPU-frame differences are 0.0140–0.0971 ms. Images show projector occlusion disappearing while projected color remains, and the expected filtering change with PCSS. These are feature costs in this configuration, not a claimed optimization or an additive timing model.

## Bounded shadow-record overhead

Both variants retain CPU/GPU timers and sample transport. `shadow_diagnostics=false` removes shadow event/candidate recording, fade inputs and snapshots only. The comparison therefore excludes the total cost of capture instrumentation. Detail budgets remain 64 events/256 candidate visits per frame and 4,096 of each per capture; aggregate counts remain uncapped.

| Pair | CPU-frame difference (ms) | Render-submit difference (ms) | GPU frame interval difference (ms) |
| --- | ---: | ---: | ---: |
| 1 | 0.0806 | 0.0547 | 0.0594 |
| 2 | 0.0690 | 0.0353 | 0.0941 |
| 3 | 0.0721 | 0.0495 | 0.0564 |

The measured CPU increment is **0.0690–0.0806 ms** under the current bounded record/snapshot policy. GPU interval differences can include submission spacing and workload variation; they are not evidence of additional shader work. These runs do not measure unlimited details, all timer overhead or inactive-instrumentation cost. [Full paired calculations](../../output/lighting-p0-probes-2026-10-16/comparisons.json).

## Functional findings

| Check | Observed result and acceptance limit |
| --- | --- |
| Invalid replay tail | Entire request rejected before moving the camera or replacing the completed capture. |
| Active replay mutation / cancellation | External camera mutation rejected; cancellation after 93 completed/95 submitted frames restored the original locked pose. |
| Local-light 4096→0→4096 | Direct colored illumination disappears at 0, but all 180 measured frames retain two owners/pending targets and render 360 unnecessary projector maps, with zero candidate visits. The old local-light block only clears nominations when count > 0. This is a concrete P1 eligibility regression. |
| Shadow mode 2→0→2 | Mode 0 releases maps and disables main/auxiliary generation while retaining two owner IDs/fades. Restoration allocates and renders maps. Explicit resource/content validity remains a P1/P4 requirement; retained ownership is not proof of valid depth. |
| Resolution scale 1→0.5→1 | Both maps resize 3440²→1720²→3440²; D24 planning storage 90.28→22.57→90.28 MiB. Actual driver memory is not measured. |
| Alpha receiver/projector toggles, sorted transparency / Exact OIT | Captures/screenshots and linked-program audits pass. Sorted transparency retains projector/receiver flags enabled. The scene does not isolate every material, layered glass or blend mode. |
| Probe level 3→0→3 | Level 0 still records 12 auxiliary entries, all empty directional point-cloud exits in 180 frames; it does not mean all probe activity is disabled. Level 3 resumes nonempty auxiliary generation/reuse. |
| SSS and hair off/on | Configuration and scopes toggle; captures complete. Hair diagnostics remain inactive with 0 meshes, so no claim of hair geometry/transmission coverage. |
| Fog at platform altitude | Initial near-camera fade limits visible contrast. A second run uses density 0.15/fade-in 0 and visibly washes the platform; shadow on/off paths run and restore. Subtle shadow differences do not prove every fog-occlusion case; no authored box volumes were added. |
| Fresh shader reload | 273 programs freshly link, zero audit errors; normal cached exports report 272–273 cached programs. Six known explicit-binding warnings retain their existing inspected provenance. |
| Maximum transport | All 2,000 ordered samples retrieved; 4,000 projector renders. Event and candidate details cap at 4,096; 16,456 events and 7,688 candidate details are reported dropped. Counts remain complete. |
| Sky-only view | 180 main empty-directional-point-cloud exits, zero main projector renders; auxiliary work continues. This establishes the existing early-return behavior, not correct volume-only or offscreen-light selection. |

## Automated checks and later GL-debug validation

The native capture/replay fixture passes final-query readiness, CPU pairing/draining, duplicate/no-swap closes, cancellation/failure, bounds, pagination and restoration. Its optimized real-clock check executes 100,000 nested production CPU scopes under `-O2 -ffast-math` without negative durations or broken nesting. [Native test log](../../output/lighting-p0-probes-2026-10-16/capture-tests-steady.log). Existing camera smoothing/no-shadow and shader-audit regressions pass. [Camera log](../../output/lighting-p0-probes-2026-10-16/camera-tests-final.log).

The probe-level 0 change synchronously rebuilt 273 shaders successfully in roughly 56 seconds, exceeding the old 45-second settings-call timeout. Status/settings were verified before resuming. Settings changes and restoration now share the 150-second bridge/155-second client compilation budget; all 18 MCP tests pass, including timeout cleanup. [Tests](../../output/lighting-p0-probes-2026-10-16/mcp-tests-timeouts.log). The ordinary captures used the already-loaded old Python transport; later restarted sessions use this timeout-only repair.

The first GL-debug launch failed before login: UI backdrop blur used `LLGLDisable(GL_DEPTH_TEST)`, which registered depth in the generic state map despite `LLGLDepthTest` owning it separately. Generic validation then fatally compared a stale depth-disabled entry against the active world depth state. The one offending caller now uses `LLGLDepthTest(GL_FALSE)`, preserving/restoring depth enable/function/write state together. Existing 17 UI-backdrop GPU checks pass. No GL checks were suppressed. [Failure log](../../output/lighting-p0-probes-2026-10-16/gl-debug-startup-failure.log), [backdrop test](../../output/lighting-p0-probes-2026-10-16/ui-backdrop-tests.log). The rebuilt checks pass as detailed below.

The final [Release executable](../../build-vc170-64/newview/Release/secondlife-bin.exe) has SHA-256 `976aeda10dc77cdca2ccf01777b5f34c31e744d7341e4f7296c5f80a74358fc1`. [Delivery source manifest](../../output/lighting-p0-probes-2026-10-16/delivery-source-manifest.json) and [build log](../../output/lighting-p0-probes-2026-10-16/release-build-gl-state.log). Its only renderer difference from the ordinary measurement build is the depth-guard correction.

All ten separate GL-debug captures complete with both debug flags enabled, fixed Midday and the matched viewport. They exercise baseline rendering, shadow mode 0/2, map scale 0.5/1, PCSS off/on, sorted alpha/Exact OIT and fresh reload. The fresh audit reports 273 programs, zero errors and six known binding warnings. The full session log has no GL, tracked-state or framebuffer failure signatures; the test-failure log is empty. Six material-asset fetch warnings limit content coverage and are not GL failures. Existing checks do not establish exhaustive per-draw sampler/texture completeness. [Debug verification](../../output/lighting-p0-probes-2026-10-16/gl-debug-verification.json), [full log](../../output/lighting-p0-probes-2026-10-16/gl-debug-viewer.log), [failure log](../../output/lighting-p0-probes-2026-10-16/gl-debug-test-failures.log), [exact functional plan](../../output/lighting-p0-probes-2026-10-16/steady-debug-functional-plan.json).

After restarting without GL debug, a final ordinary smoke completes 300 frames after 1,200 warmup, with 600 projector renders, 1,200 main directional renders, 368 auxiliary directional renders and 184 auxiliary projector reuses. All timings are finite/nonnegative and main/post-main slots agree. The 273-program audit passes. This short capture verifies delivery integration; it is excluded from the earlier repeated performance comparisons. [Smoke plan](../../output/lighting-p0-probes-2026-10-16/final-ordinary-smoke-plan.json).

One earlier input-startup hang before capture also required terminating only the verified lighting test process; its cause remains unestablished. [Preserved log](../../output/lighting-p0-probes-2026-10-16/startup-hang.log). Initial 1008×699 and pre-clock captures remain separate exploratory evidence, excluded from the 45 ordinary captures summarized here.

## Restoration and remaining gates

All **152 allowlisted effective settings exactly match** the original snapshot. Original position/FOV/region and 3440×1369 viewport are restored; orientation differs by at most 2.24×10⁻⁷ per component, and the camera is unlocked. Shared Environment was directly observed checked in the native UI; screenshot metadata contains its dynamic unnamed sky. MCP scene images omit the menu and do not independently prove its checkmark. Both GL-debug flags are off. [Restoration verification](../../output/lighting-p0-probes-2026-10-16/restoration-verification.json), [restored view](../../.logs/viewer-mcp/20261016T190944Z-lighting-restored-shared-scene-e5e3ad12.png), [later restored scene](../../.logs/viewer-mcp/20261016T191059Z-restored-shared-environment-menu-94e3fd8a.png). No scene objects were changed. After verified restoration, the completed MCP test runner was stopped; its attached viewer also closed. The final Release executable is ready to launch.

P0 remains open for exhaustive draw-time sampler/texture completeness, mirrors/hero views/material previews/underwater/large snapshots, missing material/hair/volume content, light edits/removal and region/teleport lifecycle, larger-light scenes, macOS and physical lower-capability devices. Total instrumentation overhead remains unmeasured. Future P1 must revoke eligibility when local lighting is disabled; P1/P4 must separate ownership, allocation and valid current depth before extending count or reuse.

## Raw artifact inventory

Local raw artifacts are intentionally kept out of public publication and Git. [Analysis](../../output/lighting-p0-probes-2026-10-16/analysis.json) contains distributions, phase/count totals and replay checks. [Performance plan](../../output/lighting-p0-probes-2026-10-16/steady-performance-plan.json), [handoff plan](../../output/lighting-p0-probes-2026-10-16/steady-handoff-detail-plan.json), [functional plan](../../output/lighting-p0-probes-2026-10-16/steady-functional-plan.json) and [visible fog plan](../../output/lighting-p0-probes-2026-10-16/steady-visible-fog-plan.json) preserve the exact sequence. [Ordinary session log](../../output/lighting-p0-probes-2026-10-16/live-session-ordinary.log).

| Capture | Samples | Raw artifact |
| --- | ---: | --- |
| steady-after-reload | 300 | [JSON](../../.logs/viewer-mcp/20261016T161245Z-profile-f6bef257.json) |
| steady-alpha-baseline | 180 | [JSON](../../.logs/viewer-mcp/20261016T160917Z-profile-2161c264.json) |
| steady-alpha-projectors-off | 180 | [JSON](../../.logs/viewer-mcp/20261016T160938Z-profile-46c85e27.json) |
| steady-alpha-restored | 180 | [JSON](../../.logs/viewer-mcp/20261016T160949Z-profile-0ef7bcd5.json) |
| steady-diagnostics-pair1-off | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160734Z-profile-41bce1a3.json) |
| steady-diagnostics-pair1-on | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160719Z-profile-f5764677.json) |
| steady-diagnostics-pair2-off | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160748Z-profile-24c0727a.json) |
| steady-diagnostics-pair2-on | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160803Z-profile-58a82e1a.json) |
| steady-diagnostics-pair3-off | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160832Z-profile-4fe3cca3.json) |
| steady-diagnostics-pair3-on | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160818Z-profile-357fb6e6.json) |
| steady-fog-enabled | 180 | [JSON](../../.logs/viewer-mcp/20261016T161224Z-profile-94151b60.json) |
| steady-fog-restored | 180 | [JSON](../../.logs/viewer-mcp/20261016T161230Z-profile-a688c5f7.json) |
| steady-hair-off | 180 | [JSON](../../.logs/viewer-mcp/20261016T161214Z-profile-962d9416.json) |
| steady-hair-restored | 180 | [JSON](../../.logs/viewer-mcp/20261016T161218Z-profile-1c69b285.json) |
| steady-half-shadow-size | 180 | [JSON](../../.logs/viewer-mcp/20261016T160907Z-profile-160cb377.json) |
| steady-handoff-forward | 360 | [JSON](../../.logs/viewer-mcp/20261016T160330Z-profile-bd8f5eea.json) |
| steady-handoff-return | 360 | [JSON](../../.logs/viewer-mcp/20261016T160337Z-profile-e4c20dd6.json) |
| steady-local-light-restored | 180 | [JSON](../../.logs/viewer-mcp/20261016T160853Z-profile-1fe98a43.json) |
| steady-local-light-zero | 180 | [JSON](../../.logs/viewer-mcp/20261016T160847Z-profile-7b940bdf.json) |
| steady-max-transport | 2000 | [JSON](../../.logs/viewer-mcp/20261016T161309Z-profile-5185e5a0.json) |
| steady-mode-restored | 180 | [JSON](../../.logs/viewer-mcp/20261016T160903Z-profile-7c478cd6.json) |
| steady-mode-zero | 180 | [JSON](../../.logs/viewer-mcp/20261016T160858Z-profile-6c9635e8.json) |
| steady-pcss-pair1-off | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160602Z-profile-4196e0a7.json) |
| steady-pcss-pair1-on | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160546Z-profile-c1480d6e.json) |
| steady-pcss-pair2-off | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160617Z-profile-53063d06.json) |
| steady-pcss-pair2-on | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160633Z-profile-5c9a2236.json) |
| steady-pcss-pair3-off | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160704Z-profile-dd12e9a1.json) |
| steady-pcss-pair3-on | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160648Z-profile-05babb44.json) |
| steady-probes-low | 180 | [JSON](../../.logs/viewer-mcp/20261016T161154Z-profile-aa3d7109.json) |
| steady-probes-restored | 180 | [JSON](../../.logs/viewer-mcp/20261016T161200Z-profile-3509b198.json) |
| steady-projector-pair1-off | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160428Z-profile-4d7bd164.json) |
| steady-projector-pair1-on | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160413Z-profile-444db764.json) |
| steady-projector-pair2-off | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160444Z-profile-ac795548.json) |
| steady-projector-pair2-on | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160459Z-profile-688a1eca.json) |
| steady-projector-pair3-off | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160530Z-profile-a715ea36.json) |
| steady-projector-pair3-on | 1200 | [JSON](../../.logs/viewer-mcp/20261016T160515Z-profile-64afd3d7.json) |
| steady-schema4-smoke | 180 | [JSON](../../.logs/viewer-mcp/20261016T160251Z-profile-d964885f.json) |
| steady-shadow-size-restored | 180 | [JSON](../../.logs/viewer-mcp/20261016T160913Z-profile-9030f299.json) |
| steady-sky-only | 180 | [JSON](../../.logs/viewer-mcp/20261016T161312Z-profile-6bc56b83.json) |
| steady-sorted-alpha | 180 | [JSON](../../.logs/viewer-mcp/20261016T160943Z-profile-c9f7f8da.json) |
| steady-sss-off | 180 | [JSON](../../.logs/viewer-mcp/20261016T161204Z-profile-3dd30c72.json) |
| steady-sss-restored | 180 | [JSON](../../.logs/viewer-mcp/20261016T161210Z-profile-959a00a2.json) |
| steady-visible-fog-restored | 180 | [JSON](../../.logs/viewer-mcp/20261016T161426Z-profile-a50465b5.json) |
| steady-visible-fog-unshadowed | 180 | [JSON](../../.logs/viewer-mcp/20261016T161420Z-profile-a4e41991.json) |
| steady-visible-fog | 180 | [JSON](../../.logs/viewer-mcp/20261016T161415Z-profile-0dcf79a4.json) |

Representative visual checks: [baseline](../../.logs/viewer-mcp/20261016T160251Z-p0-probes-midday-scene-0c4792b3.png), [west view](../../.logs/viewer-mcp/20261016T160330Z-p0-handoff-west-1d4d9741.png), [sun-only](../../.logs/viewer-mcp/20261016T160429Z-projector-pair1-off-a38e4599.png), [PCSS off](../../.logs/viewer-mcp/20261016T160602Z-pcss-pair1-off-5ec2e7fd.png), [local lights 0](../../.logs/viewer-mcp/20261016T160847Z-local-light-zero-5d41ae0d.png), [shadow mode 0](../../.logs/viewer-mcp/20261016T160858Z-mode-zero-b55cde3b.png), [half-size maps](../../.logs/viewer-mcp/20261016T160907Z-half-shadow-size-e308f686.png), [sorted transparency](../../.logs/viewer-mcp/20261016T160943Z-sorted-alpha-2fe5b159.png), [visible fog](../../.logs/viewer-mcp/20261016T161415Z-steady-visible-fog-932d5b7c.png), [fog restored](../../.logs/viewer-mcp/20261016T161426Z-steady-visible-fog-restored-d4e2c11c.png), [sky-only](../../.logs/viewer-mcp/20261016T161312Z-p0-sky-only-060007eb.png).

Final-build checks (separate from the ordinary measurement table above):

| Capture | Samples | Raw artifact |
| --- | ---: | --- |
| final-ordinary-smoke | 300 | [JSON](../../.logs/viewer-mcp/20261016T190906Z-profile-aa7e45c6.json) |
| steady-debug-after-reload | 120 | [JSON](../../.logs/viewer-mcp/20261016T190324Z-profile-12161b3b.json) |
| steady-debug-baseline | 120 | [JSON](../../.logs/viewer-mcp/20261016T190248Z-profile-fd5468ee.json) |
| steady-debug-half-size | 120 | [JSON](../../.logs/viewer-mcp/20261016T190302Z-profile-fddbf05c.json) |
| steady-debug-mode-restored | 120 | [JSON](../../.logs/viewer-mcp/20261016T190259Z-profile-1affc309.json) |
| steady-debug-mode-zero | 120 | [JSON](../../.logs/viewer-mcp/20261016T190253Z-profile-b4275009.json) |
| steady-debug-oit-restored | 120 | [JSON](../../.logs/viewer-mcp/20261016T190318Z-profile-94840e5e.json) |
| steady-debug-pcss-off | 120 | [JSON](../../.logs/viewer-mcp/20261016T190308Z-profile-9500cc8a.json) |
| steady-debug-pcss-restored | 120 | [JSON](../../.logs/viewer-mcp/20261016T190312Z-profile-9e7c000f.json) |
| steady-debug-size-restored | 120 | [JSON](../../.logs/viewer-mcp/20261016T190305Z-profile-769388e0.json) |
| steady-debug-sorted-alpha | 120 | [JSON](../../.logs/viewer-mcp/20261016T190315Z-profile-8607b198.json) |

[Final ordinary scene](../../.logs/viewer-mcp/20261016T190906Z-final-ordinary-scene-cb4ff987.png), [final ordinary linked-program audit](../../.logs/viewer-mcp/20261016T190907Z-shader-resources-2121d0a3.json), [debug/final session log](../../output/lighting-p0-probes-2026-10-16/live-session-debug.log).
