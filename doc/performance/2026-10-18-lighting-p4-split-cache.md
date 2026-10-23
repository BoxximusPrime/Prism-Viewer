# Stable/dynamic projector depth experiment - 2026-10-18

In progress, uncommitted. Goal: replace expensive whole-map material validation in animated scenes with cheap exact opaque-subset validation, then avoid resubmitting/rasterizing that stable subset. Fresh culling/sorting and dynamic paths remain intact. This follows the existing P4f architecture, with all extra depth bytes charged to the P4a budget. Cache default is unchanged (off).

Production-native checks cover stable observation/admission, movement/removal/re-entry, geometry lifetime, receiver late invalidation, depth-copy dimensions/target guards/read-FBO/scissor restoration and failure fallback. Hidden RTX 5090 GPU checks use production opaque shaders and verify exact D24 static/dynamic composition, moving/removing dynamic silhouettes and array-layer isolation. Material-shader changes are not part of this sprint; alpha/masked materials continue rendering fresh in mode 4. Source self-review only; independent reviewer paused.

Build identity, fixed-Midday live oracle/reuse/budget tests, repeated timings and restoration will be recorded below.

## First live milestone: guarded blit implementation

Release build1 passed. Brianconnais skybox, saved original pose, 3440x1369, fixed Midday verified through MCP before capture. Eight 1024-square maps, 64 MiB projector budget, frozen TAA jitter. The profile schema does not embed full sky parameters; accompanying environment snapshots provide that evidence. Seven static maps fit alongside eight combined maps: 62,914,572 bytes including neutral storage. The eighth map safely renders in full.

- [oracle raw capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T185806Z-profile-37c41b9c.json): 120 measured / 120 warmup frames; seven active split slots, 840 measured same-frame comparisons with zero oracle failures. All eight maps sampleable.
- [normal raw capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T185815Z-profile-15bd3d14.json): 180 measured / 60 warmup frames with the oracle off; all seven static maps reused on all 180 frames, all eight maps sampleable. Stable batch counts 91/113/147/163/162/152/94 (922 total). Dynamic render-map counts exclude face-pool/direct-glTF submissions.

Three alternating timing pairs, 600 measured / 300 warmup each, diagnostics and depth comparison disabled:

| Run | Mode | Frame ms | Projector raster GPU ms |
|---|---|---:|---:|
| [p4-split-time-0-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T185931Z-profile-f726076f.json) | 0 | 12.631 | 1.093 |
| [p4-split-time-1-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T185947Z-profile-e1f44727.json) | 4 | 15.594 | 3.645 |
| [p4-split-time-2-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T190003Z-profile-279cd758.json) | 4 | 15.517 | 3.562 |
| [p4-split-time-3-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T190016Z-profile-e548e9f7.json) | 0 | 12.800 | 1.061 |
| [p4-split-time-4-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T190028Z-profile-8d233e13.json) | 0 | 12.831 | 1.162 |
| [p4-split-time-5-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T190045Z-profile-e96b6af7.json) | 4 | 15.566 | 3.615 |

The blit prototype regressed: roughly 3.3 ms in the inclusive static-copy GPU scope outweighs saved raster work. This is a rejected performance result, not a claim of optimization. Added a GL 4.3 direct D24 image-copy path (actual destination array layer queried from its FBO) with guarded blit fallback for older APIs. Native fast-path/legacy guards and real GPU image-copy/layer-isolation checks pass. A second Release/live milestone follows. Concurrent user gaming makes total frame timing less controlled; compare repeated paired captures and internal scopes, never add inclusive scopes.

## Direct image-copy milestone

Release build2 SHA256: 57136c993bc557c78d29f5e2604bf0442d226eb403f421d46364fc1b43a30cde. Same pose, viewport, Midday and settings as above. 120 measured oracle frames (180 warmup) and 120 normal-reuse frames (60 warmup) pass with zero failures and eight sampleable maps. Seven static maps reuse throughout normal captures.

