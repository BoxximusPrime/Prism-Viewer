# Retained render scene architecture

Prism will retain scene data across frames, publish explicit changes, and progressively move visibility and draw-command construction onto the GPU. The objective is to remove recurring CPU work while preserving the current geometry, animation, material, transparency, and resource-lifetime behavior. C++ and DirectX 12 remain the implementation platform.

## Evidence and target

The final 10 seconds of capture `20261107-041108-595-14776-0` contain 131 frames at 3440 × 1369 with shadows off and 70–71 avatars. Assets were still loading. Mean CPU time before presentation was 75.44 ms; GPU renderer time was 9.71 ms. These overlap and must not be added.

| Work or count | Mean per frame |
| --- | ---: |
| Indirect preparation | 23.29 ms |
| Record processing within indirect preparation | 22.11 ms |
| Draw preparation | 16.29 ms |
| Avatar begin and finish | 14.35 ms |
| Main draw-command recording | 4.29 ms |
| Indirect records | 51,841 |
| Indirect submissions | 32,833 |
| Skin matrix uploads | 39.20 MB |

Cache-key construction and validation account for 65.1% of sampled record-loop time. These are rotating 1-in-64 samples, not exact full-loop cost estimates. Even frames with more than 99% record-cache hits averaged 22.66 ms of indirect preparation. About 72% of main-view faces before merging entered the transparent path.

Twenty FPS requires a frame interval of 50 ms. The engineering objective is to reduce recurring frame preparation substantially and leave room for shadows, GTAO, and further rendering features. The current capture establishes bottlenecks, not a guaranteed speedup or a final frame-rate ceiling.

## Starting architecture

At the start of this work, the renderer borrowed a frame-local instance list, reconstructed visible face lists, checked materials, assembled records, and uploaded changed tables. The existing persistent-record cache retained values but discovered changes by inspecting faces. Position-based caches lost correspondence when instance ordering changed.

The compute culler receives CPU-prepared records and writes zero-length draws for rejected records. It does not eliminate CPU preparation. Main submissions bind one index-buffer page at a time. Transparent ordering limits page grouping, leaving many tiny batches.

Avatar workers already evaluate poses in parallel. Their output still passes through per-component publication and world updates, followed by renderer-side palette collection and packing. Mesh bindings can require different skin palettes, so they cannot simply share one interchangeable matrix array.

## Milestone 1 Scene identities and change publication

Status: implemented on 2026-11-07. Persistent GPU tables and GPU-built draw lists are covered by the later milestones below.

Introduce stable render identities and explicit content revisions at scene publication. Identity must survive list insertion, removal, camera movement, and pose updates; a new object lifetime must receive a new identity. Appearance, mesh, hide, alpha-mode, and texture-binding changes publish a content revision. Pose-only updates do not invalidate material content.

The renderer retains per-object material records under this identity. Texture readiness, removal, and replacement explicitly invalidate affected dependents, including transitions from a fallback image. Unversioned fixture and diagnostic callers retain a checked compatibility path so mutable inputs remain correct during migration.

The first slice establishes this contract and removes repeated face-key and surface-content inspection for unchanged versioned objects. Milestone 2 replaces the frame-local GPU record layout. CPU face enumeration and view-order construction remain until milestone 4; completion of this slice must not be described as completion of the retained GPU scene.

Acceptance: warm versioned objects require zero material-key checks; inserting or removing another object causes no unrelated cache misses; pose and camera changes do not invalidate content; texture and material changes affect the correct dependents; reused IDs cannot inherit previous lifetimes. Cache storage and dependency tracking are reclaimed when objects disappear.

Implemented in `WorldScene` publication and the renderer's indirect material cache:

- Process-wide render identities distinguish object lifetimes, including scene resets. Explicit content revisions cover mesh, appearance, hide, alpha, terrain, and texture-binding changes.
- Retained records use these identities instead of positions in the frame list. Unchanged versioned records bypass material-key construction and surface inspection; material-slot generation checks remain in place.
- A reverse texture dependency index invalidates affected objects when uploads become ready or textures are removed. Removed scene objects release their retained records and dependency entries.
- Capture counters report content checks, reuse, source updates, retained objects, and texture dependency edges.

