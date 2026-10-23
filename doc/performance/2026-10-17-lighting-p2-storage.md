# P2 two-slot shadow storage validation — 2026-10-17

Status: **P2 complete for scoped two-slot storage, uncommitted.** Worktree `E:/BoxxyViewer-Lighting`, branch `codex/lighting`. P2 preserves two owners and per-frame depth rendering; variable count and caching remain P3/P4. Separate reviewer is paused; this is self-review.

## Implementation and decision

Use two equal-resolution D24 array layers for projector depth, keeping directional maps separate. Shared PCF/PCSS/ordinary-SSS/fog texture access supports the legacy comparison path. The slot record owns owner/pending owner/fade/content metadata; sampling requires current owner/frame/resource generation/layer/resolution. New and inactive layers clear to depth 1. Compatible neutral 2D/array depth covers missing resources and previews. Array allocation is atomic; legacy/directional replacements are transactional, with finite dimension/layer/overflow/peak-memory validation and Release FBO checks. Shader capacity checks and array capability/shader failure fallback retain the legacy route.

`RenderProjectorShadowArray` is now nonpersistent default **1** in this worktree; set 0 for legacy comparison. This is a sampler-capacity foundation, not an FPS optimization claim.

## Build and capture setup

- Release executable: `E:/BoxxyViewer-Lighting/build-vc170-64/newview/Release/secondlife-bin.exe`.
- Accepted capture executable SHA-256: `55212d5a5700c008d67f1319aabfacf29a0513caee70183b311253705ad5eff6`.
- Final C++ build: [cache-revision build log](../../output/p2-build-cache-revision.log); default/resource staging: [default build log](../../output/p2-build-default.log).
- RTX 5090, OpenGL debug session, 3440×1369, fixed Midday (`Deterministic Midday 2`) verified at both ends of each capture. MaxFPS temporarily 60. All interaction used the lighting MCP, with no desktop input.
- Saved poses: skybox around 1368 m, projector platform and west view around 3005 m. [Poses](../../output/lighting-p2-2026-10-17/poses.json). PCSS and hardware-PCF pairs each use 180 warmup / 90 measured frames; subtexel offset 0.003 m; motion replay uses 180 measured frames. Lifecycle cases use 120/60, reload 180/90.
- Original pre-P2 camera/settings are saved in `original-before-p2-{camera,settings}.json` in the artifact directory. Final MCP restoration returns the original camera, releases its lock and restores Shared Environment and temporary settings; verification is recorded below.

## Accepted rendered evidence

The warmed reference/array matrix selects identical owners in every pair. Every sampled slot has valid owner/frame/generation/layer/dimensions, with zero receiver admission misses; auxiliary views preserve main slot snapshots and never render projector maps. The initial platform passes loaded extra lights/geometry during measurement and are excluded from image parity. The final warmed pair eliminates that confound.

| Scene / filter | Same owners | Mean absolute RGB (0–255) | p99 maximum-channel delta | Pixels with delta >8 |
|---|---|---:|---:|---:|
| skybox / pcss | yes | 1.5466 | 58 | 4.656% |
| skybox / pcf | yes | 1.6243 | 65 | 4.850% |
| platform / pcss | yes | 0.0353 | 1 | 0.000% |
| platform / pcf | yes | 0.0465 | 1 | 0.000% |
| west / pcss | yes | 0.0407 | 1 | 0.000% |
| west / pcf | yes | 0.0350 | 1 | 0.000% |

Static platform/west pairs have no pixels above delta 8. Skybox full-image differences include the animated avatar, exterior foliage and temporal rendering; the stationary room/shadows were visually inspected and match. These are not bit-identical live scenes. Synthetic fixed-input GPU comparisons supply strict storage/filter parity.

[Image metrics and image paths](../../output/lighting-p2-2026-10-17/image-comparison-legacy-repeat-array-repeat.json). Capture wrappers `legacy-repeat-*` and `array-repeat-*` link raw reports and screenshot metadata in [the artifact directory](../../output/lighting-p2-2026-10-17/). [Accepted invariant log](../../output/p2-accepted-captures.log): **26 captures / 2130 frames / 2070 auxiliary views**, including the final startup smoke.

## Lifecycle and complete-program audit

Eleven array lifecycle captures / 690 frames pass: zero local lights, restored local lights, sun-only, shadows disabled, shadows restored, scale 0.5/2/1, sorted alpha, Exact OIT restored, and full shader reload/resource recreation. Dimensions change 3440→1720→6880→3440 with fresh generations; disabled shadow modes release projector storage, and zero-local-light slots are not sampleable. Reload advances the generation and restores valid current content. Raw wrappers: `array-life-*.json`; [post-reload audit](../../output/lighting-p2-2026-10-17/life-resource.json).

Both complete 273-program legacy/array audits pass assignment/range/stage checks and explicit storage-type checks. Array variants expose `shadowMap4` as `SAMPLER_2D_ARRAY_SHADOW`, `pcssDepthMap4` as `SAMPLER_2D_ARRAY`, and no live projector-5 sampler.

