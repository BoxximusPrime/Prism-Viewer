# P5 draw-state costs - 2026-10-18

Validated CPU cleanup, uncommitted; no material full-frame improvement established. Caching remains parked/default off. This bounded follow-up preserves geometry, material state, draw ordering, quality and shadow freshness. Production scope: shared model-setup fixed uniform names in lldrawpool.cpp and low-frequency ordinary-shadow opaque static/rigged scopes in pipeline.cpp. Existing contiguous batching, skin-palette reuse, shader uniform value caching and current-shader location lookup remain authoritative. No cached GL location survives shader changes/reloads. All shared callers retain the mandatory hair radius reset.

## Decision and evidence

The baseline shows opaque submission as the largest shadow draw category, about 1.038 ms inclusive CPU; projector preparation is about 0.13 ms. Source inspection finds hair_root_radius (16 characters) constructing a temporary string and hashed-string copy on every model setup, including ordinary geometry. Reuse the fixed name, not the shader location or reset result. The non-shadow hair marker and physics-support lookup use the same established fixed-name pattern. This removes repeated name construction/hash work without a new state cache or branch. No batching/worker architecture is introduced without supporting measurements.

Three warmed runs per build, 300 warmup / 600 measured frames each, were captured through MCP. Saved Brianconnais skybox pose: global (289292.97753334045, 278771.3439941406, 1367.813232421875), vertical FOV 60 degrees. Both raw start/end metadata verify Deterministic Midday 2. Foreground, 3440 x 1369 viewport / 2580 x 987 internal rendering; RTX 5090 / OpenGL NVIDIA 617.14. Original quality, eight projector maps, PCSS enabled, cache mode 0, diagnostics/comparison off, frozen TAA jitter. Full settings, camera and build identity are retained in raw artifacts.

| Run | Frame mean ms | Frame p95 ms | Projector submit CPU ms | Raw capture |
|---|---:|---:|---:|---|
| baseline 1 | 11.641 | 12.996 | 1.072 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T034930Z-profile-0eba92b7.json) |
| baseline 2 | 11.654 | 12.852 | 1.072 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T034942Z-profile-31729b0f.json) |
| baseline 3 | 11.532 | 12.640 | 1.066 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T034954Z-profile-b5e576e6.json) |
| candidate 1 | 11.515 | 12.850 | 0.939 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T035329Z-profile-1906ca00.json) |
| candidate 2 | 11.534 | 13.027 | 0.932 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T035341Z-profile-6903d040.json) |
| candidate 3 | 11.529 | 12.910 | 0.934 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T035353Z-profile-04437456.json) |

Means across the three runs: projector submission **1.070 -> 0.935 ms (12.6% lower)**; total shadow CPU **2.708 -> 2.473 ms**; opaque submission **1.038 -> 0.885 ms**. Frame interval **11.609 -> 11.526 ms (0.7% lower)**, but mean per-run p95 **12.829 -> 12.929 ms**. Treat this as a small CPU cleanup, not a demonstrated noticeable FPS or tail-latency improvement. Retain the simple allocation/hash removal; do not claim the broader P5 full-frame performance gate is met by this sprint.

New ordinary-shadow child scopes average roughly **0.511 ms nonrigged/static versus 0.177 ms rigged**. These include the corresponding glTF work and shader setup. They exclude focused SSS/hair captures; the older opaque parent also includes hair, so the children do not exhaust the parent. All CPU/GPU scopes are inclusive and must not be added. Scope calls occur per opaque shader pass, not per draw; inactive captures read no timers. Actual draws/state transitions within the nonrigged path remain the next profiling target. Existing batching already merges compatible consecutive index ranges; no justification yet for workers, shared geometry repacking or another multi-bind experiment.

## Validation and limitations

Release build passed. Existing production-extraction native tests test_hair_draw_setup.py and test_shadow_capture_setup.py pass, covering ordinary/hair transitions, physics toggles, shader support/absence, capture resets and active re-entry. No shader changed, so the previous broad GPU suite was not repeated. Self-review confirms the production diff contains only fixed-name reuse and one low-frequency child scope; no header/class layout change. The separate reviewer remains paused.

The [120-frame functional capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T035356Z-profile-541207ff.json) (60 warmup frames) retains eight sampleable shadows in every frame. [baseline image](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T034955Z-p5-cost-baseline-6f38bc7b.png) [candidate image](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T035356Z-p5-cost-candidate-fa44d18d.png) show consistent floor/wall/plant shadow structure with no obvious visual regression; animated avatar pose differs. This is one scene/GPU and a sequential before/after comparison across a rebuild/restart, not randomized A/B/A. Animation, streaming and other system load are uncontrolled. Live custom hair physics was not exercised; its state transitions were covered by the native fixture.

Baseline executable SHA-256: `dd649f36f6b09f10e9ad8b148c70fec047e64996564cd8433ceaaf7cf68e6832`.

Candidate executable SHA-256: `5e08c0811be019a67734e6b05290b9c57a4dc2f2142e8db10285860b4729c796`.

[Release build log](E:/BoxxyViewer-Lighting/output/lighting-p5-costs-2026-10-19/build.log); [Release executable](E:/BoxxyViewer-Lighting/build-vc170-64/newview/Release/secondlife-bin.exe); [session evidence](E:/BoxxyViewer-Lighting/output/lighting-p5-costs-2026-10-19).

Restoration verified: all 161 original settings match exactly; camera position/FOV match, directions differ by less than 1e-5 and lock is released. Original environment selection is restored with no local override or pending load. MCP quit succeeded; no secondlife-bin process remains. An attempted bulk restore was rejected for the pre-existing numeric type returned for BoxxySSSLocalDepthResolution; native viewer_restore restored precisely the overridden values and environment successfully. No persistent settings were changed.
