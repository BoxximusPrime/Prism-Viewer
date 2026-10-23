# Projector cache composition and receiver validation - 2026-10-18

In progress, uncommitted. Scope: shared resource-lifetime publication, exact cache receiver validation, composition instrumentation, tests, controls/exports documentation and measured skybox evidence. Resource destruction must invalidate a cached lifetime result; membership uncertainty remains conservative. Reuse the existing rendering/composition paths until measurements justify replacing them. Native exact-cache/resource-publication tests, Release and MCP correctness validation pass. The final net-performance gate fails; see final results below.

## Epoch validation, image-copy composition

Release build1 passed. Fixed Midday, current saved skybox camera (different from the preceding sprint), 3440x1369, eight 1024 maps / 64 MiB, frozen TAA jitter. Native lifetime/publication tests and exact live oracle pass; normal reuse keeps all eight shadows sampleable. In 179 frame intervals, each cached slot receives roughly 25,000 dependency queries but only 716 full scans (about four per frame). Membership/pending movement remains checked for every receiver lookup.

| Run | Mode | Frame ms | Raster GPU ms | Dynamic GPU ms | Copy GPU ms |
|---|---|---:|---:|---:|---:|
| [p4-compose-time-0-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T192750Z-profile-ee65192c.json) | 0 | 12.275 | 0.973 | 0.000 | 0.000 |
| [p4-compose-time-1-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T192804Z-profile-dee607bc.json) | 4 | 12.918 | 1.154 | 0.887 | 0.091 |
| [p4-compose-time-2-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T192817Z-profile-7bddd0d8.json) | 4 | 12.951 | 1.199 | 0.970 | 0.095 |
| [p4-compose-time-3-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T192831Z-profile-940a3f57.json) | 0 | 12.307 | 0.771 | 0.000 | 0.000 |
| [p4-compose-time-4-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T192844Z-profile-913de922.json) | 0 | 12.546 | 0.975 | 0.000 | 0.000 |
| [p4-compose-time-5-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T192857Z-profile-8c2d4789.json) | 4 | 13.207 | 1.301 | 1.085 | 0.084 |

Each timing capture uses 300 warmup / 600 measured frames, diagnostics/oracle/shadow snapshots off. This revision alone still regresses; compare only within this camera/session. The next revision reuses scratch cull storage instead of constructing render-map vectors for every shadow call (including noncached calls), clears all temporary draw pointers after submission, and uses the existing fullscreen copy-depth shader to seed combined depth. Exact nonuniform D24 copy passes in the real GPU fixture. Image-copy/blit remains the fallback if that shader is unavailable. No shadow-resolution or lighting-quality reduction is part of this change.

## Rejected dynamic-pixel restoration experiment

Full-frame composition remained too expensive. The array backend now requests packed D24S8 (still four bytes per texel); unsupported packed allocation retries plain D24 and retains full-copy behavior. Static depth stays D24. On a static-key hit, stencil selects only pixels where the preceding dynamic submission changed depth. The copy shader restores those pixels from static depth and clears their marks; current dynamic draws mark new successful depth writes. On key/owner/view/storage changes, full restoration overwrites every pixel and resets the marks. Shader discard, occlusion and deformation are handled by actual rasterization rather than guessed caster bounds. Same-frame full-reference draws disable stencil and preserve the dynamic mask. Both front/back stencil configuration and enable state are restored.

Native storage/state/budget fixtures and the real GPU moving/disappearing caster and array-isolation checks pass. Legacy 2D targets still use full restoration. Cache admission now skips classification when storage cannot fit; unchanged submission order avoids sorting large draw snapshots. Release and live depth-oracle checks passed, including a camera transition. However, warmed full-resolution pairs averaged 12.009 ms cached versus 11.749 ms off (roughly 2.2% slower). Copy alone remained about 0.545 ms. The selective stencil implementation was removed; correctness without an overall gain does not justify its complexity. Same-format array-to-array image copies are the next measured experiment.


## Intermediate full-resolution comparisons

All rows below use the saved skybox pose, fixed Midday, 3440x1369 viewport, eight 3440-square maps, temporary 768 MiB budget, 300 warmup and 600 measured frames, diagnostics/oracle off. GPU scopes are inclusive. Compare each revision only within its own session; concurrent gaming and cross-session drift preclude causal comparisons between builds. No resolution reduction is used. The user's original 64 MiB budget cannot retain these full-resolution maps.

### Fullscreen D24 seed (build2)

