# P1 shared receiver admission and shadow scheduling — 2026-10-17

Status: implemented and validated in the prepared scene; uncommitted. This is a staged diagnostic checkpoint, not completion of P1 or the variable-budget/caching project.

## Implementation

- Ordinary alpha and standalone glTF share their production receiver-bound helpers with preparation. glTF submission now receives the original asset-to-agent transform, avoiding a separate inverse-view reconstruction and high-altitude rounding drift. Joint-bound validation, weight roundoff and invalid-bound fallback are retained.
- Fog admission is shared with binding: nearby cap-before-filter, ground/volume intersection, finite/source-policy checks, score/UUID ordering, eight-light and four-cookie limits, and valid projector ranges. Existing shadow ownership no longer changes demand ranking. Binding resolves current valid shadow slots after admission.
- A conservative main-frame receiver union is prepared after texture/material publication and main sorting. It reports alpha/glTF/fog counts, bounded IDs, unknown fallback demand and actual alpha/fog binding misses. It does not change shadow nomination or retire owners.
- Main directional/projector/SSS/hair shadow work runs after preparation. Face-pool-owned saved draw orders track removed faces, disappear with destroyed pools, and clear newly created pools' caster-only orders on restoration. The main cull reference, camera ID, matrices, viewport and color mask are restored without another main state sort.
- Empty directional point clouds clear directional depths and skip only directional fitting/rendering; projector generation proceeds independently.

## Build and automated checks

Release command: `cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2`. Both builds passed; the final build includes the glTF transform review correction. No compilation failed after layout changes.

Executable: [lighting Release](../../build-vc170-64/newview/Release/secondlife-bin.exe), Prism Release 0.10.0.54546.

SHA-256: `7a7cd3a84017c177abc03acf39ff0728a01216a93137500731c5dac879420c00`.

Passed `test_receiver_admission.py` (production alpha/glTF bounds, invalid skins/fallbacks, roundoff, fog cap/cookie/filter/UUID/ground semantics, face removal/new-pool restore, scheduling order), `test_local_light_admission.py`, `test_no_shadow.py`, `test_viewer_mcp_cpu.py` (including bounded union and stale-frame suppression), and `test_alpha_lighting_gpu.py` (both transparency variants and 180 projector GPU cases). No GLSL was changed in this checkpoint.

[Build/source manifest](../../output/lighting-p1-receivers-2026-10-17/build-manifest.json), [Release log](../../output/lighting-p1-receivers-2026-10-17/release-build-final.log), [GPU test log](../../output/lighting-p1-receivers-2026-10-17/alpha-gpu.log), [frame validation script](../../output/lighting-p1-receivers-2026-10-17/validate.py), [validation results](../../output/lighting-p1-receivers-2026-10-17/live-validation.json).

## Live session

Official local prism-viewer MCP SDK runner bound to the lighting worktree, GL-debug enabled. NVIDIA RTX 5090, OpenGL 4.6 / NVIDIA 617.14. Prepared Brianconnais projector/prim/avatar scene at approximately 3000 m. Baseline camera: `{"position_global": [289293.5215740204, 278766.80531311035, 3005.3251953125], "forward": [-0.03267037495970726, 0.3819122612476349, -0.9236209988594055], "up": [-0.07872238755226135, 0.9202600717544556, 0.3833071291446686], "vertical_fov_degrees": 60.000003814697266}`.

Fixed `Deterministic Midday 2` verified at both ends of every capture. Native Windows environment control failed twice with `foreground window did not report a process id`; the user applied Midday and later Shared Environment manually. The initial saved screenshot also reports the Midday name; environment mode was not queried, so this report does not claim exact initial sky restoration. Final shared sky is unnamed and water metadata is unchanged.

Viewport 1008×699; capture render resolution 756×485. Matching screenshots render at 1008×699, so screenshot pixels and capture-resolution timings must not be conflated. Shadow detail 2, scale 2, PCSS enabled/quality 0/cleanup 3, alpha receiver lights/projectors enabled, SSS enabled and hair disabled except where explicitly toggled. Local cap and fog changes are listed below. Baseline/handoff warmup 240 frames; ordinary cap/sky/fallback/mode tests 120; visible fog enable 240 and subsequent fog tests use their recorded replay-plan warmups. Raw metadata is authoritative.

