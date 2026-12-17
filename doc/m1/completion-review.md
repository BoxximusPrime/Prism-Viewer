# M1 completion review — 2026-11-03

M1's offline acceptance checks are complete. The coordinator independently reviewed the Terra worker's presentation fix and reran correctness checks. This closes the offline milestone, not the separate M0 matched-baseline work or later live-content performance gates. Changes remain local and uncommitted.

The remaining presentation delay had two identifiable causes. A read-only NVIDIA driver query returned a global frame-rate limit of 118 FPS, inherited by `prism.exe`. Its expected interval is 8.4746 ms, matching the earlier floor. The user removed that limit, and a second query confirmed zero (disabled). No driver setting was changed by an agent; the proposed temporary-profile experiment was never executed. The coordinator authored and self-checked this diagnostic, so it is not described as an independently reviewed worker implementation.

After removal, a separate project defect became measurable: the scene requested interval-zero presentation without permitting tearing. The fix checks support, sets the swapchain creation flag, preserves that flag through resize, and passes the presentation flag only with sync interval zero. VSync remains the normal-launch default. Unsupported hardware falls back without requesting an unsupported flag. Both scene and avatar windows disable automatic exclusive-fullscreen switching. These choices follow [Microsoft's presentation requirements](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/dxgi-present).

Reviewed all affected callers, swapchain lifecycle, metrics and CLI changes, tests, and summarization code. New telemetry records foreground/visibility, synchronization and tearing, presentation return status, and sampled DXGI process-local video-memory usage/budget. A sample-valid flag distinguishes unavailable samples from zero usage. This accounting is not per-resource physical residency or proof of production memory headroom.

Independent validation used the separately fetched dependencies in `build/review`, with the reference fixture generator excluded:

```powershell
cmake --build build/review --config Release --parallel 2
ctest --test-dir build/review -C Release --output-on-failure
cmake -S . -B build/review -DPRISM_GRAPHICS_VALIDATION=ON
cmake --build build/review --config Release --parallel 2
ctest --test-dir build/review -C Release -L graphics --output-on-failure
& .\build\review\Release\prism.exe --visible-smoke --metrics .\build\review\visible-presentation-smoke.csv
& .\build\review\Release\prism_avatar_gpu.exe --test-presented
```

Release passed 7/7 tests. CPU checks also passed after validation was enabled; all four graphics checks passed after the validation build finished. The additional visible renderer and presented-avatar checks passed. Renderer coverage includes both tearing-enabled and fallback swapchains, interval-one presentation without the tearing flag, actual OS resize/minimize/restore, depth/normal images, 160 unique meshes, backpressure, stale handles, and retirement. No graphics-validation errors were reported.

The user separately confirmed W/A/S/D, Q/E, Shift, right-drag look, and focus loss/return behave correctly without stuck movement or capture, then closed Prism before benchmarks. This resolves the earlier incomplete manual check; it is user verification, not a claim of coordinator-driven desktop testing.

Independently parsed all five final scene pairs: each contains 1300 unique frames, including 300 warmup frames. All 1000 measured frames in every run were visible, foreground, and returned `S_OK`. Median-of-run-medians was 0.12935 ms with tearing versus 4.1762 ms without it. The scene and simulation were identical. These are application frame-start intervals, not displayed FPS, scanout latency, or an SL viewer comparison. The uncapped avatar captures have mixed whole-frame ordering; compute is still not established as a general winner.

Re-running `python tools/summarize_m1_presentation.py` reproduced the final summary byte-for-byte: SHA-256 `9b22cbd82337c4342dda6d97572cc726d58a79ecf0de428cc53474e54d63a76f`. The [presentation report](../performance/2026-11-03-m1-presentation.md) records per-run statistics, environment changes, budgets, and raw evidence. Earlier captures remain historical evidence rather than being silently relabeled as uncapped runs.

Verified all 62 current source, executable/shader, and artifact identities in the follow-up manifest, plus all 22 previous source files inside the archived snapshot against the original manifest. Independent smoke CSVs contain the expected sync/tearing combinations and valid DXGI memory samples. Final documentation links resolve.

No remaining blocking finding for M1's stated offline scope. The synthetic parallel pose proof and fixture budgets remain valid architectural evidence. Representative SL assets, live avatars, actual appearance/material compatibility, other hardware, and matched viewer speedup belong to later acceptance work. M2 was not started.
