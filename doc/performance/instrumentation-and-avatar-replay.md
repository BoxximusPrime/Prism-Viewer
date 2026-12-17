# Instrumentation and first avatar replay

Status: M0 design contract; execution belongs to M1. Budgets and scaling acceptance remain unmeasured. This plan constrains observable behavior, not a requirement to copy the old renderer's architecture.

## Comparable timer meanings

The authoritative baseline definitions are in [Boxxy's measurement procedure](E:/BoxxyViewer/doc/viewer-mcp.md). Existing main-thread CPU scopes include waits and repeated calls, and exclude worker execution. GPU scopes are inclusive. A missing scope means no coverage, not a zero cost.

| Cost | Baseline observation | Prism boundary and comparison rule |
| --- | --- | --- |
| End-to-end frame interval | `frame_interval_ms`, render-start to next render-start; attached interval ends at the sample start | Measure a consistently identified frame-start interval. Also record presented frames/latency where supported. Never substitute GPU time or summed CPU stages. |
| CPU frame work/wait | `cpu_ms.frame`, after MCP request processing through background work | Report main thread elapsed work/wait and render thread separately; whole-frame interval remains the primary metric. Worker totals are not frame latency. |
| Main-view submission | `render_submit_ms` | Record direct/indirect command preparation, recording, queue submission and waits with explicit boundaries. Use a matched union of stages if work moved to another thread; do not compare only queue-submit API duration. |
| Animation | Nested `avatar.idle` → `avatar.character` → `avatar.animation` | Time animation evaluation separately from hierarchy propagation; log avatars updated and skipped, fixed cadence and pose IDs. Publish both worker summed work and critical-path duration. |
| Pose/palette | `skinning.palette_cache`, `skinning.palette_build` | Separate local/global pose, skin binding palette construction, cache lookup/hit and upload. Record pose/binding/shape/LOD identity and built bytes. Match coverage before comparing totals. |
| CPU deformation/bounds | `skinning.rigged_volume` where active | Separate reference CPU deformation, bounds and picking consumers. Do not deform on CPU every frame unless a consumer needs it. Missing baseline coverage leaves comparison unresolved. |
| Render preparation | `render.cull`, `render.state_sort`, `sort.*`, geometry updates | Measure visibility, instance updates, batching and recording, preserving view/pass identity. Stable geometry remains resident. Different algorithms can have different internal counters. |
| GPU execution | `gpu_ms.frame` ends before present and excludes later work | Separate deformation compute, main opaque/alpha, depth/shadows/reflections and post-present work using GPU timestamps. Include synchronization and whole-frame impact; never add parent and child scopes. |
| Presentation | CPU `render.present` and frame interval | Report queue/fence waits, pacing mode, present duration, in-flight frames and pose-to-present latency. A faster producer that grows latency is not a win. |
| Streaming/memory | Texture counts and queue snapshots at endpoints | Report pending/in-flight/completed bytes and jobs, high-water marks, upload bytes, committed/resident GPU memory, staging bytes and retired resources. Endpoint counts do not establish peak memory or a leak. |

Timestamp queries and readback must be delayed until complete, with bounded storage. Query overflow/failure invalidates the affected measurement. Instrumentation-disabled Release runs establish overhead; graphics validation runs are separate. Include a run schema version and the named timing boundaries in result metadata.

## Deterministic avatar input

Create a compact authored fixture containing a parent-before-child skeleton, immutable bind poses, rigged indexed meshes, up to four normalized nonnegative influences per vertex, material sections and explicit attachment-to-binding references. Validate joint indices, finite transforms, hierarchy cycles, buffer bounds and weight sums before scheduling.

Use a small analytical fixture with known two-joint transformations for correctness, then a workload fixture with a body, multiple clothing pieces and hair. Exercise at least two different joint mappings/inverse bind transforms in one outfit. Animation uses a fixed tick and authored curves; seeds, pose timestamps, assets and expected outputs are hashed in the manifest. Use no live account identifiers.

## Scheduling experiment

Start with a serial implementation as the correctness reference. Compare worker counts 1, 2, 4 and 8 at the populations defined in [benchmark-scenes.md](benchmark-scenes.md). Try more workers only after measuring overhead and core topology. A single bounded pool owns jobs; never create a thread per avatar. Batch small avatars when scheduling overhead exceeds useful work.

Frame input is immutable for the experiment. Each job writes to its assigned output range, producing one coherent pose and the binding-specific palettes needed by that avatar. Publish only completed generations. The world retains authority over object/outfit lifetime; a late job for a removed or changed outfit must not update a new generation. A cancelled result may be discarded without touching a live object.

Measure queue wait, useful worker work, scheduling overhead, main/render critical-path waits, completed poses, upload bytes and output residency. Cap the initial experiment to two in-flight output generations; when full, apply explicit backpressure rather than allocating more. This is an experimental guardrail, not a final latency target. Test removal/replacement while work is in flight, and prove memory returns to a stable plateau after repeated cycles.

## Skinning experiment

Compare vertex-shader and compute skinning on identical geometry, weights, bindings and poses. The first case renders one color pass; later cases use depth plus color and then additional shadow/reflection views. Static vertices/indices stay resident. Compute output may be reused only while pose and binding identity remain valid; record storage and barriers as part of its cost.

Validate deformed positions/normals against the CPU reference on a small fixture with declared tolerances (initial absolute position tolerance 1e-4 model-space units, adjusted only with a documented numerical reason). Compare serial and parallel output, including different mappings, shape/LOD invalidation, outfit replacement and conservative animated bounds. GPU readback is a bounded validation action, not a normal per-frame dependency. Keep current and previous pose identity explicit for later motion vectors.

Report pass-specific GPU costs and whole-frame frame intervals, not only deformation throughput. Compute wins only if reuse offsets extra memory traffic, synchronization and storage in the intended workload. No skinning strategy is selected before these measurements.

## Budget decisions to record after the first run

Freeze per-frame upload bytes, queued/decoded/staging bytes, GPU residency headroom, maximum pending avatar jobs, outstanding frame generations, crowd sizes and latency targets from measured behavior on the named device. Record saturation and the first bottleneck. The M0 historical captures lack the counters required to derive these budgets, so numeric memory or worker-scaling claims remain open.

Failure to improve parallel critical-path time, repeated stalls, incorrect generation handling, disappearing geometry or unbounded residency blocks expansion of that path. Fix the cause and rerun the affected cases before adopting it as engine-wide ownership policy.
