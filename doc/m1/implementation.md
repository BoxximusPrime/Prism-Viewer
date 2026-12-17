# M1 implementation and validation

M1's stated offline acceptance checks pass locally; the implementation is uncommitted. Prism renders an authored offline scene and runs an independent avatar experiment. It does not yet log in, load live SL content, or establish a viewer speedup.

## Offline scene

`run.bat` starts the Windows window and D3D12 swapchain. The saved [scene fixture](../../fixtures/m1.scene) contains a decoded 16×16 terrain patch, seven procedural mesh variants, repeated instances, animated transforms, and a periodically created and removed mesh. W/A/S/D move the camera, Q/E move vertically, Shift increases speed, and right-drag changes the view. Object placement samples the rendered terrain triangles at each object's center; sloped terrain can still intersect a wide base.

The file reader bounds the scene and terrain input sizes and checks mesh/object identities. Geometry is uploaded once per mesh. A frame is recorded with direct indexed draws and per-instance transforms; normals use the inverse-transpose transform. A 1 MiB pending-upload cap returns backpressure for a temporarily full queue; a single mesh larger than the cap is rejected. The replay retries admission after a frame drains the queue. Mesh handles contain a slot and generation so an old instance cannot address a replacement mesh.

Three frame slots bound submitted work. Completion queries guard slot reuse and mesh retirement; the renderer keeps at most eight explicitly retired meshes before waiting for completion. A D3D12 fence is signaled **after** each `Present` and is waited before swapchain resize or shutdown: the NVRHI submission fence alone occurs before presentation. Normal frames do not call `waitForIdle`; resize and shutdown do. NVRHI retains resources referenced by submitted command lists until completion. The 1 MiB queue, 512 mesh slots, three frames, and eight retired meshes are initial guardrails, not measured production budgets.

The hidden `renderer` and `renderer_no_tearing` CTests use the same draw path and read back images to check nonblank scene output, depth ordering, transform movement, deletion, and a nonuniform-scale normal. They stress 160 distinct meshes, upload deferral/retry, pending-upload removal, stale handle rejection, repeated create/remove, and final retirement. Each exercises interval one and interval zero across resize. Hidden minimize/restore uses synthetic window messages so builds do not interrupt other applications. An explicit `prism.exe --visible-smoke` separately exercises actual Windows minimize and restore with work in flight. The [independent review](coordinator-review.md) and [completion review](completion-review.md) record validation. The user confirmed camera controls and focus interaction in the running scene.

Vertical sync is enabled by default. At interval zero, the scene uses tearing when the system supports it and carries that swapchain flag through resize. `--no-tearing` disables the flag for diagnosis; `--background` requests a non-activating window for a bounded `--frames` run. Per-frame metrics record actual foreground and visibility state, sync interval, tearing flag, and `Present` status. Visibility alone does not establish whether the window is unobscured.

## Avatar experiment

[avatar.rig](../../fixtures/avatar.rig) and [avatar-alt.rig](../../fixtures/avatar-alt.rig) are generated, nonpersonal fixtures with 32 parent-before-child joints, two binding maps with different inverse binds, and respectively three and four cylindrical body/clothing/hair/boot sections. The second outfit changes geometry and binding workload; at population one the varied case necessarily contains only the first outfit. These simple opaque tubes are not representative SL bodies, layered hair, or transparent overdraw.

The CPU reference evaluates hierarchy, binding-specific palettes, attachment transforms, and conservative animated bounds. Bounds are the union of transformed per-joint influence boxes; tests check every fixture vertex against them. One persistent bounded pool uses 1, 2, 4, or 8 workers and at most four jobs per worker. Inputs and rig data are immutable while a batch is active; outputs have disjoint ownership. The experiment permits one in-flight pose generation, returns backpressure for a second, and checks identity/generation before publication. It does not yet integrate this pool with live world ownership or exercise shape/LOD changes.

The GPU experiment compares vertex-shader deformation with compute deformation reused by later drawing on the same poses, indices, and geometry. It checks every position and normal for both outfits against the CPU reference (absolute tolerance `1e-4`; observed maximum `4.76837e-7`) and compares images for color-only and depth-plus-color passes. The depth-only pass has no pixel shader. The benchmark uses a 640×360 target and three bounded frame slots. GPU deformation output buffers are allocated in **both** benchmark modes, so their capacity is recorded and these runs do not measure a clean process-residency difference between strategies.

```powershell
& .\build\release\Release\prism_avatar_cpu.exe --test
& .\build\release\Release\prism_avatar_gpu.exe --test
& .\build\release\Release\prism_avatar_gpu.exe --test --capture-dir path
& .\build\release\Release\prism_avatar_cpu.exe --bench cpu.csv 1
& .\build\release\Release\prism_avatar_gpu.exe --bench gpu.csv 1
& .\build\release\Release\prism_avatar_gpu.exe --bench-presented presented.csv 1
```

Benchmark run numbers are 1–5; even runs reverse case order. `--bench` covers the full offscreen matrix; `--bench-presented` opens a window and covers the 64-avatar varied-outfit depth-plus-color pair. Each case has 300 warmup and 1000 measured samples. These are internal experiments, not an SL baseline comparison.

## Metrics and limits

`frame_interval_ms` is the interval between frame starts; presented runs include pacing and `Present`. `cpu_record_ms` covers command recording, `cpu_submit_ms` covers queue submission, `cpu_present_ms` covers the CPU call, and `frame_slot_wait_ms` is time blocked waiting for the reused slot. Completion/reporting work is separate. Those scopes are not directly equivalent to the baseline viewer's `render_submit_ms`; compare an appropriate union and whole-frame intervals instead.

`gpu_scene_ms` starts after palette or scene uploads and ends after rendering; it excludes `Present`. In the avatar benchmark, `gpu_frame_ms` additionally includes the palette upload and, in presented mode, the copy to the swapchain, but still excludes presentation itself. GPU child scopes overlap their enclosing scope and must not be added to it. Worker elapsed sums can overlap and are neither CPU utilization nor frame latency.

Logical buffer sizes and retained NVRHI upload-pool bytes are reported. Metrics also sample DXGI's local per-process usage and OS budget every 60 frames; the validity flag distinguishes an unsampled or failed query from zero. These values are not a per-resource residency map or a continuously sampled peak. Production texture allocation, streaming budgets, and memory headroom remain unmeasured. Synthetic GPU results do not choose a permanent skinning strategy. Full live session, real mesh/outfit decoding, transparent hair, motion history, shape/LOD invalidation, and matched visual quality remain unimplemented.

See the [M1 replay report](../performance/2026-11-03-m1-replay.md) and [presentation follow-up](../performance/2026-11-03-m1-presentation.md) for source identities, fixtures, raw compressed samples, budgets, and limitations. The follow-up identifies the former driver frame cap and records repeated uncapped interval-zero runs. M0's [baseline](../performance/2026-11-03-m0-baseline.md) remains historical and unmatched.
