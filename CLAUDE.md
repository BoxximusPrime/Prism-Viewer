# Prism

A Second Life viewer written from scratch in C++23 on Direct3D 12 (via NVRHI), Windows only. `doc/viewer-guide.md` describes features and controls; `IMPLEMENTATION-PLAN.md` and `FEATURES.md` describe scope.

## Current work

A performance pass on avatar and general geometry rendering, before new features. Start with `doc/performance/2026-11-10-rendering-review.md`: it holds the measured baseline, all findings, the order of work, and the exact state of the change in progress. Keep its "Where things stand" and step sections up to date as work lands.

## Build and run

- Build: `build.bat --no-pause` (configures and builds the `release` preset). Always build through it, small rebuilds and error checks too, never `cmake --build` directly: it sets `_CL_=/MP12`, which compiles up to 12 files at once and is much faster.
- There is no automated test suite: it was removed on 2026-11-19 because it made builds slow. Check changes in the viewer, or offline with `build\release\Release\prism.exe --world-replay fixtures\m3.events --frames 240 --capture <file.bmp>`.
- Test scenes (`doc/test-scenes.md`): `prism.exe --test-scene shadows|lighting|ocean [--test-view <view>]` opens a flat-coloured offline world built to show shadows, AO/GI, or sky and water; `tools/test_scenes.py` writes them to `data/scenes/`.
- D3D12 debug layer build: `cmake --preset validation`, `cmake --build --preset validation`. For correctness, not timing.
- Package: `stage.bat` lays out a self-contained viewer in `build\stage\Prism` from the last release build (CMake install rules, component `viewer`). A `shaders` folder beside `prism.exe` makes it packaged (`src/runtime_paths.cpp`): files are found only beside it, and logs, evidence and captures go to `%LOCALAPPDATA%\Prism`. Run from the build tree, it uses the build and source paths as before.
- Crashes: `src/crash_report.cpp` writes `crash-<UTC>.txt` (stack as offsets) and `.dmp` to `logs\crashes` (`build\crashes` from the build tree), and the next launch says so. `python tools/crash_report.py <crash-....txt>` names the stack from that build's `prism.map`; `stage.bat` keeps `prism.exe`, `.map` and `.pdb` per version in `build\symbols`. `prism.exe --crash-test` crashes on purpose; `--crash-test-thread` with an exception leaving a thread.
- Output: `prism.exe` is a windowed program with no console. Started from a pipe or a redirect (the MCP server, `> file`) it prints there; otherwise to `prism.log` in the log folder (`build\` from the build tree), the run before kept as `prism.previous.log`. In PowerShell, `& prism.exe` does not wait for it: pipe it to `Out-Null` or use `Start-Process -Wait`.
- Releases: `doc/release.md` is the checklist for building, checking and zipping a beta.
- Run: `run.bat` (indexed-indirect renderer, the default path). `run.bat --direct --no-pause` selects the direct comparison renderer.

## Measuring

- F4 in the viewer records a capture to `build/performance/<UTC timestamp>/` (`frames.csv`, `summary.json`, `manifest.json`). `doc/performance/captures.md` defines every field. Nested timers must not be added to their parents, and worker `*_ms` totals are summed across threads, not frame time.
- Compare like with like: same spot, VSync off, streaming settled, same settings. Report medians and say what was not controlled.
- A change is not a performance win until a capture shows it.
- When a capture says a thread is slow but not why, `python tools/sample_threads.py <pid>` samples the running viewer's busiest threads and names where they are (needs `prism.map`, which the build writes beside `prism.exe`). It also shows time spent in or waiting for the heap, which no capture field does.

## Driving the viewer

`.mcp.json` registers `tools/prism_mcp.py`, an MCP server that starts the viewer with `--agent-control` and drives it through a pipe (`doc/mcp-server.md`; Dev > Agent control opens the same pipe in a running viewer; the Dev menu shows only with Settings > Interface > Overlays > Show Dev menu). Tools: `viewer_status`, `viewer_launch`, `viewer_attach`, `viewer_quit`, `viewer_log`, `session_status`, `login`, `logout`, `camera_get`, `camera_set`, `camera_release`, `screenshot`, `settings_list`, `settings_set`, `settings_reset`, `capture_start`, `capture_stop`, `metrics`, `teleport`, `wait_for`, `window_set`, `spot_save`, `spot_list`, `spot_go`, `capture_run`, `capture_compare`, `sample_threads`, `crash_report`, `object_at`, `world_freeze`, `dev_actions`, `dev_run`, `replay_render`, `scene_list`, `scene_open`, `viewer_restart`, `ui_windows`, `ui_elements`, `ui_click`, `ui_type`, `chat_read`. Clicks that would act on the grid as the person are refused (deny list in `src/ui_agent.cpp`). Setting changes are overrides that are never saved unless `persist` is passed; viewers the server launched close when it shuts down. For a performance claim: `spot_go` with `settle`, alternating `capture_run`s of each side, `capture_compare` on each pair, and report what it lists as not controlled. Quit the viewer before building, or linking `prism.exe` fails; `viewer_restart` with `rebuild` does both and puts the session back.

## Layout

- `src/` viewer source. `renderer.cpp` (`Renderer::draw`) is the frame; `avatar_frame.cpp` and `avatar_pose.cpp` are avatar evaluation; `world_scene.cpp` owns scene instances; `renderer_impostors.cpp` is avatar impostors.
- `shaders/` HLSL. `tools/` the thread sampler, recording launchers and icon generators. `fixtures/` the offline replay. `doc/` design notes and measurements.
- `E:\BoxxyViewer` is the previous viewer (an LL fork). Do not copy its code or its threading model. It is the reference for behaviour and design: before designing a system or a fix, read how it does it and do the same. Don't invent a new approach where its approach works. Do better only where there is a real reason, usually client performance, and say what is better and why.

## Conventions

- Source files mix CRLF and LF line endings. Preserve each file's existing endings when editing.
- The code style is dense: several statements per line, few blank lines. Match the surrounding file.
- Do not commit unless asked.