The 80,000-face crowd fixture verifies zero content checks for warmed versioned objects and only one rebuilt record when inserting one object into its merged 10,000-record workload. Additional assertions cover list reorder/removal, camera motion, pose publication, content mutations, LOD and lifetime changes, texture residency transitions, and cache reclamation. Direct-versus-indirect image comparisons cover texture invalidation and transparent ordering.

This establishes the change-publication contract; it still walks the instance list, assembles dynamic records, and rebuilds frame-local draw ordering. Changes invalidate an object's material records, rather than individual faces. A representative live-crowd performance gain has not yet been measured.

Validation on 2026-11-07: Release and graphics-validation builds succeeded. Each configuration passed 26 selected graphics tests plus the performance-capture unit test (27 per configuration). This includes direct and indirect rendering, crowd and avatar fixtures, shadows, HUD, occlusion, index pages, residency, logout, and capture serialization. Some graphics runs overlapped, so their durations are not performance benchmark results. Logs and build/source fingerprints are recorded in `build/retained-scene-verification.json`.

## Milestone 2 Persistent tables and separate dynamic data

Status: implemented and validated on 2026-11-07, with lazy publication of records when first needed by a view.

Separate stable mesh ranges, material and texture references from dynamic object transforms, bounds, pose references, and view-dependent order. Use stable slots with generation checks and explicit create/update/remove operations. Keep camera matrices in per-pass constants rather than embedding camera-dependent matrices in every persistent object.

Maintain versioned updates across all in-flight frame slots. Coalesce dirty ranges before upload; retire resources only after the GPU fences that reference them complete. Persistent data remains subject to the existing memory budgets.

Acceptance: moving the camera in an otherwise unchanged scene causes no material rebuilds or static draw-table uploads. Animation changes dynamic data only. Main view, shadows, probes, and HUD use the same authoritative content with their own visibility and pass constants.

The implementation separates 80-byte static draw records, 176-byte dynamic object records, shared material values, and an 8-byte main-view command stream. Camera matrices live in pass constants. Bounds and palette/morph offsets live in object records, so animation does not rewrite each face's static description. The command stream retains existing transparent order and records merged index counts independently of static face data.

Generation-checked CPU handles allocate stable slots. Three independent dirty sets track which ranges each GPU frame still needs; writes and buffer replacement occur only after that frame's fence completes. Material references keep slots alive while retained faces use them. Departed objects release their records and dependencies. Storage stays within the existing 65,536-slot table bounds; pressure can reclaim records not referenced by the current frame, and draws that cannot be admitted retain the direct fallback.

Main-view and shadow submissions share these tables. Probe and HUD draws also read them, with their own pass constants and HUD pick IDs, while preserving individual draw submission and existing refresh/ordering policies. Direct rendering remains the compatibility and comparison path. Records are published when first needed by a view; first visibility, content arrivals, or cache pressure may require static uploads. Camera movement among already-published records does not.

Validation fixtures exercise generation reuse, delayed updates across all three frame slots, coalesced writes, capacity exhaustion, removal, camera/list changes, single-object movement, animated palettes/morphs, transparency, and HUD picking. Both Release and graphics-validation configurations passed 30 selected tests, including image comparisons, reflections, streaming/residency, teardown, and capture serialization. A final vertex-shader optimization changed only `scene_indirect_vs.dxil`; all 12 affected checks passed again in each configuration. It applies world and view transforms to the vertex instead of composing full matrices per vertex.

The warmed 80,000-face fixture verifies zero static draw/material/object uploads for camera motion and list reordering. A single moving object uploads one 176-byte dynamic record to each frame snapshot; inserting one object uploads one 80-byte draw record and one 176-byte object record. The three-instance pose/morph fixture verifies zero static draw/material uploads across 15 warmed animated frames, with at most 528 dynamic object bytes per frame. These are upload-volume and correctness results, not a predicted live FPS improvement. Logs, source/build fingerprints, and fixture evidence are in `build/retained-tables-verification.json`.