| Run | Mode | Frame ms | Partition CPU ms | Copy GPU ms | Projector raster GPU ms |
|---|---|---:|---:|---:|---:|
| [p4-image-time-0-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T190439Z-profile-bbed39be.json) | 0 | 12.605 | 0.000 | 0.000 | 1.179 |
| [p4-image-time-1-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T190454Z-profile-a114f736.json) | 4 | 14.985 | 1.175 | 0.138 | 2.268 |
| [p4-image-time-2-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T190510Z-profile-43c2f732.json) | 4 | 14.969 | 1.197 | 0.124 | 2.241 |
| [p4-image-time-3-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T190523Z-profile-f5770ff1.json) | 0 | 13.588 | 0.000 | 0.000 | 1.196 |
| [p4-image-time-4-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T190536Z-profile-a1b5dac8.json) | 0 | 12.676 | 0.000 | 0.000 | 1.055 |
| [p4-image-time-5-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T190552Z-profile-c3990f0c.json) | 4 | 15.015 | 1.190 | 0.156 | 2.406 |

Direct copies substantially reduce the copy scope but do not alone pass the performance gate. The next revision removes per-caster shader-hash string formatting (the opaque shader already lives in the key header), uses flat sorted observations instead of rebuilding tree nodes, and partitions in existing submission order instead of allocating another membership tree. Exact comparisons and dynamic fallback remain intact. Native reordered/moving membership tests pass; final live evidence below.

## Final Release: flat exact classification

Executable: [E:/BoxxyViewer-Lighting/build-vc170-64/newview/Release/secondlife-bin.exe](E:/BoxxyViewer-Lighting/build-vc170-64/newview/Release/secondlife-bin.exe). SHA256: 7a4cffe5d2dbb3c7fc455c64dc52bb23d5d1fe13c8fe9e4e766ee472f35b7271. Release build3 passed without compilation failures. All measurements use the saved Brianconnais pose above, 3440x1369, verified fixed Midday. Graphics controls were identical across timing pairs except cache mode; eight 1024-square maps, 64 MiB budget, frozen TAA jitter; diagnostics/oracle/shadow snapshots off for timing.

| Run | Mode | Frame ms | Validation CPU ms | Partition CPU ms | Submit CPU ms | Raster GPU ms | Copy GPU ms |
|---|---|---:|---:|---:|---:|---:|---:|
| [p4-flat-time-0-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191332Z-profile-ec02f0d6.json) | 0 | 11.940 | 0.000 | 0.000 | 1.308 | 1.137 | 0.000 |
| [p4-flat-time-1-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191347Z-profile-2f82631c.json) | 4 | 13.825 | 0.235 | 0.506 | 1.119 | 1.932 | 0.140 |
| [p4-flat-time-2-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191402Z-profile-f0223ef4.json) | 4 | 14.958 | 0.234 | 0.509 | 1.188 | 2.070 | 0.149 |
| [p4-flat-time-3-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191416Z-profile-60e0eb04.json) | 0 | 14.347 | 0.000 | 0.000 | 1.489 | 2.045 | 0.000 |
| [p4-flat-time-4-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191430Z-profile-04e445cd.json) | 0 | 12.021 | 0.000 | 0.000 | 1.304 | 1.401 | 0.000 |
| [p4-flat-time-5-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191444Z-profile-827513ad.json) | 4 | 13.695 | 0.235 | 0.508 | 1.114 | 2.094 | 0.070 |

Three paired runs each contain 300 warmup + 600 measured frames. Mean frame interval: off **12.769 ms**, split **14.160 ms**, approximately **10.9% slower**. Validation is now 0.235 ms and inclusive partition 0.508 ms, versus roughly 0.592/1.175 ms in the preceding revision. Submit CPU decreases from 1.367 to 1.140 ms, but that does not repay partition/composition overhead. GPU raster is 1.527 ms off versus 2.032 ms split; copy is 0.119 ms, included in raster. These inclusive GPU scopes can include submission starvation and do not establish a driver/compression root cause. Concurrent gaming causes baseline variation (11.94–14.35 ms), so this is evidence against enabling the prototype, not a universal fixed slowdown.

### Final functional checks

