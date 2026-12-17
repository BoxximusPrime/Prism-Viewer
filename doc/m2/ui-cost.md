# M2 UI checkpoint: initial cost sample

This is an early synthetic measurement, not a live-viewer comparison or a completed M2 result. A fixed scene was rendered at 1280×720 in a non-activating window, with `Present(0)` and tearing enabled. The driver frame limit was zero in a read-only query after capture. Three alternating runs per mode used 300 warmup and 1,000 measured frames; all measured frames were background and returned `S_OK` from `Present`. Other system activity was not controlled.

Values below are medians of the three run medians, in milliseconds. The per-run frame p99 range was 1.58–1.89 ms across the modes.

| Mode | Frame-start interval | UI update CPU | GPU UI scope | GPU blur scope |
| --- | ---: | ---: | ---: | ---: |
| No UI | 0.1452 | 0 | 0 | 0 |
| UI, no blur | 0.1757 | 0.0022 | 0.0030 | 0 |
| UI with glass | 0.2069 | 0.0025 | 0.0132 | 0.0081 |

`gpu_ui_ms` includes blur dispatches, glass composition, and RmlUi geometry. `gpu_blur_ms` is nested inside it and covers the downsample and two blur dispatches only; do not add the two. The full-resolution scene copy is outside both GPU scopes. Frame-start intervals include CPU work and presentation waiting and do not measure displayed FPS. No-UI draws directly to the swapchain, while the UI modes use an intermediate scene texture, so scene scopes are not identical.

At this size the UI modes allocate a logical 3,686,400-byte scene texture; glass adds two half-resolution textures totaling 1,843,200 logical bytes. These exclude driver allocation overhead, geometry, font textures, and residency. The [manifest](artifacts/2026-11-03-ui/manifest.json) identifies the measured source archive, binary and shaders, driver query, and [compressed raw samples](artifacts/2026-11-03-ui/). `python tools/summarize_m2_ui.py` validates sample counts and flags and reproduces [summary.json](artifacts/2026-11-03-ui/summary.json).

The test scene and UI are small; these numbers are useful for regression investigation on the measured machine, not a budget for final UI or production content. Subsequent work may change the implementation identified in this capture.