| Run | Mode | Frame ms | Shadow CPU ms | Partition CPU ms | Raster GPU ms | Dynamic GPU ms | Copy GPU ms |
|---|---|---:|---:|---:|---:|---:|---:|
| [p4-seed-full-0-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T193430Z-profile-4a82fd8b.json) | 0 | 12.114 | 3.259 | 0.000 | 1.285 | 0.000 | 0.000 |
| [p4-seed-full-1-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T193443Z-profile-6273daa4.json) | 4 | 12.540 | 3.668 | 0.487 | 1.221 | 0.621 | 0.480 |
| [p4-seed-full-2-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T193457Z-profile-9e888235.json) | 4 | 12.837 | 3.739 | 0.464 | 1.172 | 0.547 | 0.492 |
| [p4-seed-full-3-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T193512Z-profile-922b7541.json) | 0 | 14.762 | 3.480 | 0.000 | 1.615 | 0.000 | 0.000 |
| [p4-seed-full-4-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T193528Z-profile-e2d7d11a.json) | 0 | 14.384 | 3.515 | 0.000 | 1.566 | 0.000 | 0.000 |
| [p4-seed-full-5-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T193546Z-profile-dfdd5b77.json) | 4 | 17.772 | 3.899 | 0.474 | 1.202 | 0.479 | 0.714 |

Correctness captures are linked by the saved MCP plan/result files in `output/lighting-p3-foundation-2026-10-17/`. All completed same-frame depth comparisons passed; ordinary reuse kept all eight shadows sampleable.

### Selective stencil restoration (build4; removed)

| Run | Mode | Frame ms | Shadow CPU ms | Partition CPU ms | Raster GPU ms | Dynamic GPU ms | Copy GPU ms |
|---|---|---:|---:|---:|---:|---:|---:|
| [p4-pixel-full-0-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T195056Z-profile-e56b27ba.json) | 0 | 11.523 | 3.084 | 0.000 | 1.205 | 0.000 | 0.000 |
| [p4-pixel-full-1-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T195108Z-profile-0022c03a.json) | 4 | 11.992 | 3.518 | 0.411 | 1.336 | 0.649 | 0.548 |
| [p4-pixel-full-2-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T195120Z-profile-b85e2c2e.json) | 4 | 11.969 | 3.529 | 0.415 | 1.322 | 0.665 | 0.544 |
| [p4-pixel-full-3-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T195133Z-profile-4b141bb4.json) | 0 | 11.939 | 3.301 | 0.000 | 1.290 | 0.000 | 0.000 |
| [p4-pixel-full-4-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T195146Z-profile-81ead52f.json) | 0 | 11.784 | 3.259 | 0.000 | 1.231 | 0.000 | 0.000 |
| [p4-pixel-full-5-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T195158Z-profile-f24bda9f.json) | 4 | 12.066 | 3.513 | 0.392 | 1.305 | 0.646 | 0.544 |

Correctness captures are linked by the saved MCP plan/result files in `output/lighting-p3-foundation-2026-10-17/`. All completed same-frame depth comparisons passed; ordinary reuse kept all eight shadows sampleable.

### Packed matching-array copies (build5; packed storage removed)

| Run | Mode | Frame ms | Shadow CPU ms | Partition CPU ms | Raster GPU ms | Dynamic GPU ms | Copy GPU ms |
|---|---|---:|---:|---:|---:|---:|---:|
| [p4-array-full-0-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200100Z-profile-4361a7c3.json) | 0 | 11.784 | 3.194 | 0.000 | 1.288 | 0.000 | 0.000 |
| [p4-array-full-1-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200113Z-profile-3adc69eb.json) | 4 | 12.194 | 3.557 | 0.409 | 1.504 | 0.834 | 0.564 |
| [p4-array-full-2-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200127Z-profile-a4b26cfd.json) | 4 | 12.285 | 3.612 | 0.414 | 1.629 | 0.953 | 0.561 |
| [p4-array-full-3-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200139Z-profile-bf282dc9.json) | 0 | 11.881 | 3.292 | 0.000 | 1.303 | 0.000 | 0.000 |
| [p4-array-full-4-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200151Z-profile-9f43235c.json) | 0 | 11.891 | 3.295 | 0.000 | 1.346 | 0.000 | 0.000 |
| [p4-array-full-5-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200204Z-profile-408422c1.json) | 4 | 12.290 | 3.602 | 0.410 | 1.500 | 0.812 | 0.572 |

Correctness captures are linked by the saved MCP plan/result files in `output/lighting-p3-foundation-2026-10-17/`. All completed same-frame depth comparisons passed; ordinary reuse kept all eight shadows sampleable.

## Final D24 milestone (build6, uncommitted)

Release build6 passed; executable SHA-256 `14c9869430562198018d0b619f7167f337607ea73a097a6cf33a7492ce409364`. [Build log](E:/BoxxyViewer-Lighting/output/p4-compose-build6.log). The final implementation removes packed/stencil storage and the selective-restoration helper. One-layer D24 retained arrays use direct same-format copies (guarded blit on older GL). Legacy 2D uses the existing fullscreen depth-copy shader with copy fallback. Identical ordered observations retain the previous vector and return the current one without another snapshot copy. Resource-epoch memoization, capacity-preserving scratch and no-room admission remain.

