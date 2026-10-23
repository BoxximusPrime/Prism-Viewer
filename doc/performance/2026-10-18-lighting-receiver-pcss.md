# Receiver lighting / PCSS profiling - 2026-10-18

Completed bounded investigation, uncommitted documentation. Caching parked by user instruction, mode 0 throughout. Bounded scope: PCSS on/off attribution and one center-footprint sampling experiment; no new settings, changes to sample count, quality, bias, radius, selection or resolution.

The shared PCSS center guard fetched four adjacent depth texels independently. The candidate uses the existing raw-depth gather helper on GLSL 4.00+, at the exact quad center, reordered to the original lower-left/lower-right/upper-left/upper-right convention. GLSL 3.30 retains four clamped fetches. All consumers of the common helper (directional/projector, opaque/alpha, array/legacy) retain the existing receiver-plane and blocker logic. Scope includes shared GLSL, production GPU fixture and docs; no class/layout/C++ changes.

Production GPU fixture passes 1,490 cases on RTX 5090, including exact old/new center-guard output parity for all quality tiers, directional/projector, array/legacy and edge cases. The initial baseline series is excluded because it overlapped the fixture; only the clean reference and candidate captures below are accepted. Captures use fixed Midday, the saved skybox camera, unchanged output/render sizes, 300 warmup and 600 measured frames, diagnostics off. GPU scopes are inclusive and must not be added. `lighting.sun_pcss` includes the base projector pair as well as directional work; `lighting.projector_pair_resolve` covers additional projector pairs. PCSS on/off changes shared lighting, so report the total scope and frame time too.

[GPU test log](E:/BoxxyViewer-Lighting/output/lighting-receiver-2026-10-18/pcss-tests.log). Final evidence follows; candidate rejected and reverted.

## Results and decision

Clean repeated PCSS on/off captures measured lighting GPU time 5.755 versus 3.582 ms, while frame time was 11.784 versus 11.697 ms. The candidate center gather passed exact parity but extra projector resolve averaged 1.704 versus 1.705 ms; no measured gain, so the shader and its experimental fixture edits were reverted. No optimization or FPS gain is claimed. Source and staged Release shader are restored byte-for-byte to the saved reference. The full candidate and test log remain in the ignored output artifacts for reproducibility; no extra runtime switch or speculative production code is retained.

| Capture | Frame ms | Lighting GPU ms | Extra projector resolves GPU ms | Base sun/pair GPU ms | Shadow filter GPU ms |
|---|---:|---:|---:|---:|---:|
| [reference-0-1](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T021616Z-profile-f9bbe6b3.json) | 11.891 | 5.826 | 1.713 | 0.540 | 0.810 |
| [reference-1-0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T021628Z-profile-b98a728c.json) | 11.749 | 3.589 | 0.783 | 0.137 | 0.503 |
| [reference-2-0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T021641Z-profile-6fc2df02.json) | 11.645 | 3.575 | 0.777 | 0.138 | 0.511 |
| [reference-3-1](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T021653Z-profile-9369f1c1.json) | 11.678 | 5.685 | 1.696 | 0.535 | 0.789 |
| [candidate-0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T022101Z-profile-7da91f7d.json) | 11.753 | 5.753 | 1.702 | 0.542 | 0.802 |
| [candidate-1](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T022113Z-profile-d0a24e3f.json) | 11.786 | 5.771 | 1.706 | 0.547 | 0.806 |

Build: `E:\BoxxyViewer-Lighting\build-vc170-64\newview\Release\secondlife-bin.exe`, SHA-256 `14c9869430562198018d0b619f7167f337607ea73a097a6cf33a7492ce409364` (unchanged executable; GLSL hot reload). Viewport 3440x1369; render 2580x987. Scene Brianconnais, camera position `[289292.97753334045, 278771.3439941406, 1367.9124755859375]`, forward `[-0.27550971508026123, -0.9363291263580322, -0.21767494082450867]`. Full camera and original settings are in [session artifacts](E:/BoxxyViewer-Lighting/output/lighting-receiver-2026-10-18/original-camera.json). Eight requested projector shadows, window-relative resolution, original 64 MiB budget, PCSS quality 0, cleanup 3.0; cache/diagnostics off, frozen TAA jitter. Fixed Midday verified before and after captures. All accepted captures use 300 warmup and 600 measured frames; two runs per reference state/candidate. The shader-reload tool timed out after 150 seconds, but subsequent status and captures completed normally; no second reload was issued.

### Interpretation and next bounded work

PCSS is a substantial GPU cost in this view, but disabling it barely changes frame time. This suggests another bottleneck limits the current skybox; it does not prove universal CPU limitation or predict other GPUs/scenes. Reference CPU scopes show shadow.total 3.020 ms, shadow.projector.submit 1.297 ms, lighting.receivers 0.818 ms, render.state_sort 0.461 ms and render.post_present 1.085 ms (inclusive; do not add them). Prioritize a bounded P5 audit of actual projector draw/state submission, including shared material setup and batching constraints. Keep fresh depth and existing deformation/material correctness; caching remains parked. GPU receiver alternatives such as conservative pair coverage or pass consolidation remain future candidates, with cleanup margins, sky/background neutral output and alpha/fog parity required. Do not start a broad clustered rewrite solely from this small experiment.

Limitations: two repeats per state, sequential shader variants rather than randomized A/B/A, live avatar/material animation, one skybox/RTX 5090, no controlled external workload. The absence of a measurable improvement is sufficient to reject this candidate; tiny timing differences are not evidence of a regression or gain. No new C++ build was necessary after reverting all production changes; the canonical Release executable remains the tested reference build.

### Visuals, self-review and restoration

- [reference image](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T021653Z-receiver-reference-291d7723.png)
- [candidate image](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T022114Z-receiver-candidate-0f470551.png)

Static wall/floor/plant shadow appearance matches on visual inspection; avatar animation differs, so images are not pixel-identical. Exact synthetic center-guard comparisons passed. No test reduction to sampling or quality was used. All 161 original graphics values, camera position/FOV/directions (1e-5 tolerance), unlocked state and Shared Environment are verified restored. Viewer closed through MCP; no secondlife-bin process remains. Separate reviewer stays paused; self-review covered shared helper callers, sampler edge behavior, array layer selection and GLSL fallback.
