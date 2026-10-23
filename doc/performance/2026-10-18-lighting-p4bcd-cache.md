# P4b/c/d exact cache implementation and fallback validation - 2026-10-18

Status: in progress, uncommitted. This sprint adds opt-in reuse; it does not close P4b/c/d acceptance.

## Implementation and review

Added per-slot exact physical depth records and four debug modes (off/default, forced refresh, reuse after preparation, additional empty-preparation skipping). Storage clears move behind the reuse decision, including legacy 2D maps; array layers retain independent contents. Captured owner/resource/layer/dimensions, shader, origin, projection, actual rigid model transforms, geometry lifetime/revisions and double-sided policy must match exactly. Only audited rigid untextured ordinary legacy/opaque-PBR paths qualify. Unsupported, dynamic, masked, face-pool and direct-glTF content always renders fresh.

Fresh cull/sort remains the entrant/exiting-caster authority in mode 2. Mode 3 skips only prior empty preparations with unchanged global resource/membership epochs and no unresolved movement. Nonempty preparation remains open because visibility/streaming/LOD side effects cannot simply be dropped. Reused images retain physical capture age but publish for the current main frame; shared receiver validity rejects late changed dependencies. Forced-refresh depth mismatches permanently reject reuse for the slot lifetime. Self-review caught missing depth-clamp rejection and early-return shader/color-mask/model-cache postconditions; final build includes those fixes.

## Checks

Native `test_projector_cache`, `test_projector_cache_diagnostics`, `test_shadow_dependency_policy`, `test_shadow_storage`, `test_projector_depth_readback`, `test_projector_submissions`, and `test_no_shadow` pass. The latter tests the production shared validity function's late cache rejection. `test_projector_cache_gpu` uses a hidden SDL/OpenGL context on RTX 5090 and the production opaque shadow shaders with inactive-hair stubs. Exact fresh depth, retained depth, layer isolation, moved/removed geometry and legacy/array parity pass. It is a depth lifecycle fixture, not full viewer cache-hit proof.

Release build passed. Main capture binary SHA256: `4cfeb572a839e31a7591a2b8df823bb3956fcf5ad6af6c43549c89ab08e1aa0e`. Final postcondition/diagnostic corrections are rebuilt separately and recorded below.

## MCP scene and captures

Brianconnais skybox; global camera (289292.830578804, 278769.29235839844, 1368.11572265625), saved orientation/FOV in [original camera](../../output/lighting-p3-foundation-2026-10-17/p4bcd-original-camera.json). Viewport 3440x1369, fixed `Deterministic Midday 2`, PCSS enabled, hair physics disabled. First two-slot test uses original 3440 maps, beyond the readback limit. Subsequent eight-slot tests use independent 1024 maps and frozen TAA jitter, then zero slots and legacy 2D storage. Oracle/depth diagnostics enabled. Warmups: 240 first/two and eight oracle, 120 reuse/preparation/legacy, 60 zero; sample counts below. No desktop input used.

| Capture | Frames | Reuse hits | Sampleable occupied slots over frames | Artifact |
|---|---:|---:|---:|---|
| p4bcd-oracle | 120 | 0 | 240/240 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T173822Z-profile-3511a8d2.json) |
| p4bcd-eight-oracle | 120 | 0 | 840/840 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T173945Z-profile-7876875f.json) |
| p4bcd-eight-reuse | 120 | 0 | 840/840 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T174001Z-profile-b8364e0c.json) |
| p4bcd-eight-prep | 120 | 0 | 840/840 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T174018Z-profile-d0ea6c97.json) |
| p4bcd-zero | 30 | 0 | 0/0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T174054Z-profile-1fcd1a33.json) |
| p4bcd-legacy | 60 | 0 | 120/120 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T174059Z-profile-3ffab260.json) |

All seven occupied skybox maps are unsupported for the rigid-only cache; six contain rigged batches. No exact-cache oracle pairs or live hits occurred. Existing consecutive fresh-depth diagnostics report zero differences without submitted changes. This is fallback coverage, not supported-key completeness or performance proof. Modes 2/3 keep every occupied slot sampleable; zero capacity publishes none and legacy capacity publishes two.

Images [fresh](../../.logs/viewer-mcp/20261018T173945Z-p4bcd-fresh-ef1f510a.png) and [reuse-mode fallback](../../.logs/viewer-mcp/20261018T174002Z-p4bcd-reuse-ca90730a.png) show consistent room/projector shadows; avatar animation differs. No claim of pixel-identical whole frames. No warmed timing comparison is warranted with zero hits; synchronous diagnostic captures are not optimization measurements and another game is running concurrently.

## Remaining acceptance

- Obtain in-viewer supported rigid hits and exact-key forced-refresh oracle pairs, including moving/deleted/entering casters and camera/storage/owner changes.
- Extend eligibility through audited depth-relevant alpha/material and other required paths, preserving conservative fallback for unknowns.
- Measure net benefit with diagnostics/readback off, matched visuals and repeated warmed samples.
- Implement nonempty preparation reuse with explicit visibility, texture-streaming and LOD side-effect preservation; empty-only skipping does not close P4d.
- Broader devices remain untested. Keep cache mode 0 by default.

## Final build and restoration

Final Release SHA256 `118422e7ce8fe152185ac3af95a558070a80ca3837fa71738ccef66e371534ed` passes an additional 120-frame smoke after 240 warmup frames, verified Midday and matching viewport. [Final raw capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T174507Z-profile-a0d66823.json). Seven occupied maps remain sampleable and fresh; no cache hits. Total measured functional samples this sprint: 690, excluding warmups. No live-supported-key oracle pair or performance gain was established.

All 160 original graphics values match exactly; the new 161st value, cache mode, is 0. Camera position is exact, orientation differs by 0.000054 degrees, and its original unlocked state is restored. Shared Environment is active with no local override or pending restoration. Viewer remains running. Final restoration evidence: [settings](../../output/lighting-p3-foundation-2026-10-17/p4bcd-final-settings.json), [camera](../../output/lighting-p3-foundation-2026-10-17/p4bcd-final-camera.json), [environment](../../output/lighting-p3-foundation-2026-10-17/p4bcd-final-environment.json).


## Subsequent interpretation correction

The material-support sprint found that the old raster gate rejected the driver's single returned polygon-mode value before material eligibility could be evaluated. Therefore the zero-hit result above does not establish that material content alone disqualified every skybox map. Six maps did contain rigged batches, but eligible static maps were also blocked by that gate. See [the follow-up investigation](2026-10-18-lighting-p4-material-cache.md).
