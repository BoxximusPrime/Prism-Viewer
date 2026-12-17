# M1 presentation follow-up — 2026-11-03

The earlier 8–13 ms presentation pacing was substantially affected by an existing NVIDIA global frame-rate limit. A read-only driver-profile query found a limit of **118 FPS**, or 8.4746 ms per frame. The user removed that limit; a second query reported zero. We did not change any driver, display, or power settings. The before/after settings and diagnostic script are in the [capture folder](artifacts/2026-11-03-m1-presentation/); the before record contains selected fields transcribed from the original query output.

The scene's interval-zero swapchain also omitted the tearing flags. It now checks support, sets `DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING` at creation and resize, and passes `DXGI_PRESENT_ALLOW_TEARING` only with `Present(0)`. Unsupported systems fall back to flags zero. The normal scene still starts with vertical sync enabled; `--no-vsync` selects interval zero, and `--no-tearing` retains the old scene behavior for diagnostics. The avatar benchmark also disables Alt+Enter so its window remains windowed.

## Short diagnosis

Each result below is the median of 300 samples after 100 warmup frames at 1280×720. `Foreground` is the number of frames for which the scene window was the foreground window immediately before `Present`. Visibility is the Win32 window visibility flag; it does not prove that a window was unobscured. All calls returned `S_OK`.

| Driver setting and scene mode | Foreground frames | Frame interval ms | CPU `Present` ms |
| --- | ---: | ---: | ---: |
| 118 FPS limit, interval 0, no tearing | 44 / 300 | 8.474 | 8.352 |
| 118 FPS limit, interval 0, tearing | 0 / 300 | 8.475 | 8.318 |
| 118 FPS limit, interval 1 | 0 / 300 | 8.474 | 8.329 |
| 118 FPS limit, interval 0, tearing, non-activating window | 0 / 300 | 8.477 | 8.323 |
| Limit removed, interval 0, no tearing | 300 / 300 | 4.011 | 3.226 |
| Limit removed, interval 0, tearing | 300 / 300 | 0.121 | 0.062 |
| Limit removed, interval 1 | 233 / 300 | 8.333 | 8.165 |
| Limit removed, interval 0, tearing, non-activating window | 0 / 300 | 0.119 | 0.062 |

The matched non-activating probes and the limit value strongly support the driver cap as the cause of the former 8.475 ms floor; other system activity was not controlled. With the cap removed, the scene's tearing flags also materially changed the interval-zero frame cadence and time spent in `Present`. The interval-one result is consistent with the reported 120 Hz display, but the experiment does not identify the compositor's internal scheduling. The 13 ms tails in the original runs are not separately attributed.

## Repeated scene and avatar runs

The Release scene used five alternating pairs of interval-zero runs with and without tearing, each with 300 warmup and 1,000 measured frames. All 10,000 measured frames reported foreground, 1280×720, and `S_OK`. In milliseconds, per-run frame median / p99 values were:

| Run | Tearing enabled | Tearing disabled |
| ---: | ---: | ---: |
| 1 | 0.128 / 1.624 | 4.258 / 8.296 |
| 2 | 0.142 / 1.775 | 4.146 / 8.256 |
| 3 | 0.128 / 1.664 | 4.211 / 8.299 |
| 4 | 0.142 / 1.756 | 4.176 / 8.327 |
| 5 | 0.129 / 1.665 | 4.126 / 8.311 |

The medians of the five run medians were 0.129 ms with tearing and 4.176 ms without it; CPU `Present` medians were 0.065 and 3.926 ms respectively. These are application frame-start intervals, which include CPU work and presentation waiting; they are not displayed frame intervals or displayed FPS. Successful `Present` calls can be superseded before display. The installed PresentMon 2.5.1 could not start its ETW session without additional privileges, so this capture cannot establish presentation mode or displayed-frame cadence.

The 64-varied-avatar depth-plus-color test repeated five alternating vertex/compute pairs, with the same 300 warmup and 1,000 measured frames per mode. Its non-activating 640×360 window was background for all samples; all reported tearing enabled and `S_OK`. Frame median / p99 values in milliseconds were:

| Run | Vertex skinning | Compute skinning |
| ---: | ---: | ---: |
| 1 | 0.402 / 2.918 | 0.375 / 1.983 |
| 2 | 0.377 / 1.910 | 0.407 / 2.131 |
| 3 | 0.414 / 2.161 | 0.394 / 1.936 |
| 4 | 0.413 / 1.965 | 0.456 / 2.304 |
| 5 | 0.418 / 1.997 | 0.373 / 2.041 |

The median of run medians was 0.413 ms vertex and 0.394 ms compute, with mixed pair ordering; this does not establish a consistent whole-frame winner. GPU scene-scope medians were 0.0360 ms vertex and 0.0457 ms compute; the larger GPU frame scope, which includes upload and swapchain copy but excludes `Present`, was 0.0518 and 0.0613 ms. GPU scene p99 values varied substantially across runs, reaching about 0.33 ms in both modes. These are simple opaque synthetic rigs, not representative SL avatar workloads or proof of a live-viewer advantage.

## Memory and investigation budgets

When metrics are enabled, the renderer samples `IDXGIAdapter3::QueryVideoMemoryInfo` for the local segment once every 60 frames. This reports the OS's process-level current usage and budget for the selected adapter. It includes more than Prism's explicit mesh buffers, can change with the OS and other workloads, and is neither a per-resource residency map nor a continuously sampled peak. Zeroes in unsampled rows are distinguished by `video_memory_sampled=0`.

In the measured scene, 17 samples per run ranged from 38,322,176 to 38,330,368 bytes; the avatar samples were 34,869,248 bytes. The reported local budget was 32,945,209,344 bytes. Logical meshes, pose uploads, retained staging, and bounded queue counts remain separately reported; see the [original M1 measurements](2026-11-03-m1-replay.md).

These additional fixture-only thresholds are forward-looking investigation triggers, not retrospective passes or viewer performance targets. They apply to this machine and configuration with the driver limit removed; inspect repeatable changes and raw samples before assigning cause.

| Measurement | Worst observed run | Investigate on equivalent future runs |
| --- | ---: | ---: |
| Scene, foreground, interval 0, tearing: frame interval | Median 0.142 ms; p99 1.775 ms | Median above 0.20 ms or repeatable p99 above 2.5 ms |
| 64 varied avatars, background, vertex or compute: frame interval | Median 0.456 ms; p99 2.918 ms | Median above 0.60 ms or repeatable p99 above 4.0 ms |
| Sampled scene / avatar local process usage | 38,330,368 / 34,869,248 bytes | Above 48 / 44 MiB on the same fixtures |

The original offscreen GPU and CPU pose budgets remain fixture investigation thresholds. No matched normal-viewer, actual displayed-frame, representative-outfit, or general-purpose memory budget is claimed.

## Reproduction and provenance

The [manifest](artifacts/2026-11-03-m1-presentation/capture-manifest.json) identifies the final source, executables, shaders, fixtures, driver query, and compressed samples. The 22 files in `prior-source.zip` match the source hashes in the [original capture manifest](artifacts/2026-11-03-m1/capture-manifest.json); the original executable's hash remains recorded there, but the executable itself was not archived before rebuilding. The earlier capped short probes used an intermediate diagnostic binary whose hash was not saved. Run `python tools/summarize_m1_presentation.py` to validate sample counts, modes, viewport and `Present` status and reproduce [summary.json](artifacts/2026-11-03-m1-presentation/summary.json). Percentiles use the sorted sample at `floor(p × (n - 1))`; medians use the midpoint for even counts.

Captures used the same i9-13900K, RTX 5090, driver 621.01, Windows SDK, compiler, and display reported in the original report. The user had previously reported their game closed; no other Prism process was running before either final series. Other background activity was not controlled. The five-pair captures occurred after the user removed the frame limit. Earlier capped samples and source identities remain preserved as historical evidence, not a matched viewer comparison.