Three full-resolution pairs average **11.685 ms cached versus 11.273 ms off (3.66% slower)**. The net skybox performance gate **fails**. Cache remains experimental/default 0. No claim of recovered skybox FPS or completed P4 performance acceptance. Each capture uses 300 warmup / 600 measured frames; same fixed Midday, saved pose, viewport, settings, and temporary 768 MiB retention budget. Main render size in metadata is 2580x987; viewport remains 3440x1369. User stepped away during final testing; other application load is not controlled.

| Run | Mode | Frame ms | Shadow CPU ms | Partition CPU ms | Raster GPU ms | Dynamic GPU ms | Copy GPU ms |
|---|---|---:|---:|---:|---:|---:|---:|
| [p4-final-full-0-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200855Z-profile-e80753af.json) | 0 | 11.264 | 2.996 | 0.000 | 1.555 | 0.000 | 0.000 |
| [p4-final-full-1-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200907Z-profile-18c8d140.json) | 4 | 11.836 | 3.379 | 0.383 | 1.653 | 1.280 | 0.332 |
| [p4-final-full-2-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200920Z-profile-dc36cffc.json) | 4 | 11.664 | 3.343 | 0.367 | 1.574 | 1.198 | 0.340 |
| [p4-final-full-3-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200932Z-profile-702e43c4.json) | 0 | 11.289 | 3.089 | 0.000 | 1.581 | 0.000 | 0.000 |
| [p4-final-full-4-m0](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200944Z-profile-87578d34.json) | 0 | 11.266 | 3.097 | 0.000 | 1.525 | 0.000 | 0.000 |
| [p4-final-full-5-m4](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200956Z-profile-000e038f.json) | 4 | 11.556 | 3.285 | 0.352 | 1.477 | 1.126 | 0.310 |

### Functional evidence

- [oracle](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200734Z-profile-91c4bded.json): 120 frames, sampleable counts [8], cumulative oracle failures 0; final retained maps 7.
- [transition](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200800Z-profile-08c65ec8.json): 180 frames, sampleable counts [8], cumulative oracle failures 0; final retained maps 7.
- [normal](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200807Z-profile-8b77480a.json): 180 frames, sampleable counts [8], cumulative oracle failures 0; final retained maps 7.
- [full-normal](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200841Z-profile-9acca6e5.json): 120 frames, sampleable counts [8], cumulative oracle failures 0; final retained maps 8.
- [budget](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T201007Z-profile-5f8382ea.json): 120 frames, sampleable counts [8], cumulative oracle failures 0; final retained maps 0.
- [legacy-oracle](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T201015Z-profile-16c724d9.json): 60 frames, sampleable counts [2], cumulative oracle failures 0; final retained maps 2.
- [legacy-normal](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T201018Z-profile-17b8b865.json): 120 frames, sampleable counts [2], cumulative oracle failures 0; final retained maps 2.

The oracle runs at 1024 and leaves freshly rendered depth; normal captures separately prove actual reuse. Full-resolution normal has eight retained maps, 757,350,412 allocated projector bytes. The original 64 MiB/window-relative configuration has no room for retention: all eight remain freshly rendered and classification is skipped. Legacy two-map oracle and normal reuse pass. Camera transition moves 0.5 m then restores the saved pose. Native exact-key/lifetime, publication inventory, atomic allocation/storage budgets, guarded depth copy, and production-shadow GPU fixtures pass; `git diff --check` passes. No production build failed. Cross-driver/platform validation remains a release follow-up.

- [Mode 4 visual](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T200956Z-p4-final-m4-d6e2b489.png)
- [Mode 0 visual](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T201000Z-p4-final-m0-ea3781c4.png)

Visual inspection finds matching static floor/wall/plant shadow structure, without an obvious scrambled-lighting regression. Avatar animation differs between screenshots, so these are not pixel-identical image comparisons. Same-frame depth oracle supplies the exact bounded comparison. Environment evidence: [fixed Midday](E:/BoxxyViewer-Lighting/output/lighting-p3-foundation-2026-10-17/p4-final-midday.json) and [post-timing check](E:/BoxxyViewer-Lighting/output/lighting-p3-foundation-2026-10-17/p4-final-environment.json).

Next work should increase the stable work saved through shared authoritative material dependencies, or remove full-map composition with an exact common raw-depth union. Neither is implemented here. Receiver lighting is a separate, larger scope; do not add its inclusive timings to child scopes. Do not spend another sprint adding copy variants without evidence.

## Restoration and shutdown

All 161 original graphics values are verified restored, including mode 0, the 64 MiB budget and window-relative resolution. Camera position/FOV match exactly; directions are within 1e-5 and camera is unlocked. Shared Environment is restored with no local override. The viewer was closed through MCP as requested; no secondlife-bin process remains. [Verification](E:/BoxxyViewer-Lighting/output/lighting-p3-foundation-2026-10-17/p4-compose-final-verification.json). Graphics, camera, environment and shutdown responses are in the same artifact directory.
