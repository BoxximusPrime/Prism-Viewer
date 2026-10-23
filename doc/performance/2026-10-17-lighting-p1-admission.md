# P1 current-frame opaque admission - 2026-10-17

In progress, `E:\BoxxyViewer-Lighting`, `codex/lighting`. The shared source snapshot now refreshes once per main frame after culling and before shadows, instead of refreshing after opaque lighting. Opaque submission consumes the same capped/frustum-filtered admission result. Probes use an independent frustum query without replacing main admission. Shadow selection remains the previous draw-time nomination policy; alpha/fog union, ranking and time-only fades are not implemented in this checkpoint.

## Validation

Native production-method admission tests pass: once-per-frame reuse, next-frame refresh, auxiliary/exiting isolation, caps -1/0/1/2, cap-before-filter semantics, zero/re-enable, dead/type/HUD/attachment exclusions, invalid numerics, camera-inside lights and offscreen emitter bounds. Existing projector ownership/validity and CPU capture regressions pass. The capture fixture initially used an unsupported boolean accessor; its assertion was corrected to use the existing numeric accessor and rerun successfully. Clean Release build and the nine functional captures below pass.

## Architectural boundary

Refreshing `calcNearbyLights` twice or maintaining an approximate separate shadow source list was rejected. The current cap consumes nearby-source visits before receiver filtering, including point lights; this behavior is preserved explicitly. The list retains the existing selected/moving-light/distance order; deterministic benefit ranking remains a separate switch. Dead and disabled source types and non-finite query inputs are now rejected at opaque admission.

Moving shadow generation after main sorting requires preserving face-pool draw orders as well as cull references. Alpha admission must share avatar/static bounds and glTF primitive/skinning calculations. Fog admission must share active media and its eight-light/four-cookie limits while removing circular already-shadowed ranking. These are next steps, not inferred complete from this opaque snapshot.


Build follow-up: the first Release build passed, then the bounded-diagnostics follow-up failed on an ambiguous LLSD assignment from `size_t`. The omitted count now has an explicit bounded `S32` conversion, and the capture fixture uses LLSD's actual `size_t` size return to prevent hiding this error. Per AGENTS.md after the class-layout change, 707 `.obj`/`.pch` files were discarded only under the verified lighting `newview/secondlife-bin.dir/Release` target before the clean rebuild. No source or user data was removed. Capture tests pass again; clean-build/live outcome is recorded below.

## Clean Release and live evidence

Prism Release 0.10.0.54546; executable SHA256 `46e30871969bf540f81efbbd91786bd1071a52980d04a1c351bb6471ce491d18`. [Build/source manifest](../../output/lighting-p1-admission-2026-10-17/build-manifest.json), [clean build log](../../output/lighting-p1-admission-2026-10-17/release-build-clean.log), [native admission tests](../../output/lighting-p1-admission-2026-10-17/admission-native.log), [projector regressions](../../output/lighting-p1-admission-2026-10-17/no-shadow.log), [capture regressions](../../output/lighting-p1-admission-2026-10-17/capture.log).

Scene: Brianconnais, the user's three-projector setup. Baseline camera position (289293.522, 278766.805, 3005.325); full pose, scene/region identity and settings are in each raw artifact. Viewport 1008 x 699; capture world rendering 756 x 485. Screenshot rendering uses 1008 x 699 and is not a timing-equivalent workload. RTX 5090, NVIDIA 617.14. All live runs have GL-debug session/checks enabled, and verified `Deterministic Midday 2` at both capture endpoints after reapplying the Midday shortcut. These are functional checks, not optimization measurements or comparisons with the earlier fullscreen baseline. GPU scopes are inclusive and must not be summed.

Baseline: shadow detail 2, shadow scale 1, PCSS enabled / quality 0 / cleanup 3, local count 4096, SSS enabled, hair disabled, alpha receiver lights/projectors enabled. Baseline uses 600 warmup / 180 measured frames; cap transitions use 1 / 180. The 24-step existing camera replay uses 240 / 360; visible fog uses 240 / 180, then zero and restore use 1 / 180. Fog settings are preserved in raw artifacts (density 0.15, altitude 3000, height 50, strength 1, fade-in 0, environment-follow off, volume fog/shadows on).

