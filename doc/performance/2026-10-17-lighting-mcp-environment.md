# Viewer MCP environment controls — 2026-10-17

Status: Release/native/MCP/live validation passed; uncommitted lighting worktree. Self-review only; reviewer remains paused. The user requested this prerequisite before restarting Codex and resuming P1 scoring, retention and time-only fades. No renderer selection/fade changes were made in this slice.

## Implementation

`environment_get` reports effective sky/water, selected environment, local-override presence, pending/error state and restore availability. `environment_set` supports midday, sunrise, sunset, midnight, shared and restore, using the same sky assets as the World menu. There are no world/parcel/region edits and no desktop input.

The original local `DayInstance` and selection are retained before the first change. Application detaches that instance before changing local settings, so custom day cycles, fixed overrides, water and animation state remain available for restoration. `LLEnvironment::restoreLocalEnvironment` restores the retained instance, not a reconstructed fixed sky. Request generations invalidate superseded asset callbacks, including after restore or bridge cleanup. The MCP wrapper waits for asset completion; timeout restores the saved environment. Asset failures are reported and do not apply the failed preset. Active captures, benchmarks and editor previews reject mutations; pending loads block capture/snapshot start. `viewer_restore`, bridge loss/disable and normal viewer cleanup restore the original environment.

## Validation

- `test_environment_automation.py`: production lifecycle extraction passed invalid presets, editor-preview rejection, delayed completion, superseded callbacks, restore-before-completion, failed/wrong-type assets, local instance/flags preservation, no-local/selected-mode restoration, repeated restore and capture guard assertions.
- `test_viewer_mcp.py`: 19 tests passed, including real MCP discovery of both tools, wait/error/timeout handling, benchmark rejection and existing bridge/benchmark checks.
- `test_viewer_mcp_cpu.py`: existing capture/replay/serialization/CPU-scope regression suite passed.
- Release command: `cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2`; completed without compile failures. [Build log](../../output/lighting-environment-mcp-2026-10-17/build.log).
- [Release executable](../../build-vc170-64/newview/Release/secondlife-bin.exe), SHA256 `df56a1bb33dd00fa5dc36aa9a99a519599348908fe1688121b9412bd7679b9b3`.

## Live MCP-only session

Ordinary Release, remembered login, Brianconnais skybox, RTX 5090. No camera/settings changes requested. Exact original/final camera, settings and environment responses are saved in the [session artifacts](../../output/lighting-environment-mcp-2026-10-17/). The camera remained unlocked; ordinary avatar/camera motion was not frozen. Viewport 1008×699 for the capture. Existing settings included shadow detail 2, resolution scale 2, local-light cap 4096, PCSS and alpha receiver/projector lighting enabled, ground fog enabled, volume fog disabled, SSS enabled and hair disabled.

Midday, Sunrise, Sunset and Midnight all returned their expected sky names, pending=false and no error. Shared cleared the local override. `restore` returned to the initial selection with no local override and no saved restoration remaining. A second Midday change followed by `viewer_restore` also restored the initial shared selection. All 152 graphics settings were unchanged. The viewer remains connected, logged in and non-GL-debug; its MCP host is kept alive.

One direct 60-frame capture after 120 warmup frames confirmed **Deterministic Midday 2** in start/end metadata. This is a functional environment-control smoke check, not a performance result. GPU scopes remain inclusive. A separate 2,000-frame capture request with 2,000 warmup frames was started solely to verify mutation rejection: setting Sunset was rejected while `environment_get` remained readable; the guard capture was then cancelled.

[Completed Midday raw capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T235059Z-profile-c5f65438.json).

## Restart handoff and limits

Restart/reconnect Codex using `E:/BoxxyViewer-Lighting/.codex/config.toml`, which points `prism-viewer` to the lighting server. The normal checkout's server does not expose these worktree-only tools. If the MCP host shuts down its child viewer during restart, use `viewer_launch` and remembered `viewer_login` again, then set Midday explicitly for new lighting captures.

Next resume P1 receiver-benefit scoring, stable retention and elapsed-time-only fades under the architecture directive. Dedicated glTF/tree live coverage remains waived for that stage. Network failure and delayed/superseded callback behavior were exercised with controlled native fixtures, not induced against the live asset service. Custom local day-cycle restoration is covered by retained-instance logic/native fixtures; the live session began in Shared Environment. Crash recovery cannot retain an in-memory restore snapshot. No performance claim is made.