GPU visibility/compaction and removal of CPU face-list construction remain milestone 4 work. Palette expansion and uploads remain milestone 5 work. A controlled live/frozen-crowd timing comparison has not yet been performed; concurrent correctness-test timings are not performance results.

## Milestone 3 Ordered indirect submission across geometry pages

Status: implemented, measured and validated on 2026-11-07.

Remove the requirement for a CPU submission whenever the index-buffer page changes. Use an indirect command signature containing an index-buffer view plus an indexed draw. NVRHI's public D3D12 native-command and volatile-buffer hooks provide the integration point without modifying the dependency.

Retain transparent depth order and deterministic tie order. Opaque coplanar ties must retain existing behavior. No unrestricted material/page sort may silently change those semantics. Keep the current renderer as a comparison path during migration.

Acceptance: submissions scale with actual pipeline/pass boundaries and bounded command chunks, rather than page switches in the face list. Compare both CPU command-recording time and GPU execution time; fewer API calls alone are insufficient.

Main-view GPU command generation writes 36-byte arguments when batches cross pages: a 16-byte index-buffer view followed by the indexed draw. Views whose batches already stay on single pages automatically retain the compact 20-byte argument format and NVRHI submission path. Persistent draw records expand from 80 to 96 bytes to retain the immutable page address, size and format. The same index-buffer signature consumes CPU-built shadow commands. Within a 36-byte stream, single-page batches select a draw-only signature with the same stride, avoiding redundant index bindings. Argument allocations include the trailing padding required for that signature's 16-byte starting offset, and submission checks the complete offset/count/stride range. Main batches span pages until a pipeline/pass boundary, direct fallback, or existing draw-capacity limit; shadow batches also preserve their shader-kind boundaries. No geometry duplication or monolithic index allocation is required.

Opaque main draws retain input order instead of sorting disjoint objects into page groups. Transparent depth order, stable ties, face merging and fallback positions are preserved. Every referenced page stays alive through the submitting frame's fence, including pages other than the batch's first page. The native call refreshes NVRHI volatile constants before execution and clears its state cache after commands that reset the index binding. The draw-only fast path leaves bindings intact. Subsequent fallback, probe, HUD and main draws rebind through NVRHI normally.

The previous page-bound path remains available with `--page-bound-indirect` for normal viewer/replay runs and through the fixture's runtime switch. Captures identify the mode per frame and in the initial manifest. Both paths use the same retained scene and visibility logic; the comparison path retains the original 20-byte argument format. Probe/HUD draws still issue individual submissions, and CPU face traversal remains milestone 4 work.

The crowd fixture compares both paths and direct rendering for overlapping coplanar and blended faces, mixed indirect/direct fallback, restored pages, mesh retirement and new generations. It also fills all 65,536 argument slots, ending with a fixed-page batch inside a cross-page stream, and compares pixels against the page-bound path. Its controlled benchmark uses 4,096 transparent draws in alternating-page and single-page arrangements, with identical geometry and camera and 300 measured frames per mode/case in ABBA order. Shadow fixtures place the floor and caster on different pages and compare images and submission counts.

The isolated Release benchmark on the RTX 5090 reduced alternating-page API submissions from 4,096 to one. Mean main command recording fell from 0.473 to 0.015 ms; renderer CPU before Present fell from 2.858 to 2.156 ms (24.6%). GPU renderer time increased from 0.045 to 0.094 ms, an absolute cost of 0.049 ms. This is an explicit CPU/GPU tradeoff, not a claim that fewer submissions make GPU work free. The compact single-page path retained one submission: command recording was 0.0114 versus 0.0115 ms, GPU transparent work 0.0191 versus 0.0189 ms, and total GPU renderer time 0.0463 versus 0.0485 ms. Timings and integrity checks are saved in `build/cross-page-benchmark.json`. The synthetic fixture has 65,536 triangles and does not predict live-crowd FPS.

Release and graphics-validation builds each passed the 30 selected regression checks. After the final compact-format selection change, 14 affected graphics checks passed again per configuration (including the isolated Release crowd benchmark). Full-suite correctness runs overlapped; the reported benchmark ran separately after builds and other graphics runs finished. Source/build fingerprints, logs and scope are recorded in `build/cross-page-verification.json`. Main/shadow submissions are complete for this milestone; CPU draw-list construction and individual probe/HUD submission remain future work.