| Capture | Frames | Opaque admitted | Occupied shadow slots | Main projector renders | Raw artifact |
|---|---:|---|---|---:|---|
| baseline | 180 | [3] | [2] | 360 | [JSON](../../.logs/viewer-mcp/20261017T212051Z-profile-768f14f4.json) |
| cap-0 | 180 | [0] | [0] | 0 | [JSON](../../.logs/viewer-mcp/20261017T212059Z-profile-50978700.json) |
| cap-1 | 180 | [1] | [1, 2] | 311 | [JSON](../../.logs/viewer-mcp/20261017T212054Z-profile-bcbdf16c.json) |
| cap-2 | 180 | [2] | [2] | 360 | [JSON](../../.logs/viewer-mcp/20261017T212056Z-profile-9e54dd15.json) |
| cap-4096 | 180 | [3] | [2] | 360 | [JSON](../../.logs/viewer-mcp/20261017T212101Z-profile-9316ec06.json) |
| handoff-forward | 360 | [3] | [2] | 720 | [JSON](../../.logs/viewer-mcp/20261017T212138Z-profile-1783e927.json) |
| visible-fog-enabled | 180 | [3] | [2] | 360 | [JSON](../../.logs/viewer-mcp/20261017T212142Z-profile-49ed296a.json) |
| visible-fog-restored | 180 | [3] | [2] | 360 | [JSON](../../.logs/viewer-mcp/20261017T212147Z-profile-7d661534.json) |
| visible-fog-zero | 180 | [0] | [0] | 0 | [JSON](../../.logs/viewer-mcp/20261017T212144Z-profile-18257df0.json) |

All 1,800 frames have current main opaque admission; IDs are unique and within the configured source-visit cap. Main candidate visits are contained in the admitted list. Preparation frame matches every sampleable projector map's captured frame. Main/end-of-views snapshots match exactly, so probe work did not replace main admission or ownership. [Machine-readable validation summary](../../output/lighting-p1-admission-2026-10-17/live-validation.json).

The cap-one capture intentionally retains evidence of the old shadow transition: admission is one immediately, while occupied slots range from two to one and total projector renders are 311. This is **not** acceptance of positive-cap shadow retirement or the complete receiver union. Absence from opaque admission alone does not prove a light is unused by alpha/fog. Shadow nomination is still lighting-after-generation for the next frame; ranking, ties, hysteresis and camera-dependent fades are unchanged.

Baseline and fog enabled/zero screenshots were inspected. Projector illumination remains visible when enabled and disappears with local lights disabled; the directional shadow remains. These animated-scene images are smoke checks, not pixel-identical image comparisons. The live sampler audit passes all 273 programs with zero errors and six existing explicit-binding warnings. Saved logs contain no GL-invalid/error or shader compilation/link-failure pattern matches, and the test-failures log is empty. Shader sources were unchanged, so previous GPU-shader evidence is retained without claiming a new GPU test run.

## Restoration and acceptance limits

All 152 effective graphics values match the original snapshot exactly. The original camera position was restored with zero coordinate difference, its orientation/FOV restored, and camera lock released. Viewport remains 1008 x 699. Shared Environment was reapplied; its unnamed sky and unchanged water match the original environment type, while live day-cycle sky values naturally differ. Exact sky-value equality is not claimed. The diagnostic viewer and MCP helper exited cleanly.

This validates current-frame source preparation and opaque admission only. Full P1 remains open: shared alpha/glTF/fog demand, safe post-sort shadow scheduling and independent projector generation, union-based residency/cap handling, deterministic benefit ranking/hysteresis and time-only fades. Snapshot isolation has native coverage and ordinary MCP screenshots; tiled high-resolution, broader materials, terrain/tree/avatar face pools, teleport/removal, other GPUs and ordinary-mode performance acceptance remain open. No budget expansion or cache activation is present. Self-review only; separate reviewer remains paused.
