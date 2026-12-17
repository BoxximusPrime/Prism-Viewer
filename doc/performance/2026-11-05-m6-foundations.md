# M6 avatar scaling foundations — 2026-11-05

These are local Prism controls on the RTX 5090 machine, not an LL/Boxxy comparison or a live crowd performance claim. Private recordings and images stay under ignored `build/`. Additional animation compatibility and HUDs were deferred by the user for this pass.

## Decisions

- Ordinary viewing uses projected avatar mesh/texture demand, with hysteresis and resident-content retention during refinement. Captures and reference replays keep fixed quality by default.
- Use the automatic bounded avatar worker policy by default. Retain `--avatar-workers 0` and explicit widths for comparison/troubleshooting.
- Keep production vertex skinning. The straightforward real-content compute cache lost in this experiment, including the repeated-pass cases, and requires substantial extra memory.
- The next measured crowd CPU bottleneck is render-command recording, especially thousands of transparent section draws. This pass does not silently introduce command-list threading, async compute, animation-rate reduction or impostors.

## CPU coordinator control

`prism_avatar_frame_benchmark` uses the one-avatar `avatars-20261105-065836-9759` capture, shared immutable assets, independent actor state and offset animation clocks. It runs 1/8/16/32/64 copies, 100 warmup samples, 300 measured samples and three repetitions across serial, 1/2/4/8 workers and automatic. Order rotates between repetitions. Each width/repetition must reproduce the same final placement, palette, bounds, section-center and morph-weight signature.

| Avatars | Serial median, ms | Auto median, ms | Serial p95, ms | Auto p95, ms |
|---:|---:|---:|---:|---:|
| 1 | 0.0533 | 0.0535 | 0.0748 | 0.0911 |
| 8 | 0.4045 | 0.2338 | 0.7301 | 0.2731 |
| 16 | 0.8225 | 0.3029 | 1.3234 | 0.3588 |
| 32 | 1.6749 | 0.5177 | 3.1716 | 0.6082 |
| 64 | 3.6429 | 0.8600 | 6.1404 | 0.9886 |

One avatar remains serial. Automatic batching deliberately does not always use eight workers: at eight copies its median is slower than forced eight workers (0.1719 ms), but still below serial, with fewer dispatched jobs. The automatic policy bounds concurrency rather than selecting a globally optimal thread count for every machine. This CPU control alone does not justify a whole-frame claim. Raw data: `build/m6-worker-auto.csv`, `.log`.

## Same-scene whole-frame control

The two-avatar `avatars-20261105-035100-2040` capture expands to 32 actors cycling two actual outfits. Actor state and baked identity remain separate; immutable content is shared. The replay preserves original command times and uses fixed pose time 40 seconds, fixed detail, 1280×720, indirect opaque rendering, ordinary transparent drawing, no vsync and a fixed camera. It retains 2,448 components: 2,080 rigged, 32 body and 336 rigid. The selected source includes one unsupported HUD per two actors, and four non-avatar texture representations are absent from its private bundle. Those limitations are identical in both modes.

Separate process runs varied substantially. GPU clock sampling showed hidden-window memory clocks as low as **810 MHz**, sometimes rising to 7,001 MHz during a run. An interactive loaded viewer can use substantially higher clocks. Separate-run absolute frame times are therefore not used to predict gameplay performance or select worker count. The exploratory runs and clock trace remain available as `build/m6-policy-{count}-{workers}-{repeat}.{csv,log,bmp}` and `build/m6-policy-gpu-clocks.csv`; they are not discarded selectively to improve the result.

The deciding control alternates serial and automatic every 128 frames **within the same loaded process**, preserving actors, meshes, textures, palettes and clocks. Frames 1,536–4,863 provide thirteen adjacent pairs. The first eight frames of each block are excluded to avoid attributing a preceding interval or transition to the new mode: **1,560 measured samples per mode**. Every retained row has the same settled geometry/texture/draw counters and zero geometry upload bytes. Final serial, auto and alternating-mode screenshots are pixel-identical. No invalid skin instances or dropped draws are reported.

