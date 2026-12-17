# Capture verification — 2026-11-05

Both Release and graphics-validation builds succeeded. The Release capture unit test and all 17 graphics tests passed. The validation build passed capture lifecycle, direct/indirect capture, and both UI suites with D3D12/NVRHI validation enabled.

Coverage includes late and out-of-order completion, frame IDs, manual stop, duration expiry, repeated captures, overflow, missing/invalid GPU queries, filesystem failures, screenshot exclusions, scene reset during synthetic logout, keyboard repeat, UI reload, and high-DPI control access. The rendered Performance panel was inspected. The direct/indirect integration runs measured probe filtering and checked that disjoint GPU passes fit within their parent duration.

## Instrumentation overhead

Five alternating pairs used the synthetic `m3.events` replay, direct renderer, hidden 1280×720 window, fixed simulation tick, no UI, and VSync off. Both modes wrote the existing aggregate CSV; only the instrumented mode collected capture stages and snapshots. Runs had 300 warmup frames, then 1,000 captured frames. The comparison excludes the interval crossing capture start and uses frames 301–1299. Hardware: NVIDIA GeForce RTX 5090, driver 32.0.16.2101.

Final-build medians of the five run medians:

| Measurement | Capture off | Capture on | Difference |
| --- | ---: | ---: | ---: |
| Frame interval | 0.1843 ms | 0.2017 ms | +0.0174 ms |
| CPU before Present | 0.1041 ms | 0.1194 ms | +0.0153 ms |
| CPU command recording | 0.0526 ms | 0.0562 ms | +0.0036 ms |
| GPU renderer | 0.014592 ms | 0.027328 ms | +0.012736 ms |

Raw samples and run summaries are in [the final overhead report](../../build/performance-verification/20261105-200817/overhead.json). An earlier series measured +0.0089 ms median frame interval and +0.013088 ms GPU time. Run variation is significant relative to this very small workload: the final off-run medians ranged from 0.1800 to 0.2333 ms. These results characterize this fixture, not a general percentage overhead guarantee. Timestamp overhead is substantial relative to tiny GPU passes; use captures to locate work and verify improvements with capture disabled.

## Saved scene exercise

A separate 1,300-frame capture used the existing avatar/scene recording and asset bundle, with UI enabled. All 1,300 telemetry records were saved, including fetch/decode, upload-worker, avatar and rendering measurements. The final row still had 125 pending resource observations and 354 world output messages queued. The source asset bundle itself reports incomplete coverage. This is a loading capture, not a settled rendering benchmark.

Files: [saved scene summary](../../build/performance-verification/recorded-scene/20261106-030732-629-28644-0/summary.json), [manifest](../../build/performance-verification/recorded-scene/20261106-030732-629-28644-0/manifest.json), and [raw frames](../../build/performance-verification/recorded-scene/20261106-030732-629-28644-0/frames.csv).

Live travel/teleport captures and visible-window pacing measurements were not performed. PIX captures and Perfetto export are not part of this verification.
