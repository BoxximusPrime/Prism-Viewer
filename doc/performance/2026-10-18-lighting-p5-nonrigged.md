# P5 nonrigged opaque submission - 2026-10-18

Profiling complete; candidate rejected and reverted. No runtime speedup claimed. Added low-frequency legacy/PBR children under ordinary nonrigged opaque submission. Caching remains mode 0. Measure at fixed Midday and saved skybox pose before choosing the next change.

Baseline child timings: legacy 0.343-0.353 ms; PBR/glTF 0.113-0.115 ms; nonrigged total 0.479-0.492 ms. Candidate removes category-level matrix resets from ordinary nonrigged legacy shadow submission. One pass-level base reset surrounds unchanged pushUntexturedBatches calls in original category order. Per-draw transform selection, deformation/capture setup, contiguous range merging and actual GL submission remain unchanged. Focused captures and rigged paths keep renderObjects dispatch. No GLTF/material state changes, GL locations, worker jobs or resource lifetimes are introduced.

Connected-system self-review: renderObjects wraps pushBatches(type,false,false), which delegates directly to pushUntexturedBatches, with matrix resets before/after. The candidate preserves that boundary around the whole ordinary pass; applyModelMatrix already handles model-pointer transitions. registerFace assigns region matrices for static geometry and drawable/root matrices for active geometry; associated precision transforms are unchanged during submission. No callbacks or geometry updates occur between these category calls. Hair setup is still executed per actual draw, including its mandatory zero reset. PBR/glTF follows through its existing renderGLTFObjects wrapper and receives restored base state.

Native dispatch parity checks cover empty categories, null model, repeated/changed transforms, initial foreign state, final restoration, and unchanged rigged/focused dispatch. Existing production batching and hair-transition fixtures pass. Instrumented baseline and candidate Release builds passed; candidate native and live correctness checks passed, but performance did not improve. Candidate code and its dedicated fixture are archived in the session directory, not retained in production.

## Measurements and decision

Fixed Midday, saved Brianconnais skybox camera, foreground 3440 x 1369 viewport / 2580 x 987 rendering, RTX 5090 / NVIDIA OpenGL 617.14. Camera global position (289292.97753334045, 278771.3439941406, 1367.813232421875), vertical FOV 60 degrees. Original graphics quality, eight projector slots, PCSS enabled, cache mode 0, comparison/diagnostics disabled, TAA jitter frozen. Both builds contain identical coarse profiling scopes. Each run uses 300 warmup and 600 measured frames; raw start/end sky metadata confirms Deterministic Midday 2. No build or GPU fixture overlaps captures.

| Build/run | Frame mean ms | Frame p95 ms | Legacy CPU ms | PBR/glTF CPU ms | Raw artifact |
|---|---:|---:|---:|---:|---|
| baseline 1 | 10.644 | 11.630 | 0.343 | 0.113 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T040142Z-profile-d8323002.json) |
| baseline 2 | 10.675 | 11.642 | 0.350 | 0.115 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T040153Z-profile-48e14a48.json) |
| baseline 3 | 10.748 | 11.843 | 0.353 | 0.115 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T040204Z-profile-f5820cec.json) |
| candidate 1 | 10.852 | 12.058 | 0.352 | 0.113 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T040756Z-profile-7a7c93d7.json) |
| candidate 2 | 10.880 | 12.129 | 0.356 | 0.114 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T040808Z-profile-2821f53b.json) |
| candidate 3 | 10.858 | 12.217 | 0.352 | 0.112 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T040820Z-profile-1bae4733.json) |

Mean legacy submission **0.349 -> 0.354 ms**, nonrigged total **0.486 -> 0.491 ms**, projector submission **0.903 -> 0.912 ms**. Frame mean **10.689 -> 10.864 ms**; mean of per-run frame p95 **11.705 -> 12.135 ms**. No improvement; reverted the dispatch optimization. Do not claim the small regression is conclusively caused by the candidate: this is sequential before/after across a restart, not randomized A/B/A, and live animation/streaming/system load are uncontrolled. The measured result is enough to reject added code without demonstrated benefit.

Retain only the useful legacy/PBR child timings and their MCP documentation. Final production source exactly matches the measured instrumented baseline. Do not add workers, geometry repacking or new multi-draw paths based on the coarse timings alone. The next P5 gate needs actual submitted-draw counts, compatible groups and state-transition evidence in the dominant legacy path. This sprint does not resolve those distributions or establish a worthwhile next batching change. Caching stays parked/off; broader P5 performance acceptance remains conditional. Avoid further speculative matrix-reset tuning in this scene.

## Correctness, build and restoration

Native candidate dispatch test passed serial state equivalence for empty/null/repeated/changed model categories, incoming foreign state and final reset, with focused/rigged fallback. Existing shadow batching tests passed including SSS identity boundaries and platform limits; hair setup/physics/shader transition tests passed. Candidate functional capture retained eight sampleable shadows in all 120 measured frames (60 warmup). No shader or resource-layout change was made; broad shader suites were not repeated. Self-review; reviewer agent remains paused.

[Functional capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T040823Z-profile-d5eb20ba.json). [baseline image](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T040205Z-p5-nonrigged-baseline-94926f25.png) [candidate image](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261019T040823Z-p5-nonrigged-candidate-871038a6.png) show consistent floor/wall/plant shadow structure with no obvious regression; avatar pose differs. Only one scene/GPU was measured; live hair deformation and other GPUs were not validated.

Baseline executable SHA-256: `120f80f6d1b51c035f9cc44db118f6389d30607afc5ebe074ecd770c065c0bb5`.

Candidate executable SHA-256: `44938df7d0011886e5cafb97687156897b98f150966f3beeabbfded9412709b7`.

[Instrumented baseline build](E:/BoxxyViewer-Lighting/output/lighting-p5-nonrigged-2026-10-19/profile-build.log), [candidate build](E:/BoxxyViewer-Lighting/output/lighting-p5-nonrigged-2026-10-19/candidate-build.log), [restored final build](E:/BoxxyViewer-Lighting/output/lighting-p5-nonrigged-2026-10-19/final-build.log). Final Release rebuild passed. Executable SHA-256: `710cc5cac2837cffe6719fa96a9a809dfca4effba300dff050c4026e6a2a3264`. Final pipeline source is byte-for-byte equivalent after newline normalization to the instrumented baseline used for the three baseline captures; no additional live run was performed after restoring it.

All 161 original graphics values verified equal. Original camera position/FOV match exactly, directions differ by less than 1e-5, camera unlocked. Original environment selection/local-override status restored, no pending load. Native viewer_restore and MCP quit succeeded; no viewer process remains. [Session artifacts](E:/BoxxyViewer-Lighting/output/lighting-p5-nonrigged-2026-10-19) include full saved/restored settings and rejected experiment sources.
