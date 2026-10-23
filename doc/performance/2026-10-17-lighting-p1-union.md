# P1 current-frame receiver-union nomination — 2026-10-17

Status: implementation, native checks, Release build and fixed-Midday live smoke checks passed. Uncommitted lighting worktree only; separate reviewer remains paused. This is a self-review checkpoint.

## Scope and validation decision

The user waived dedicated standalone glTF and original Linden-tree live fixtures for this stage and reported correct ordinary/PBR appearance in the skybox. Neither dedicated path is claimed as live-verified. Existing native glTF traversal/bounds and draw-pool lifetime tests still pass. The prior teleport repair passed the user's actual round-trip teleport retest.

Receiver preparation deduplicates source IDs, nominates admitted eligible projectors before generation, and clears the previous target set even when demand is empty. Opaque shader binding no longer nominates or resets targets. Existing projected-area scoring remains, with finite-positive checks and UUID tie-breaking. Source priority/texture statistics are refreshed for alpha/fog-only candidates too; the existing opaque streaming updates remain. Current receiver-demand loss retires an owner immediately; still-admitted score losers retain legacy fades. Snapshot/auxiliary queries do not publish demand or nominations. Current-frame owner/resource depth validation remains unchanged.

No storage expansion, cache reuse, new score model, hysteresis or time-only projector fade is included. This isolates admission authority from those subsequent P1/P2/P4 changes.

## Native checks

Passed `test_no_shadow.py`, `test_receiver_admission.py`, `test_hardware_light_admission.py`, `test_local_light_admission.py`, `test_draw_info_lifetime.py`, and `test_viewer_mcp_cpu.py`. Added production nomination extraction checks for deterministic ties in either visit order, repeated candidates, zero/negative/nonfinite scores, current demand loss, stale demand and snapshot isolation. Existing eligibility, two-slot handoff, auxiliary ownership and content-publication tests remain passing. `git diff --check` passed.

## Build and live evidence

Build command: `cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2`.
Build log: [build.log](../../output/lighting-union-2026-10-17/build.log).

The prior lighting viewer was not running at the start of testing; MCP state save failed with bridge unavailable and process inspection found no viewer. Save fresh camera/settings after launch before temporary mutations. All new captures are functional smoke tests, not optimization comparisons; require fixed Midday metadata and identical viewport for any comparison. GPU scopes are inclusive.

## Completed live checkpoint

Release build passed. Executable SHA256: `8c1713f2a7067d9af085ccd643fd91a6d7ebf06806a2ca22c79f1f5405bc4fa5`.
Canonical executable: [secondlife-bin.exe](../../build-vc170-64/newview/Release/secondlife-bin.exe).

RTX 5090, GL-debug Release, remembered login. Skybox in Brianconnais: original position `[289292.79270744324,278771.82287597656,1367.8060302734375]`, forward `[-0.0088518858,-0.9759812951,-0.2176748812]`, FOV 60 degrees. Exact camera and all original settings: [camera](../../output/lighting-teleport-fix-2026-10-17/union-original-camera.json), [settings](../../output/lighting-teleport-fix-2026-10-17/union-original-settings.json). Shadow detail 2, resolution scale 2, PCSS enabled, alpha receiver/projector lighting enabled, ground fog enabled, volume fog initially disabled, SSS enabled, hair disabled. The camera lock uses the existing MCP measurement viewport of 1008×699; the initial unlocked screenshot was 3440×1369 and is not a matched comparison.

Eight captures × 240 measured frames = **1,920 frames**, with verified Deterministic Midday 2 at both ends of every capture. Baseline warmup 1,200 frames; subsequent warmups 120 frames. These are bounded integration smoke checks, not repeated optimization measurements. The user was running another game, another reason not to interpret GPU timings as a performance comparison.

| Capture | Receiver-union counts | Owner-frames outside opaque admission | Failures | Raw artifact |
|---|---|---:|---:|---|
| union-fixed-baseline | 10 | 0 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T233748Z-profile-d5299e34.json) |
| union-fixed-cap0 | 0 | 0 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T233752Z-profile-6507c79a.json) |
| union-fixed-cap1 | 8 | 480 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T233757Z-profile-1768662d.json) |
| union-fixed-cap2 | 10 | 480 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T233803Z-profile-12817e8f.json) |
| union-fixed-cap4096 | 10 | 0 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T233808Z-profile-0c28118d.json) |
| union-fixed-fallback | 1 | 0 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T233812Z-profile-7943960c.json) |
| union-fixed-fog | 10 | 0 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T233817Z-profile-e4079c92.json) |
| union-fixed-replay | 0, 1, 10, 13 | 0 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T233837Z-profile-d11c5433.json) |

All frames: zero receiver misses/unknowns; no duplicate or nonadmitted owners/pending owners; final nominations match current candidate score/UUID ranking; main and end-of-auxiliary snapshots match; every sampleable map matches owner, frame and resource generation. Cap zero has no owners. Cap one/two demonstrate selected alpha-relevant projectors absent from the opaque list. Hardware fallback at cap one has one union source. Camera replay switches to the known 3005 m platform at frame 60 and returns at frame 180, with no crash or stale ownership across empty/changing demand. This is camera replay, not a new avatar teleport test. [Validation output](../../output/lighting-union-2026-10-17/validation.json) includes exact results and raw links.

The first seven captures (1,680 additional frames) had the same invariant success but **unverified Midday** (empty sky name); they are retained as incidental functional evidence and excluded from the controlled matrix. The first UI hotkey did not establish the required environment. The user stopped Computer Use with Escape while gaming; no further desktop input was issued. Automatic review initially blocked even the queued MCP cleanup; after the user explicitly clarified MCP was permitted, restoration and subsequent testing used MCP only. The user then set Midday manually and metadata was verified before repeating the matrix.

Fixed-Midday baseline and return screenshots were inspected: room/avatar geometry and lighting remain present after camera cuts. Existing pronounced colored/high-contrast edge appearance is also present in the prior repair checkpoint's screenshot; this check does not establish pixel parity or resolve that pre-existing visual characteristic. [Baseline](../../.logs/viewer-mcp/20261017T233748Z-union-fixed-9a70aee5.png), [return](../../.logs/viewer-mcp/20261017T233837Z-union-fixed-return-556a4334.png).

MCP restored all 152 graphics settings exactly, restored the saved camera, released its lock and confirmed a connected logged-in viewer. The current session remains GL-debug. The user confirmed restoring Shared Environment afterward; no desktop input was used for restoration. No world content changed.

## Remaining limits

Dedicated standalone glTF and Linden-tree live coverage is waived for this stage, not passed. Full dynamic face-pool coverage and broader hardware/quality/performance acceptance remain open. Two slots, legacy projected-area score and velocity-dependent projector handoff fade remain. Next P1 slice: receiver-benefit scoring/retention and elapsed-time-only fades with their own native and live transition checks. Storage expansion and cache activation remain separately gated. No shader source changed in this slice; prior GPU shader checks were not repeated.