| Capture | Frames | Opaque sources | Union sources | Fog sources | Projector renders |
|---|---:|---|---|---|---:|
| [baseline](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214139Z-profile-8fbff6ce.json) | 180 | [3] | [3] | [0] | 360 |
| [cap-1](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214143Z-profile-491fc54c.json) | 180 | [1] | [2] | [0] | 196 |
| [cap-2](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214147Z-profile-5ec1ca33.json) | 180 | [2] | [3] | [0] | 360 |
| [cap-0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214149Z-profile-37ab40bd.json) | 180 | [0] | [0] | [0] | 0 |
| [cap-4096](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214153Z-profile-85c5331c.json) | 180 | [3] | [3] | [0] | 360 |
| [handoff](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214159Z-profile-e6e37a8f.json) | 360 | [3] | [3] | [0] | 720 |
| [visible-fog-enabled](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214203Z-profile-b6b1588c.json) | 180 | [3] | [3] | [3] | 360 |
| [visible-fog-zero](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214205Z-profile-74be0fed.json) | 180 | [0] | [0] | [0] | 0 |
| [visible-fog-restored](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214208Z-profile-f5f405bc.json) | 180 | [3] | [3] | [3] | 360 |
| [sky-replay](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214211Z-profile-98fa4394.json) | 180 | [3] | [3] | [3] | 360 |
| [alpha-fallback](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214229Z-profile-70924206.json) | 120 | [3] | [3] | [3] | 240 |
| [shadows-off](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214232Z-profile-9bd18238.json) | 120 | [3] | [3] | [3] | 0 |
| [shadows-restored](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T214235Z-profile-bebdc74d.json) | 120 | [3] | [3] | [3] | 240 |

All 13 captures / 2,340 measured frames had zero admission misses and identical main/end-of-views snapshots. Owners were unique; every sampleable slot matched the current frame, captured owner and resource generation. Local cap zero and shadow mode zero had no owners/sampleable maps. Re-enable rendered fresh depth. Disabled alpha receiver selection reported unknown fallback demand rather than claiming complete admission.

At local cap one, opaque admission was one source while the union was two; at cap two, the union was three. This is direct evidence that a per-receiver illumination cap must not be treated as a global shadow-residency cap. There were 20 ordinary-alpha receiver records in the baseline and no standalone glTF receivers.

All 90 sky-facing frames with empty directional point clouds still rendered projector depth. This verifies the early-return separation, not sustained alpha/fog-only selection: opaque light-volume admission remained three in that replay, and old opaque nomination remains active. Fog admitted three sources, zero with local lighting disabled, then three after restoration.

Screenshots were inspected for baseline, fog enabled and local-light-zero states; the avatar and scene geometry remained visible, and local-light removal was visible. Shader audit passed 273 programs with zero errors and six existing explicit-binding warnings. Saved `SecondLife.log` has no targeted GL/assertion/fatal patterns; `test_failures.log` is empty. These checks are smoke coverage, not proof against all visual regressions.

All 152 graphics values were restored semantically; `RenderShadowDetail` serialized as string `"2"` initially and integer `2` after restoration. Position/FOV restored exactly. Forward/up differ by approximately 0.00551 degrees due to the camera-setting round trip at altitude; no claim of bitwise orientation equality. Camera released, Shared Environment applied by user, viewer quit cleanly and MCP helper exited 0.

## Remaining gates

- Make hardware-light fallback admission shared and explicit, including invalid bounds and disabled receiver selection; reconcile actual alpha palette/pass filtering and fog allocation success before treating the union as authoritative.
- Standalone glTF rigged/unrigged, single/double-sided and multi-UV scene coverage; terrain/tree/grass face pools and dynamic face/pool replacement in a real scene. Native helper tests are not substitutes for these live cases.
- Switch nomination to prepared demand only after those gates; then implement deterministic benefit/hysteresis, immediate absence retirement and time-only fades. Previous-frame nomination, velocity-dependent fades, two physical slots and no cross-frame cache remain.
- Repeated warmed non-debug captures and matching visuals in broader scenes before performance conclusions. Baseline receiver-preparation median was about 0.01345 ms in this small GL-debug scene; this is context, not a speedup or scalability claim. Inclusive GPU scopes must not be summed.

See [current state](../../docs/LIGHTING-SHADOWS-CURRENT-STATE.md), [implementation plan](../../docs/LIGHTING-SHADOWS-IMPLEMENTATION-PLAN.md) and [self-review log](../../docs/LIGHTING-SHADOWS-REVIEW-LOG.md).
