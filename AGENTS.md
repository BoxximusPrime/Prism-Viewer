# Codex build convention

- Build the viewer with the `Release` configuration unless the user explicitly requests another configuration.
- Use: `cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2`
- The canonical executable is `E:\BoxxyViewer\build-vc170-64\newview\Release\secondlife-bin.exe`.
- When reporting a completed build, link to that executable and do not direct the user to another configuration directory.
- If a compile fails after changing a class layout in a header, discard the affected target's compiled objects and precompiled header before rebuilding. An incremental retry can retain objects built against the old layout even when the link succeeds.

## Feature inventory

- Keep `FEATURES.md` up to date. When adding or substantially changing a major user-facing viewer feature, update the relevant section with a concise bullet as part of the same change.
- Mark work as in progress when it is not yet committed or confirmed complete.

## Live rendering tests

- Use the local `prism-viewer` MCP for launch, remembered login, camera replay, screenshots, and rendering captures. Setup and measurement semantics are in `doc/viewer-mcp.md`.
- Use MCP `environment_set("midday")` for the fixed Midday environment and `environment_set("restore")` afterward; verify the returned sky before capturing. Use the fixed Midday environment for profiling and record it with the captures; changing sun angles substantially change the shadow workload. Reapply it after viewer restarts and verify the captured sky metadata before comparing timings.
- For a direct capture, call `profile_start` without changing camera or graphics settings. Camera locking is optional. When a test does change the camera or settings, save the original camera and restore temporary changes afterward. Compare at the same viewport dimensions; GPU scopes are inclusive and must not be added together.
- Treat short integration captures as smoke tests. Optimization conclusions require warmed, repeated captures and matching visual checks in scenes that exercise the feature.
- Record measurement sessions in a dated Markdown report under `doc/performance/`, including the build, scene/camera, settings, warmup/sample counts, results, raw artifact links, and comparison limitations.

## Lighting worktree isolation

- When working in `E:\BoxxyViewer-Lighting`, run source, configuration, build, and test commands from that checkout on `codex/lighting`.
- For this worktree, the canonical Release executable is `E:\BoxxyViewer-Lighting\build-vc170-64\newview\Release\secondlife-bin.exe`; this overrides the normal-checkout executable path above.
- Configure a separate build directory here before the first build. Do not copy or share the normal viewer's CMake cache, compiled objects, or build directory, since those can retain absolute paths into `E:\BoxxyViewer`.
- For live rendering tests, explicitly launch the lighting worktree's executable and record its build identity. The normal checkout remains the stable viewer.

## Lighting architecture and review

- Follow the governing architecture directive in `docs/LIGHTING-SHADOWS-IMPLEMENTATION-PLAN.md` throughout the lighting project. Rework existing systems when concrete lighting requirements expose a correctness, performance, resilience or maintainability weakness; do not settle for a fragile integration.
- Keep the current-state analysis, implementation plan and review log current. The separate reviewer agent is paused by user direction (2026-10-17); preserve historical independent findings and label subsequent self-review accurately. Preserve unresolved acceptance gates explicitly.