## Milestone 4 GPU visibility and draw-list construction

Status: implemented, measured, and validated on 2026-11-07.

Select visible records directly from retained scene tables, compact eligible commands, and execute GPU-produced counts. Reuse scene content for main, shadow, and probe views. Keep coarse CPU visibility where it avoids unnecessary simulation or publication.

Transparent ordering requires an ordered selection/sort with stable ties. Unordered atomic append cannot replace the existing transparent stream. Introduce occlusion changes separately with conservative bounds and tests for camera cuts, animated objects, and newly resident content.

Acceptance: CPU face visits and record assembly no longer scale with every visible face on unchanged frames. Compare exact rendering behavior before introducing optional approximations. Report work moved to the GPU as well as CPU work removed.

M4 implementation (2026-11-07): versioned world objects retain their complete face records and classification until content, texture residency, or geometry-page publication changes. Warm frames update object transforms, input ordinals, coarse per-view visibility masks, and skin section centers. They do not expand those objects into CPU face lists or revisit their material/draw records. CPU frustum/occlusion tests, cascade fitting, and palette admission remain per-object work. HUD picking retains its existing face path.

The GPU reads the retained scene directly for the main view, each shadow cascade, and reflection-probe faces. A bounded bitonic sort preserves input order for opaque ties, section-depth order and input ties for transparency, and the existing two-stage probe order (probe depth followed by main-camera section depth). Compatible adjacent ranges merge after sorting. Group prefix scans compact commands into pipeline-specific ranges; `ExecuteIndirect` reads GPU-produced counts. Diagnostic atomics never choose transparent order. UAV barriers explicitly connect dependent compute dispatches, including when NVRHI reuses a binding set. View and sort parameters use root constants.

Draw records are now 112 bytes (including the local section center); object records are 192 bytes (including view masks, ordering, and the dynamic center offset). Skinned section centers are uploaded separately as float3 values, leaving static records unchanged during animation. Every selected object's geometry page and descriptor resources remain alive through its frame fence. Counters are collected with normal frame completion, without a visibility readback wait.

The initial M4 implementation used 65,536-slot bounds and required packed index pages. The follow-ups below replace that fixed capacity with a memory-derived budget and permit original mesh index buffers. If the coarse-visible union exceeds the scene-table budget or a world input is unversioned, the whole view uses the existing CPU path. This preserves geometry and ordering across fallback boundaries; it can engage before the older merged-draw limit. Off-camera cached records are reclaimed when admission needs room. `--cpu-visibility` provides an M3 comparison on normal viewer/replay runs; `--page-bound-indirect` also selects the compatibility path. Live captures report whether GPU construction actually ran.

The new GPU oracle checks exact arguments and counts against CPU selection/sorting/merging at 0, 1, 255, 256, 257, 4,097, and 65,536 records, for all four view types with merging enabled and disabled. Renderer comparisons use the M3 retained transform path as their pixel oracle. They cover camera cuts, input reordering, hidden/material/texture changes, moving objects and skin centers, shadows, unavailable pages, capacity fallback, mesh retirement, and reused resource slots. Reflection-probe and versioned terrain fixtures also exercise the new path. GPU work and warmed CPU work are measured separately in ABBA benchmark blocks; final evidence is recorded in `build/gpu-visibility-verification.json`.

The final standalone Release run used 4,096 objects and 32,768 faces at 1280 × 720, with 200 measured frames per mode/case in ABBA order on the RTX 5090. Warmup frames are excluded. The retained extent remained 65,536 slots after the capacity regression, so GPU sorting also scanned vacant slots.

| Fixed workload | M3 renderer CPU | M4 renderer CPU | M3 total GPU | M4 total GPU |
| --- | ---: | ---: | ---: | ---: |
| Transparent, shadows off | 6.132 ms | 1.033 ms | 0.566 ms | 0.627 ms |
| Mixed opaque/blended, shadows on | 6.568 ms | 1.021 ms | 0.371 ms | 0.592 ms |

