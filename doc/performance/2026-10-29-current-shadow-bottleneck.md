# Current shadow bottleneck profile - 2026-10-29

Status: measurement complete; report uncommitted. Existing Release profiled through prism-viewer MCP. No rendering code, graphics controls, camera controls, or build changed by this investigation. Self-review; the separate reviewer remains paused.

## Finding

The two matched-view captures average **74.35-74.64 ms/frame (13.40-13.45 FPS)**. Ordinary shadow generation consumes **40.29-40.57 ms of main-thread wall time**, approximately **54% of the frame**. Draw submission accounts for **33.18-33.32 ms** of that total: main sun cascades **16.83 ms**, projectors **15.48-15.51 ms**, and auxiliary sun views **0.87-0.98 ms**.

The next investigation should target repeated geometry/material submission across shadow views. Static legacy opaque draws take **11.19-11.26 ms**; blended and material-mask depth paths also cost **10.82-10.90 ms** and **7.90-7.91 ms**, respectively (scope qualification below). Receiver collection/admission costs **3.04-3.05 ms**, but its benefit-evaluation child is only **0.18-0.19 ms**. Ranking mathematics is not the leading measured cost.

This supports substantial main-thread rendering/submission pressure. It does **not** establish a purely CPU-compute-bound frame: CPU timers include driver waits, and GPU timestamp intervals include starvation/gaps. GPU main-frame elapsed time is **59.15-59.66 ms**, with shadow-map intervals **37.44-37.55 ms** in the matched view. These are not GPU busy-time or utilization measurements. The reported 45% hardware utilization was user-observed and was not independently sampled. VSync is off, MaxFPS is zero, background delay is zero, and presentation takes only **0.25 ms**; ordinary frame pacing is not the leading measured cause.

## Build and scene

- Executable: [canonical Release](../../build-vc170-64/newview/Release/secondlife-bin.exe), Prism Release 0.10.0.54547.
- SHA-256: `b15f685d57110a6669021abbf9540e7cdcf8bb6356e94b6c31a14cff2ee984e4`.
- Checkout: E:/BoxxyViewer, main at `2798c752090`, with pre-existing uncommitted work. No rebuild; executable hash is the measurement identity, not a claim that every current source edit is compiled.
- NVIDIA GeForce RTX 5090, OpenGL driver 4.6.0 NVIDIA 621.01; GL debug session/checks disabled.
- Sanctuary indoor furnished venue, multiple avatars, vegetation and many local lights. Region `10e35dbb-02d4-46d2-be98-627baee0ae4e`.
- Window **3440 x 1369**, world rendering **3440 x 1316**; foreground at capture endpoints.
- First two captures: global camera position `(271757.6025085449, 339939.50119018555, 24.267547607421875)`, forward `(0.5770144463, -0.7952578068, -0.1860629469)`, up `(0.1092690676, -0.1505977809, 0.9825378060)`, vertical FOV approximately 60 degrees. Identical start/end camera metadata and matching cameras across runs 1/2.
- [Saved initial camera](../../.logs/viewer-mcp/20261029T215907Z-2026-10-29-current-bottleneck-a6e6a621.camera.json).
- [Initial-view image](../../.logs/viewer-mcp/20261029T215907Z-2026-10-29-bottleneck-midday-c8c68853.png) and [metadata](../../.logs/viewer-mcp/20261029T215907Z-2026-10-29-bottleneck-midday-c8c68853.json).
- [Later wider view](../../.logs/viewer-mcp/20261029T220153Z-2026-10-29-bottleneck-midday-after-76dc3459.png) and [metadata](../../.logs/viewer-mcp/20261029T220153Z-2026-10-29-bottleneck-midday-after-76dc3459.json). These are inspected scene references, not a visual-parity pair.

## Setup and sampling

Three captures, each with **180 warmup frames and 600 measured frames**, for 1,800 samples. All complete. Fixed `Deterministic Midday 2` verified before capture and in every start/end sky record. All 463 recorded settings match between endpoints and across captures. Viewport dimensions and executable identity match.

Run 1 enables bounded shadow records/snapshots. Runs 2/3 disable only those diagnostics; CPU/GPU instrumentation stays active. The matched first repeat retains the same hotspot without detailed shadow logging. The approximately 0.29 ms whole-frame difference is not a controlled estimate of all instrumentation overhead, and live workload variance prevents assigning it entirely to diagnostics.

The camera remained unlocked. It changed through ordinary viewer interaction before run 3; run 3 has equal start/end metadata but a different pose from runs 1/2. Its position is `(271757.6593475342, 339940.9423828125, 24.618349075317383)`, forward `(0.2996634245, -0.9329121113, -0.1996919811)`. Treat run 3 as an additional current-scene observation, not a matched repeat or performance improvement. Shadows remain the largest individually identified CPU feature at 37.53 ms, approximately 49% of its 76.81 ms CPU frame.

Key settings: Sun/Moon + Projectors (`RenderShadowDetail=2`); **four** directional cascades (`RenderShadowSplits=3` is the highest zero-based cascade index), sun resolution scale 1; eight projector slots, array backend, 4096 ceiling, automatic resolution, 64 MiB allowance. Actual projector depth maps are **1408 x 1408**, approximately **60.5 MiB** allocated planning bytes. Cache mode and cache/depth-comparison diagnostics are off. Draw distance 128 m; local-light cap 4096. PCSS, SSS, hair shading, GTAO, TAA, ground fog and volume clouds enabled; SSGI, hair physics and TAA upscaling disabled. Full values are in raw artifacts.