- [oracle](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191310Z-profile-7e226a81.json): 120 measured / 180 warmup; sampleable counts [8], final bytes 62,914,572, active split slots 7; zero oracle failures.
- [normal](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191318Z-profile-bd71416a.json): 180 measured / 60 warmup; sampleable counts [8], final bytes 62,914,572, active split slots 7; zero oracle failures.
- [transition](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191516Z-profile-7430cb4a.json): 180 measured / 90 warmup; sampleable counts [8], final bytes 67,108,876, active split slots 8; zero oracle failures.
- [legacy](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191522Z-profile-a53cc907.json): 60 measured / 60 warmup; sampleable counts [2], final bytes 16,777,228, active split slots 2; zero oracle failures.
- [budget](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191526Z-profile-e9983416.json): 60 measured / 60 warmup; sampleable counts [8], final bytes 33,554,444, active split slots 0; zero oracle failures.
- [off](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191530Z-profile-2dc8a4bd.json): 60 measured / 30 warmup; sampleable counts [8], final bytes 33,554,444, active split slots 0; zero oracle failures.

The file labeled legacy above is the **two-slot array** capacity transition (one allocated texture); it is not legacy backend evidence. Explicit 2D backend evidence follows below. At 64 MiB, seven static maps reuse in all 180 normal frames; the eighth map renders fully. At 96 MiB, all eight static maps fit during the 0.5 m camera move/return oracle. At 36 MiB, all eight ordinary maps remain sampleable and no static map fits (33,554,444 total bytes). Cache off releases retained storage. Same-frame comparisons include animated avatars/materials; stable-object edit/remove/re-entry is covered by native/GPU fixtures rather than an authored live-world edit.

- [Visual check p4-flat-screenshot](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191319Z-p4-flat-normal-d986c910.png): matching room geometry and shadow structure; avatar animation differs between captures.
- [Visual check p4-flat-off-screenshot](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191530Z-p4-image-off-efdf330f.png): matching room geometry and shadow structure; avatar animation differs between captures.
- [Verified environment p4-flat-midday](E:/BoxxyViewer-Lighting/output/lighting-p3-foundation-2026-10-17/p4-flat-midday.json).
- [Verified environment p4-flat-timing-environment](E:/BoxxyViewer-Lighting/output/lighting-p3-foundation-2026-10-17/p4-flat-timing-environment.json).

### Decision and next work

Keep mode 4 opt-in and the saved/default mode at 0. Correctness is demonstrated for this scene and focused fixtures; **P4 performance acceptance and P4f remain open**. The stable/dynamic architecture is connected and testable, but this copy-based implementation is not a skybox optimization. Before broadening eligibility or shipping it, isolate dynamic submission/composition costs, evaluate a cheaper composition path (preserving nearest-depth semantics before PCSS filtering), and choose retained work by demonstrated cost saved rather than batch count. Share authoritative material dependency validation across lights before admitting stable alpha/masked content; do not reintroduce per-light sampler rescans. Fresh cull/sort remains mandatory here. Other GPU/driver timing and authored live static-caster mutation checks remain untested.

### Explicit legacy backend and restoration

[Legacy 2D capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T191648Z-profile-e7909962.json): array storage explicitly disabled, two allocated 2D textures, two split maps, 60 measured / 90 warmup frames; both shadows sampleable throughout, zero oracle failures. This is separate from the earlier two-slot array transition.

Final readback confirms all 161 original graphics values restored exactly, including mode 0 and original window-relative resolution 0; exact saved position/FOV, direction within 1e-5 and unlocked camera; Shared Environment with no local override; viewer logged in and running. Tests changed only local viewer state through MCP. The measured 1024 configuration is not the user's original window-relative shadow resolution; no original-setting FPS gain is claimed. Original memory budget is 64 MiB; mode 4 does not allocate retained targets beyond that budget.

Restoration evidence: [settings](E:/BoxxyViewer-Lighting/output/lighting-p3-foundation-2026-10-17/p4-split-verified-settings.json), [camera](E:/BoxxyViewer-Lighting/output/lighting-p3-foundation-2026-10-17/p4-split-verified-camera.json), [environment](E:/BoxxyViewer-Lighting/output/lighting-p3-foundation-2026-10-17/p4-split-restored-environment.json), [status](E:/BoxxyViewer-Lighting/output/lighting-p3-foundation-2026-10-17/p4-split-verified-status.json).