Renderer CPU time fell by 83.1% and 84.5%, respectively. CPU section expansion fell from 32,768 visits to zero; the record loop also had zero visits on warmed M4 frames. Main draw and triangle counts matched between modes. Total GPU time increased by 0.060 ms and 0.222 ms. CPU and GPU times overlap. These workloads isolate renderer preparation and exclude live avatar/world simulation; they do not establish a crowded-region FPS gain. Individual block measurements are retained in `build/streaming-review/gpu-visibility/analysis.json`.

Release and D3D12-validation builds each passed all 31 selected regression checks. After the final root-constant and center-upload accounting change, the 14 affected checks passed again in each build, followed by an isolated Release visibility/benchmark run. The final source/executable/shader hashes remained unchanged throughout those checks. Details and logs are indexed in `build/gpu-visibility-verification.json`; the comparison graph is `build/streaming-review/gpu-visibility/gpu-visibility-comparison.png`.

## Milestone 5 Avatar pose publication

Status: implemented, measured, and validated on 2026-11-07. GPU palette expansion is enabled by default.

Retain attachment content and bind data. Publish changing joint transforms, placements, and morph parameters through stable pose storage. Prototype GPU expansion of mesh-specific skin palettes using immutable joint remaps and bind matrices. Reuse those results across passes.

Bounds generation must remain consistent with poses. A GPU bounds path needs conservative CPU bounds and explicit dependencies before visibility. CPU joints needed for interaction, attachments, procedural constraints, and names remain available. Avoid GPU readbacks that stall the frame.

Acceptance: reduce palette expansion, copies, upload volume, and component-publication work while preserving animation and deformation. Measure the CPU critical path; summed worker durations are not additive frame costs.

The implementation publishes one immutable joint snapshot per actor, shared by every skin in that pose. Shape/content changes prepare bind transforms and remaps once, including the scale-free joint transforms required by rigid system eyes. The CPU palette oracle still supplies exact influence bounds and transparent section centers, but static bind-space conversion is no longer repeated during evaluation. Published snapshots remain immutable while referenced; exclusive backing storage is reused.

The renderer uploads shared joints and compact expansion jobs instead of copying every certified mesh palette. A compute dispatch expands all admitted jobs into the frame's palette buffer, reused by main, shadow, probe and HUD passes. Each frame slot owns its binding-table snapshot and output buffer, updated only after its normal fence. Binding lifetimes are weakly tracked and retired tables are repacked on content changes. Capacity/certificate failures use CPU palette upload; `--cpu-skin-palettes` selects that path for comparison. CPU bounds remain authoritative and no GPU readback is needed for visibility.

Actor/coordinator draw records retain capacity and unchanged content references. World publication caches component destinations, with topology and render-identity checks before reuse. Mesh/shape/LOD changes, lifetime replacement, removals and logout invalidate or refresh these destinations. Morph weights keep the existing checked publication path; GPU morph application remains unchanged.

The controlled Release replay used 32 avatars cycling two captured outfits at 1280 × 720, with a fixed camera/pose time, shadows on, VSync off, and no UI. Two runs per mode used 3,000 warmup frames followed by 600 captured frames; the final screenshot frame was excluded from timing. All six runs had identical settled texture, instance, triangle, and candidate counts, with GPU visibility active and no fallback or dropped draws. An earlier baseline was still loading textures and was excluded from the renderer comparison.

| Mean per frame | M4 | M5 CPU compatibility | M5 GPU default |
| --- | ---: | ---: | ---: |
| CPU before Present | 7.461 ms | 7.730 ms | 6.806 ms |
| Renderer CPU | 2.792 ms | 2.869 ms | 2.013 ms |
| Avatar scene publication | 0.315 ms | 0.148 ms | 0.142 ms |
| GPU renderer | 3.312 ms | 3.454 ms | 3.048 ms |
| Palette input uploads | 8.318 MB | 8.318 MB | 0.363 MB |