| Program | Legacy sampler elements / unit span | Array sampler elements / unit span |
|---|---:|---:|
| PBR alpha | 32 / 32 | 30 / 30 |
| Exact OIT PBR alpha | 32 / 32 | 30 / 30 |
| Lit fog | 12 / 12 | 11 / 11 |

[Legacy audit](../../output/lighting-p2-2026-10-17/legacy-repeat-resource-v2.json), [array audit](../../output/lighting-p2-2026-10-17/array-repeat-resource-v2.json). Preview coverage combines the actual preview program's live link/audit with a native fixture executing its production neutral-binding override. No preview UI was opened. Probe reuse is exercised by the auxiliary views above. Resource teardown/recreation and restart are exercised; an actual driver reset/context-loss injection and other GPUs were not tested.

## Timing observations — smoke only

GPU scopes are inclusive and must not be added together. These short debug captures ran while the user was gaming, with animated scene content and no controlled GPU load. They cannot establish an optimization or universal performance regression.

| Scene | GPU frame mean ms, legacy / array | Projector raster mean ms, legacy / array |
|---|---:|---:|
| skybox / PCSS | 9.493 / 8.988 | 0.289 / 0.568 |
| platform / PCSS | 3.967 / 3.953 | 0.042 / 0.046 |
| west / PCSS | 3.312 / 3.304 | 0.042 / 0.047 |

The skybox projector-raster scope increased by roughly 0.28 ms while whole-frame time decreased; this remains a workload/performance follow-up for controlled profiling, not a claimed win. The static platform/west raster difference is about 0.005 ms. P2 accepts array storage for constant projector sampler cost and validated image/resource behavior; broader P0/P6 performance/device coverage remains open.

## Native and synthetic GPU validation

- Production allocator: bounds/layers/overflow/peak budget, allocation/FBO failure, retained resource, layer initialization/isolation, GL state restoration and bound-target protection.
- Production pipeline storage policy: finite scale, atomic directional/legacy replacement, retained array/disabled fallback, hardware/neutral-array fallback, probe isolation and mode-zero release.
- Production sampler mapper/capacity expression: raw/comparison arrays, indexed offsets, 16/32-unit boundaries. Preview override: compatible raw/comparison neutral depth and sampling mask zero.
- Production slot validity/retention/fade, receiver admission/benefit and MCP CPU fixtures pass; MCP Python 19 tests and shader-audit 8 tests pass.
- Windows timer native regression: 30,000 ticks over three stalled/drained main-thread cycles coalesce without filling the callback queue.
- RTX 5090 GPU fixtures: 1096 PCSS renders (144 array/legacy pairs plus 16 ordinary-SSS pairs, GLSL 330/430, both isolated layers, edges/subtexels/thin/bias coverage), 461 mesh/horizon/cascade, 1794 SSS, 180 alpha projector +36 lighting, 396 lit fog per backend, 1225 hair GPU/config, 382 SSGI donor +24 presentation, 72 SSS motion, 16 projector cleanup. Logs: `output/p2-*.log`.

## Findings resolved during integration

1. The initial array define was overwritten by `loadBasicShaders`; it now enters the authoritative global map. Initial incompatible-sampling captures are rejected (`legacy-smoke`, `array-smoke`).
2. Fog recompiled the shared helper without the array define and contaminated later Exact OIT links. Fog now uses the matching permutation, the audit checks actual sampler types, and a cache assembly revision rejects earlier binaries. Initial `*-final-*` captures after that repair prove invariants but platform images still suffered scene streaming; warmed `*-repeat-*` images are the parity evidence.
3. Cold shader compilation exposed 30 Hz Windows timer callbacks saturating the main-thread queue. Pending ticks now coalesce; no callbacks are executed reentrantly during shader compilation and watchdog checks remain enabled. Corrected live reloads have no watchdog expiry.
4. A class-layout build failure was followed by affected-object/PCH cleanup; a stale dependent PDB required a full Release clean/rebuild. A later link-only failure was the running executable being locked; closing it through MCP resolved that. Final Release builds succeed.

[Final GL/watchdog summary](../../output/lighting-p2-2026-10-17/final-gl-messages.json) contains only driver performance notices, no GL correctness errors or watchdog expiry. No shader fallback was needed on this GPU; negative capability/allocation paths use native fault injection.


## Default startup and restoration

The staged default starts with `RenderProjectorShadowArray=true`. The 273-program audit passes with 272 programs loaded from binary cache; a further 180-warmup/90-measured-frame Midday capture passes all validity/probe checks. [Default audit](../../output/lighting-p2-2026-10-17/default-resource.json), [startup capture](../../output/lighting-p2-2026-10-17/array-default-startup.json).

All original exported graphics values match the pre-P2 snapshot exactly; the newly added nonpersistent array setting remains enabled. Original camera position/FOV were restored (direction normalization differs below 0.00005), the lock is released, Shared Environment is selected with no local override, and the viewer is logged in and connected. Verification: `restored-settings.json`, `original-camera-restore.json`, `original-camera-release.json`, `restored-environment.json`, `restored-status.json` in the artifact directory. Normal checkout untouched.
