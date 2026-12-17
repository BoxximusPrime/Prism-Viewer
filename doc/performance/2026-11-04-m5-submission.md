# M5 submission experiment

Status: optional indexed drawing is implemented and passes internal correctness checks; formal comparisons are deferred. These are internal direct-versus-indirect checks, not full M5 acceptance or a normal-viewer speed claim. [Frozen direct baseline](../m5/artifacts/2026-11-04-submission-baseline/manifest.json) preserves the source, executable, shaders, raw samples and images before the implementation.

The user deferred benchmarking comparisons on 2026-11-04. The prepared 700 × 512 normal-viewer run and formal paired performance series are postponed. Continue functional implementation, direct/indirect image checks, streaming-update and lifecycle validation; retain the instrumentation and the contract below for a future comparison. This changes the immediate delivery sequence, not the meaning of a passed performance gate.

## Baseline and timing

Both hidden Release replays consume the same 602-event room recording and settle at 223 meshes, one sculpt, 20 PBR and 91 legacy materials, 497/501 image identities and 498/502 surface representations. The four unavailable images remain explicit. Neither has queued work, residency pressure or dropped draws. The final 1000 samples follow 300 consecutive warmup frames at the same ready-resource totals and exclude screenshot capture intervals.

| Case | App + renderer before Present | Renderer before Present | Recording | Queue submission | GPU scene |
| --- | ---: | ---: | ---: | ---: | ---: |
| 3440 × 1369 | 0.70745 ms | 0.6776 ms | 0.55995 ms | 0.0328 ms | 0.735456 ms |
| 700 × 512 | 0.6206 ms | 0.5897 ms | 0.5180 ms | 0.0326 ms | 0.151808 ms |

These are medians from one run per case. The smaller case has no frame-slot waits through p99 and is a useful internal CPU case. The cases have different aspect ratios and visible content; they are not a resolution-only scaling pair. Wide validation and Release screenshots differ at just three pixels, by one channel LSB each.

The inclusive CPU timer begins after message pumping and resize, before replay/camera/UI/world preparation, and ends after graphics execution and fence submission, before Present. Its renderer-only portion includes budget checks, completion/garbage collection, light selection, preparation, recording and submission. Nested components must not be added to the inclusive total. Worker execution is not measured by main-thread elapsed time. The frame-start interval includes intervening presentation, message handling and readback; capture and following intervals are marked separately.

The normal viewer's submission timer encloses `display()` before swap and excludes earlier main-loop world work. Its two corrected reference cases are primarily GPU-limited. Hidden DXGI presentation, different background work, and the normal viewer's additional loaded regions prevent treating the table above as a matched comparison. Prism's current projection uses 500 m while the reference preset requests 128 m; equivalent distance coverage must also be resolved for external acceptance.

## Internal comparison contract, frozen before prototype measurements

Use the 700 × 512 room case for a target of at least 50% lower median complete app-plus-renderer time before Present and 25% lower median frame interval. Preserve a wide case to detect GPU regressions. Run five alternating direct/indirect pairs in the same mode and build, with the same camera, supported content, full texture representations and shading. Save 1000 measured frames after at least 300 settled warmup frames per run. Report each run's median, p95 and p99; do not pool frames to hide variation.

Investigate repeatable GPU or tail regressions above 5%; unresolved regressions block promotion. Compare images and exact supported-resource totals. Any pixel difference above one channel LSB needs an explanation and targeted check rather than a widened blanket tolerance. Preserve equal-depth opaque ordering and the existing sorted transparency path. Retain the frozen executable as a before-change oracle in addition to the new build's direct mode.

Count candidate commands, nonzero visible commands, submitted API batches, page-copy bytes, descriptor/table/argument storage, original geometry and additional live/retired page allocations separately. Prototype index pages have a 128 MiB combined live-and-retired ceiling; pressure uses the direct path. Repeated removal, generation reuse and idle logout must release retained resources after their fences. Better CPU timing cannot justify missing geometry, reduced materials, unbounded memory, or a worse whole frame.

Passing this internal experiment supports the renderer design. M5 still requires a declared comparable normal-viewer case, matched visual/workload evidence, representative scenery, live lifecycle checks, and the external performance gates in the implementation plan.

## Verified indirect contract

The SM 6.0 indexed fixture uses a per-instance input-assembler uint to select the compact draw record. Nonzero `StartInstanceLocation` and `firstIndex` select the expected records and triangles under D3D12/NVRHI validation. `SV_InstanceID` alone cannot supply the API's instance offset; Microsoft's [extended command information specification](https://microsoft.github.io/hlsl-specs/proposals/0015-extended-command-info/) documents this distinction. The prototype retains indexed vertex reuse and does not require the newer SM 6.8 semantics.