M5 reduced renderer CPU time by 27.9%, total CPU work before Present by 8.8%, and palette input uploads by 95.6%. GPU expansion averaged 0.0135 ms for 2,096 palettes containing 129,968 matrices. Warm binding uploads were zero. Logical output remained 8.318 MB; the new upload total includes joints, jobs, and the 64-byte CPU fallback. CPU and GPU times overlap. The CPU compatibility mode did not improve total frame time in this replay; the main gain comes from GPU publication and reduced uploads.

A separate CPU benchmark used one captured outfit at 1/8/16/32/64 actors across six worker widths, in reference/M5/M5/reference order. All 30 configuration signatures matched exactly across the four runs, including palettes, bounds, placements, section centers, and morphs. At 64 actors with automatic worker selection, mean coordinator wall time fell from 1.356 to 1.237 ms (8.8%). Summed worker timings are not additive frame costs, and this microbenchmark is distinct from the full renderer replay.

Release and D3D12-validation builds each passed all 51 selected checks, including 29 graphics checks. The new GPU matrix oracle covers remaps, fitted scales, rotations, three frame slots, binding reuse, stale certificates, and capacity fallback; normalized matrix error stayed below 2e-6. Direct/indirect deformation, shadows, invalid inputs, publication lifetimes, LOD, logout, and capture serialization also passed. Settled replay images stayed within the existing comparison tolerance against M4; M5 GPU versus CPU palette images differed by at most one channel level. No runtime GPU readback wait was introduced.

Evidence and unchanged source/binary fingerprints are indexed in `build/pose-publication-verification.json`. Per-run data and the graph are in `build/streaming-review/pose-publication/`. Exact CPU bounds/section-center palettes remain, and the morph path is unchanged. These controlled workloads do not establish a live crowded-region FPS improvement.

## Crowded-scene capacity and binding churn follow-up

The live M5 capture `20261107-131606-044-12840-0` exposed two limitations in the initial implementations described above. At least 81,519 sections exceeded M4's 65,536-record admission bound, forcing CPU construction on all 91 frames. Streaming content also invalidated M5's whole binding snapshot every frame, uploading 58.6 MB of bindings alongside 0.98 MB of joints/jobs. This was an actively loading scene with 58 avatars and shadows enabled, not a controlled timing comparison.

The follow-up replaces the 16-bit draw-index packing with full-width sort keys, extends the prefix scan across multiple blocks, and grows retained tables, record-index buffers, centers, and per-frame scratch on demand. Admission derives from a conservative memory budget covering all three frame slots, chosen at startup from 1/32 of the adapter's local-memory budget (minimum 16 MiB). A D3D12 dispatch/addressability ceiling remains. Actual budget exhaustion and unversioned inputs use the complete ordered compatibility path; captures expose the admission count, budget, record limit, and reason bits. Unavailable pages still caused fallback at this stage, addressed in the next follow-up below. This removes the fixed 65,536 scene-record cliff without allocating the full budget up front.

Immutable binding publications survive unrelated outfit changes. GPU binding ranges retain their offsets; retired ranges coalesce and can be reused without relocating live bindings. Each frame slot consumes its own coalesced dirty ranges only after its normal fence. Buffer growth still requires a full initial snapshot. The existing palette matrix capacity and CPU compatibility path remain; no runtime readback wait was added.

Regression coverage includes GPU ordering/count comparisons through 262,145 records across all four views, a 98,304-section rendered scene with zero warm CPU face visits, budget fallback/recovery, and continuous varying-size binding replacement among 128 skins. Validation logs, measured fixture counters, and final build hashes are recorded in `build/crowd-capacity-verification.json`. Live FPS and probe costs after restoring the GPU path require a new capture.

The broad Release suite passed 51 checks. After concurrent profile UI changes and a final rebuild, all ten targeted Release checks passed. The same eight rendering/pose/capture checks passed with D3D12 validation; its two UI smoke checks reproducibly fail the nameplate pointer assertion in `src/ui.cpp`, including in isolation. Final Release UI smoke checks pass. This remaining validation UI failure is recorded separately from the capacity and binding results; no UI sources were changed in this follow-up.

## GPU visibility during index-page pressure

