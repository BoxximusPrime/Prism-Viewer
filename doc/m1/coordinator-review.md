# M1 coordinator review — 2026-11-03

Historical review before the presentation investigation. The [completion review](completion-review.md) closes M1's offline acceptance checks and supersedes the open camera/focus and presentation items below. Earlier raw measurements remain unchanged.

This is an independent source review and verification by the coordinator of the GPT-6.1 Terra implementation worker's changes. The coordinator writes this review; it is not independently reviewed itself.

The implementation adds an offline Win32/D3D12/NVRHI scene renderer, a bounded mesh upload and retirement path, and an authored avatar experiment. Production code remains Prism-owned; the existing viewer is a behavior reference and opt-in terrain fixture oracle. RmlUi is still a documented future UI choice.

Reviewed the connected scene loader, mesh generators, renderer and window loop, shaders, CMake targets, batch launchers, CPU pose pool, avatar GPU experiment, and their checks. The review focused on generation-safe handles, queued data ownership, GPU completion before reuse, presentation completion before resize, finite and bounded fixture parsing, normal transforms, CPU/GPU agreement, and measurement boundaries.

Corrections made during review include inverse-transpose normals for nonuniform scales; terrain identity and triangle-matching placement; bounded fixture reads; root constants within NVRHI's size limit; stale mesh generation rejection; recoverable upload backpressure; separate wait and reporting costs; and explicit presentation fencing after an observed validation failure during resize. The avatar experiment gained genuinely different fixture outfits, a direct serial baseline, exception-safe partial thread construction, documented borrowed lifetimes, and generation-checked pose publication.

Independent verification used `build/review`, retaining its separately fetched pinned dependencies and excluding the legacy fixture generator:

```powershell
cmake --build build/review --config Release --parallel 2
ctest --test-dir build/review -C Release --output-on-failure
```

After the final bounds, fixture-binding, capture, and presentation changes, all six tests passed: terrain replay, scene parsing, CPU avatar work, GPU avatar deformation/image agreement, the original direct/indirect compute proof, and renderer replay. The renderer test exercises depth and normal shading, changing transforms, stale handles, 160 distinct meshes, upload backpressure, and resource turnover. The saved scene and authored avatar images were also inspected. The avatar images are synthetic tube meshes, not evidence of representative human-avatar appearance.

The coordinator also built the worker's validation configuration and independently ran its six tests with D3D12 and NVRHI validation enabled; all passed. The following additional validation runs passed real OS resize/minimize/restore and the newly presented avatar path:

```powershell
cmake --build --preset validation --parallel 2
ctest --preset validation
& .\build\validation\Release\prism.exe --visible-smoke --capture .\build\review\renderer-visible.bmp
& .\build\validation\Release\prism_avatar_gpu.exe --test-presented
```

Routine renderer tests now use a hidden window and synthetic minimize/restore notifications. The explicit visible smoke above exercises the actual OS window transitions. These are separate checks; hidden notifications alone do not prove real minimize behavior.

After the final CSV-only addition of viewport dimensions, the coordinator rebuilt the affected renderer target and reran its test successfully.

An attempted manual camera/focus desktop check was stopped with Escape and was not completed. Automated window tests continued separately. The user later reported a game running during exploratory measurements; those measurements are not valid controlled performance evidence. The user then closed the game and authorized the remaining checks. Only replacement captures made after that point may support performance conclusions.

The coordinator independently parsed all five CPU, offscreen GPU, and presented GPU captures and checked that every declared case has exactly 1000 measured samples per run. Recomputed results agree with the worker's summary: at 64 varied synthetic avatars, four workers reduce the median pose/palette/bounds critical path from 0.0773 to 0.0317 ms. Eight workers do not improve that median. At 16 avatars, the four-worker p99 regresses, so the median crossover alone is not a safe scheduling rule. These isolated results do not establish an integrated viewer frame-time improvement.

For 64 varied avatars with depth and color passes, median GPU scene time is 0.038016 ms for vertex skinning and 0.047712 ms for compute skinning. Compute is not the preferred path for this fixture. Presented median frame intervals are approximately 10.932 and 10.994 ms respectively, with substantial pacing/variation; there is no credible whole-frame skinning win. CPU/GPU scopes overlap and are not added to infer frame time. Broad GPU scaling is measured offscreen; only the declared 64-avatar case has repeated presented pairs.

Verified all 58 source, binary, and artifact identities in the [capture manifest](../performance/artifacts/2026-11-03-m1/capture-manifest.json). Re-running `python tools/summarize_m1.py` reproduced the saved summary byte-for-byte from the compressed raw captures. Every scene run contains 1300 unique frames at 1280×720, with 1000 after warmup. Scene frame medians vary from approximately 8.47 to 12.85 ms and per-run p99 from 9.11 to 16.76 ms; this instability prevents a reliable presented-performance claim. The final report must use these viewport-recorded captures, not the superseded exploratory scene results.

Verdict: no remaining blocking code finding for the bounded M1 offline foundation. It is ready to use as uncommitted work in progress. Synthetic fixture correctness and scaling do not establish live SL compatibility or an advantage over Boxxy. The controlled M0 baseline and matched viewer comparisons remain open.

Not checked: live authentication/content, representative complex avatars/materials, manual camera/focus interaction after the interrupted desktop check, other GPUs/drivers, or long-duration memory/residency behavior. Logical buffer and retained upload-pool counters do not measure actual OS residency. RmlUi and hot reload remain planned work.
