# P1 projector content validity — 2026-10-17

In progress in `E:\BoxxyViewer-Lighting`, branch `codex/lighting`. Implements strict current-frame ordinary projector validity and captured-projection reuse; selection, fade policy and two-slot capacity are unchanged. This is a self-reviewed implementation checkpoint; the user paused the separate reviewer agent.

## Scope and evidence

Captured owner/frame/resource generation must match before sampling. Main generation entry and allocation/release invalidate content; depth flush precedes publication. Auxiliary views update receiver transforms from captured matrices before directional early returns. The shared shader mask makes invalid projector visibility fully lit before any PCF/PCSS depth lookup. Allocation failure recovery, full input revisions and cross-frame caching remain outside this checkpoint.

Native production-code eligibility/ownership/lifecycle tests pass, including stale frame, repeated same-frame invalidation, owner replacement, allocation generation mismatch, missing target, release/reallocate and auxiliary ownership. A real-GLM test validates projection and inverse reconstruction from three camera views at 3,000 m altitude. Capture serialization tests pass. PCF/PCSS GPU tests pass 776 cases, including 24 slot-mask cases in GLSL 330/430; alpha and opaque cleanup tests pass. Release build and the bounded prepared-scene functional checks below pass.

[Before-state manifest](../../output/lighting-p1-validity-2026-10-17/before-manifest.json), [Release build log](../../output/lighting-p1-validity-2026-10-17/release-build.log), [alpha GPU log](../../output/lighting-p1-validity-2026-10-17/alpha-gpu.log), [opaque cleanup log](../../output/lighting-p1-validity-2026-10-17/cleanup-gpu.log).

## Live functional validation

Release `Prism 0.10.0.54546`, SHA256 `aa788490b76f2fa21abfc6ea7f6c1b2ddedda2ee28ea0ce12ce3dd1e3310367c`; [source/build manifest](../../output/lighting-p1-validity-2026-10-17/build-manifest.json). NVIDIA RTX 5090, driver 617.14, GL checks/session enabled. Fresh startup exceeded the bridge launch timeout while compiling shaders; the existing process was allowed to finish and connected successfully, without launching a duplicate. Both live sampler audits (273 programs) pass with zero errors and the six previously documented explicit-binding warnings. Fresh reload also passes. The saved viewer log has no matches for GL error/invalid-enum/operation or shader compilation/link failure patterns; the test-failures log is empty. This is not exhaustive draw-time validation.

Brianconnais, user-prepared three-projector scene at approximately (289293.522, 278766.805, 3005.325), camera and settings recorded in raw artifacts. Viewport 1008 x 699, world render 756 x 485. Window activation changed the prior fullscreen viewport; no timing comparison with prior 3440 x 1369 runs is valid. Baseline shadow detail 2, scale 1, local count 4096, PCSS enabled, cleanup 3, hair enabled, SSS enabled. Initial baseline/local-zero/restore smoke captures retain the original unnamed environment. UI menu input could not be verified, so the user applied Midday; all subsequent captures verify `Deterministic Midday 2`. No performance conclusion is drawn from any of these GL-debug captures.

15 captures / 2,880 measured frames. Baselines use 600 warmup frames; sky 120; return, fog enable, reload and handoff 240; mode/scale/local-count transitions use one warmup frame. All captures measure 180 frames except handoff (360). Handoff uses the existing 24-step replay from the preceding eligibility session. Raw artifacts contain exact camera replay, settings, sky, CPU/GPU samples and build identity. GPU scopes are inclusive and must not be summed.

| Capture | Frames | Sampleable slots | Main projector renders | Owner changes | Raw artifact |
|---|---:|---|---:|---:|---|
| after-reload | 180 | [2] | 360 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205728Z-profile-67b68562.json) |
| baseline | 180 | [2] | 360 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205543Z-profile-e9a2b534.json) |
| handoff-forward | 360 | [2] | 720 | 2 | [JSON](../../.logs/viewer-mcp/20261017T205712Z-profile-4ea387d4.json) |
| midday-baseline | 180 | [2] | 360 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205627Z-profile-6f8fb04c.json) |
| mode-restored | 180 | [2] | 360 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205650Z-profile-4ab11ed6.json) |
| mode-zero | 180 | [0] | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205646Z-profile-437ae5c6.json) |
| restored | 180 | [2] | 360 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205548Z-profile-48bb5c00.json) |
| returned | 180 | [2] | 360 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205634Z-profile-31cacf6a.json) |
| scale-half | 180 | [2] | 360 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205652Z-profile-9644ca96.json) |
| scale-restored | 180 | [2] | 360 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205655Z-profile-74544d9d.json) |
| sky | 180 | [0] | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205629Z-profile-5be31cef.json) |
| visible-fog-enabled | 180 | [2] | 360 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205716Z-profile-8ef7eb01.json) |
| visible-fog-restored | 180 | [2] | 360 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205722Z-profile-40cc3259.json) |
| visible-fog-zero | 180 | [0] | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205719Z-profile-73198a23.json) |
| zero | 180 | [0] | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261017T205545Z-profile-c9a1d809.json) |

Every sampled end-of-render snapshot equals its end-of-views snapshot: probe work did not mutate ownership/content. Sampleable slots have matching captured owner/resource generation and allocated depth; owners are unique. Sky-only frames record the directional empty-point-cloud exit, retain two owners, and expose zero sampleable maps. Returning to receivers restores both. Mode zero releases both maps; re-enable publishes current content. Scale 1 -> 0.5 -> 1 changes 1008-square maps to 504-square and back, with resource generations 28 -> 30 -> 32 across mode restoration and scale cycles. Two handoff replacements (frames 85 and 133) begin at fade zero with fresh sampleable content in that same sample. Ranking and fade policy are unchanged.

[Invariant summary](../../output/lighting-p1-validity-2026-10-17/live-validation.json). Baseline and fog-on/off screenshots were inspected: projector contribution is visible when enabled and absent when local lights are disabled; this is bounded visual smoke coverage, not a matched animated-image difference test. Screenshot paths and metadata are recorded in the output directory. Native tests, rather than these snapshots, establish matrix equivalence and explicit stale-frame rejection.

## Restoration and remaining gates

All 152 effective graphics values match the original snapshot after restoration (the shadow-detail enum serializes as string before and integer after, compared numerically). The post-avatar-move original camera pose was restored and captured, then the camera lock released. Releasing can return control to the avatar camera. Midday remains the user's last explicit environment selection: the prior environment menu choice was not established, so exact environment restoration is not claimed. The diagnostic viewer exited cleanly through MCP. Window-size restoration is not claimed.

Full P1 remains open: current-frame opaque/alpha/fog receiver admission, positive caps, deterministic ranking/hysteresis, time-only fades and independent projector generation when the directional receiver cloud is empty. No cache or budget expansion is enabled. Late same-frame input revisions, origin/world changes, snapshots, exhaustive auxiliary/receiver/material/device coverage, allocation failure fallback and warmed ordinary-mode performance acceptance remain separate gates. The reviewer is paused; this is self-review.