The next live capture, `20261107-140409-619-48080-0`, confirmed the capacity and binding improvements but exposed another global fallback. GPU visibility ran for 108 frames, then an unavailable index page forced CPU construction for 87 frames. Observed FPS was 23.4 during GPU construction and 14.4 afterward; these are sequential portions of a loading scene, not a controlled benchmark. Binding updates totaled just 720 bytes across the capture. Page copying stayed idle while the inferred page allowance shrank below existing allocations.

GPU-generated main, shadow and probe commands now use the original ready mesh index buffer until a packed page is published. The existing full index-buffer view in each indirect command carries either address and its corresponding first-index offset. Original buffers keep their existing index/copy-source state and are retained through each referencing frame's fence. A later page publication invalidates only that mesh's retained object records; it does not change the scene-wide visibility mode. Memory limits and the ordered compatibility path for actual scene-table exhaustion or unversioned inputs remain.

Captures now include the actual page allowance, pending mesh count and coarse-view unpaged instance count. Validation exercises zero packing budget, mixed and fully unpacked scenes, copies spanning frames, nonzero packed offsets, warm record reuse, in-flight retirement and mesh-slot replacement, plus masked/skinned shadows and off-camera reflection geometry.

All 16 selected checks passed in both Release and D3D12 validation builds. Each visibility fixture recorded 1,092 GPU-driven frames using original index buffers, including 1,083 with zero packing budget; warm unchanged geometry had zero CPU face visits and zero static draw uploads. Build fingerprints, capture hashes and test logs are recorded in `build/unpaged-visibility-verification.json`. A new live capture is required to measure the crowded-scene FPS benefit.

## Benchmark and migration gates

Build on the existing renderer fixtures and capture system. Use fixed geometry and materials, deterministic poses, a repeatable camera, and identical quality settings. Run a settled workload and a separate asset-arrival/removal workload. Include opaque, masked, blended, skinned, terrain, HUD, shadow, and probe coverage.

Record CPU phases, GPU passes, p95 frame intervals, material checks, dirty records, upload bytes, submissions, cache storage, and peak memory. Pair timings with image comparisons and graphics-validation checks. Include texture readiness/eviction, LOD replacement, object lifetime reuse, scene reset, and in-flight resource retirement.

For milestone 1, extend the existing crowd fixture to exercise stable identities, content mutations, readiness invalidation, and list churn. Larger renderer milestones need a representative frozen crowd benchmark in addition to synthetic draw-count tests. Live-region captures remain useful integration evidence but are not controlled before/after comparisons.

## Deferred foliage investigations

Capture `20261107-085929-408-22456-0` is a 4.44-second stationary foliage sample, with one avatar, shadows off, and VSync on. It verifies 99.9979% material-content reuse, but is not a controlled before/after comparison. Analysis and the graph are in `build/streaming-review/20261107-085929/`.

The following remain follow-up investigations rather than additions to the current milestone:

- Reflection-probe captures: 19 of the 21 slowest frame intervals follow heavy probe faces. The largest face issues 9,215 direct draws, averaging 7.4 ms of CPU recording. Investigate submission cost and capture frequency; add probe identity and invalidation-reason telemetry before changing refresh policy.
- CPU occlusion: about 0.64 ms per frame, with no instances rejected in this particular view. Investigate suitability and overhead across foliage views before changing the culling policy.
- Pending resources: the count remains at 151 while fetch, decode, and upload work is idle. Determine which subsystem owns those entries; the capture does not identify the reason.
- Transparency and Z-fighting: revisit exact order-independent transparency (OIT), previously used in the project, after the retained-scene changes. First distinguish blend-order artifacts from coplanar/depth-precision conflicts; OIT does not by itself resolve every depth-buffer conflict. Preserve existing transparent and coplanar tie ordering during the current migration.

## References

- [Direct3D 12 indirect command signatures](https://learn.microsoft.com/en-us/windows/win32/direct3d12/indirect-drawing)
- [Direct3D 12 GPU culling and indirect commands](https://learn.microsoft.com/en-us/windows/win32/direct3d12/indirect-drawing-and-gpu-culling-)
- [Capture timing contract](captures.md)
- Local analysis and graph: `build/streaming-review/20261107-041108/analysis.json` and `indirect-breakdown.png`.