| Metric | Serial p50 / p95 / p99, ms | Auto p50 / p95 / p99, ms |
|---|---:|---:|
| Application preparation | 8.827 / 16.531 / 24.129 | 3.955 / 6.595 / 9.180 |
| CPU before presentation | 30.545 / 51.200 / 71.640 | 24.613 / 39.359 / 52.149 |
| Whole frame interval | 31.474 / 52.177 / 73.070 | 25.514 / 40.704 / 52.170 |
| GPU scene | 3.189 / 7.372 / 8.870 | 3.144 / 7.099 / 7.432 |

The median whole-frame interval falls about **19%**, and all thirteen adjacent pairs favor automatic workers (13–26% lower pair medians). GPU work remains comparable. This supports enabling the policy on this workload; it is not a universal speedup guarantee or a substitute for foreground crowded-region testing. CPU render recording still costs roughly 20 ms in this hidden workload, with 6,041 transparent direct draws and 7,904 skinned section draws per frame. Scheduling does not solve that remaining submission cost.

The cold portion includes **707 frames with active asset decoding**, split between 367 serial and 340 automatic frames; the viewer settles all avatar dependencies with no failures. This exercises scheduling during real encoded-bundle fetch/decode work and confirms eventual convergence. It does not establish a cold-load throughput improvement: the two policies see different stages of the same asynchronous load. The low-core decode-contention allowance and serial fallback are deterministic unit-test cases; this machine has enough capacity that four active decoders do not reduce the eight-worker ceiling.

Raw alternating data: `build/m6-policy-alternate32.csv`, `.csv.avatars.csv`, `.log`, `.bmp`; validated aggregates: `build/m6-foundations-summary.json`.

The one-avatar alternating control runs for 30,000 frames so scenery assets can settle before measurement. Frames 16,384–28,671, excluding the first eight of each block, provide 5,760 samples per mode with identical settled resource/draw counters. Serial/automatic application-preparation medians are 0.1789/0.1773 ms; frame-interval medians are 1.5104/1.4795 ms and p95 values 5.0272/5.1923 ms. Automatic remains serial for 5,130 of its 5,760 samples and uses one worker for 630 samples when its measured cost estimate crosses the threshold. This is a near-neutral small-workload result, with slightly higher automatic tail times in this run, not a claim that single-avatar overhead is always zero. Raw data: `build/m6-policy-alternate1.csv`, `.csv.avatars.csv`, `.log`.

## Real-content vertex/compute control

The opt-in `prism_avatar_skin_benchmark` loads the two recorded outfits through the real coordinator. Source work is **132 skinned parts, 543,409 vertices and 2,742,423 indices**. Each mesh keeps its actual weights, bind palette and indexed section boundaries. The test uses 1/8/32/64 actors cycling those outfits, one/two/four geometry passes, three repetitions with reversed count order and alternating vertex/compute order, 30 warmup and 150 measured samples per case: **10,800 measured GPU samples**.

Both paths use the production normal/position skinning helper. Vertex skinning is indexed, allowing normal post-transform reuse. Compute skins each instance once into a 32-byte-per-vertex cache; subsequent passes read that cache. The timing covers compute dispatches, writes, UAV/SRV transitions and indexed draws. Three frame slots prevent overwriting in-flight results. The experiment uses the graphics queue; it does not assume a free asynchronous queue. Both modes keep the output allocation resident to hold the memory environment constant; CSV `compute_required_bytes` reports the path's logical cache requirement and `fixture_allocated_bytes` reports the actual three-slot allocation in either mode.