Run 1 records **four main directional renders and eight projector renders in every one of 600 frames**. All eight slots are sampleable throughout, with zero receiver-admission misses. Receiver admission covers 228-234 sources and 412-527 alpha receivers. Allocation alone is not used to infer actual shadow work.

## Measurements

Mean milliseconds per frame unless marked p95. Scopes are inclusive: **do not add parent and child rows, CPU and GPU values, or overlapping feature scopes**. CPU values include waits. GPU main-frame timing ends before presentation and excludes later reflection maintenance.

| Measurement | Run 1: detailed | Run 2: timing only, same view | Run 3: timing only, different view |
| --- | ---: | ---: | ---: |
| Frame interval | 74.642 | 74.349 | 76.803 |
| Frame interval p95 | 81.501 | 80.511 | 83.685 |
| CPU frame | 74.637 | 74.342 | 76.805 |
| CPU main-view submission | 65.966 | 65.800 | 68.239 |
| CPU ordinary shadows (inclusive) | 40.566 | 40.291 | 37.526 |
| CPU ordinary shadow draw submission | 33.320 | 33.177 | 30.966 |
| CPU main sun shadow submission | 16.825 | 16.827 | 18.674 |
| CPU projector shadow submission | 15.508 | 15.476 | 11.346 |
| CPU auxiliary sun shadow submission | 0.982 | 0.870 | 0.942 |
| CPU static legacy opaque shadow submission | 11.265 | 11.194 | 10.859 |
| CPU blended shadow/depth submission* | 10.897 | 10.817 | 10.489 |
| CPU material-mask shadow/depth submission* | 7.906 | 7.900 | 6.758 |
| CPU ordinary shadow culling | 2.758 | 2.722 | 2.441 |
| CPU shadow preparation/sorting | 3.219 | 3.182 | 2.863 |
| CPU receiver collection/admission | 3.050 | 3.042 | 4.132 |
| CPU benefit evaluation (inside receivers) | 0.185 | 0.187 | 0.235 |
| CPU post-present maintenance | 3.992 | 3.578 | 3.888 |
| CPU scene idle/update | 3.826 | 4.015 | 3.770 |
| CPU avatar animation (inside scene update) | 1.074 | 1.055 | 1.015 |
| CPU SSS depth submission | 2.678 | 2.678 | 2.535 |
| CPU hair depth submission | 1.766 | 1.759 | 1.671 |
| CPU presentation | 0.250 | 0.255 | 0.265 |
| GPU main-frame elapsed interval | 59.152 | 59.657 | 59.629 |
| GPU ordinary shadow maps | 37.546 | 37.436 | 34.761 |
| GPU main sun raster intervals | 20.414 | 20.262 | 22.346 |
| GPU projector raster intervals | 16.902 | 16.939 | 12.178 |
| GPU lighting total | 12.013 | 12.694 | 14.693 |
| GPU alpha geometry | 5.827 | 6.432 | 7.961 |

*The category timers `shadow.submit.blend` and `shadow.submit.material_mask` also include focused hair depth views: their source switches on SSS but does not exclude hair. The ordinary `shadow.submit` total and directional/projector splits do exclude focused SSS/hair submission. Static legacy opaque is explicitly guarded as ordinary. Category rows identify hot paths but must not be treated as an exact partition of the ordinary total.

## Next work and limitations

1. Profile draw counts, repeated state/uniform changes and driver call stacks in ordinary shadow submission, prioritizing static legacy geometry and blended/masked paths. Relevant source: [ordinary submission and category scopes](../../indra/newview/pipeline.cpp), around lines 13471-13625. Existing category timings cannot identify a specific GL call or distinguish application execution from driver waiting.
2. If a settings-cost check is desired, compare four/two/eight projector budgets and directional cascade counts with a locked camera, identical effective map resolution, fixed sky, warmed alternating samples and matching images. Automatic resolution changes with configured count, so changing count alone conflates geometry work with map resolution. This session did not run that experiment.
3. Investigate receiver traversal only after the larger submission path; [prepareReceiverLightAdmission](../../indra/newview/pipeline.cpp), around line 15106, is about 3 ms in the matched view while benefit evaluation itself is about 0.19 ms.

No matched pre-rewrite executable/scene capture was taken, so these measurements establish today's hotspots, **not the size or cause of a rewrite regression**. Earlier beach/skybox reports have different scenes/settings/builds and cannot serve as a before/after baseline. Live avatars, streaming, reflections and network work continue; unlocked-camera endpoint equality does not prove zero movement between endpoints. No marginal PCSS cost is claimed without paired on/off captures. No optimization, broad FPS acceptance, cache revival, other-device validation or new independent review is claimed.

The final MCP check verifies all **163 exposed graphics controls unchanged**. `environment_set("restore")` succeeded with no pending load/error and no remaining restore snapshot; the restored original environment is itself local `Deterministic Midday 2`. The viewer remains running and the camera unlocked; the user's later camera position was preserved.

## Raw captures

- [Run 1: detailed, initial view](../../.logs/viewer-mcp/20261029T215856Z-profile-eaf818dc.json)
- [Run 2: timing only, initial view](../../.logs/viewer-mcp/20261029T220038Z-profile-8b5e482d.json)
- [Run 3: timing only, changed view](../../.logs/viewer-mcp/20261029T220153Z-profile-878d3267.json)

Raw files retain all samples, complete settings, camera/sky/water, build identity, GPU/driver and scope coverage. Artifacts are local ignored files and should be preserved with the checkout when sharing this report.