| Avatars | Passes | Vertex GPU median, ms | Compute GPU median, ms |
|---:|---:|---:|---:|
| 1 | 1 | 0.0266 | 0.0363 |
| 1 | 4 | 0.0950 | 0.1049 |
| 8 | 1 | 0.1608 | 0.2123 |
| 8 | 4 | 0.6331 | 0.6840 |
| 32 | 1 | 0.6335 | 0.8286 |
| 32 | 2 | 1.2630 | 1.4610 |
| 32 | 4 | 2.5216 | 2.7187 |
| 64 | 1 | 1.2620 | 1.6555 |
| 64 | 2 | 2.5208 | 2.9131 |
| 64 | 4 | 5.0372 | 5.4269 |

At 64 actors, compute is about 31% slower for one pass and 8% slower for four. Its output is **530.67 MiB per frame**, or **1,592.02 MiB across three slots**. The source data remain resident independently of that cache. The current production renderer has no demonstrated repeated deformation consumer that justifies this added allocation and work. Keep vertex skinning and remeasure if actual shadow, velocity or reflection passes change that tradeoff.

CPU/compute comparison covers all 543,409 source vertices: maximum position error 4.85e-7 and normal error 2.99e-7, with unchanged UVs. Vertex/compute images have zero mismatching pixels for all three pass counts and 28,381 non-background pixels. Normal and validation builds pass, including NVRHI/D3D12 checks.

Limitations: fixed representative palettes, normal-only shading, all captured sections (no material alpha rejection), repeated equivalent geometry views rather than actual shadow/reflection views, no production cache eviction/admission, and no current/previous deformation for motion vectors. Classic morphs are preapplied for a fixed pose when present; this selected content has zero visible classic morph vertices. The existing production GPU morph oracles cover that separate behavior. This experiment is specific to this content and device; GPU boost behavior and foreground workload can change absolute times and crossover points.

A second complete run directly checked the user's higher-clock concern. During its busy portion, GPU memory reached **14,001 MHz**, graphics clocks were approximately **2.55–2.80 GHz**, and sampled utilization was **98–100%**. The eighteen samples including startup have median graphics/memory clocks of 2,763.5/14,001 MHz and median utilization of 99%. At 64 avatars, vertex/compute medians remained **1.2597/1.6567 ms** for one pass and **5.0373/5.5001 ms** for four passes. The compute decision therefore also holds in this sustained high-clock test; it is not based only on the low-clock hidden-viewer runs. Raw repeat and clock evidence: `build/m6-skin-real-clocked.csv`, `.log`, `build/m6-skin-gpu-clocks.csv`.

Raw GPU data and correctness logs: `build/m6-skin-real.csv`, `.log`, `build/m6-skin-real-validation.log`, `build/m6-skin-real-validation-debug.log`.

## Reproduction

Build the opt-in tools with:

```bat
cmake --build --preset release --target prism_avatar_frame_benchmark prism_avatar_skin_benchmark --parallel 8
```

CPU control:

```bat
build\release\Release\prism_avatar_frame_benchmark.exe build\avatars-20261105-065836-9759.events build\avatars-20261105-065836-9759-assets build\m6-worker-auto.csv 300 3
```

Same-process whole-frame control:

```bat
build\release\Release\prism.exe --hidden --world-replay build\avatars-20261105-035100-2040.events --asset-bundle build\avatars-20261105-035100-2040-assets --replay-time 40 --frames 5000 --no-vsync --indexed-indirect --avatar-workers auto --avatar-benchmark-copies 32 --avatar-benchmark-alternate --camera-local 45 250 1375 -1 0 -.35 --metrics build\m6-policy-alternate32.csv
```

Real-content skinning:

```bat
build\release\Release\prism_avatar_skin_benchmark.exe build\avatars-20261105-035100-2040.events build\avatars-20261105-035100-2040-assets build\m6-skin-real.csv
```

Append `--validate-only` to run its CPU/GPU and image checks without timing. Replays and bundles are private local inputs, not redistributed fixtures. GPU runs must be sequential. Use validation binaries for correctness and Release binaries for timing. No worker/compute result here claims a matched normal-viewer comparison.
