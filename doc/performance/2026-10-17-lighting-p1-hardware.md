# P1 hardware fallback validation — 2026-10-17

Status: implementation uncommitted; projector-scene smoke checks pass, broader acceptance blocked by a ground-scene watchdog hang. Receiver union remains diagnostic; previous-frame shadow nomination is unchanged.

## Build and setup

Clean Release 0.10.0.54546, SHA256 `a6e45125ee010901b9e70c2fe8d7e378669989ccf521ae9926c696c0b1962d09`. [Executable](../../build-vc170-64/newview/Release/secondlife-bin.exe). Compile constness errors were corrected; 708 affected target objects/PCH were discarded before the successful clean build.

MCP remembered login, GL debug enabled, RTX 5090 / NVIDIA 617.14. Brianconnais projector scene, camera global (289293.521574, 278766.805313, 3005.325195), FOV 60 degrees. Viewport 1008×699, render 756×485. Fixed `Deterministic Midday 2` verified at both ends of every capture. Shadow detail 2, scale 2, PCSS enabled. [Exact plan/settings and warmups](../../output/lighting-p1-hardware-2026-10-17/tests-plan.json); each capture has 180 measured frames after 120 or 240 warmup frames. Camera and original settings were saved before modifications.

## Results

All 1,980 measured frames: zero admission misses/unknowns, current admission, identical end-of-render/end-of-views snapshots, and sampleable slot owner/frame/resource-generation agreement. Twenty ordinary alpha receivers; zero standalone glTF receivers. Hardware fallback caps 0/1/2 constrain successful admission; enabled selection and fog restore correctly. Fog off/reallocation changes fog admission 3→0→3. These are correctness smoke tests, not optimization measurements; inclusive GPU scopes are not summed.

| Capture | Frames | Union lights | Hardware receivers | Fog lights | Evidence |
|---|---:|---:|---:|---:|---|
| baseline | 180 | 3 | 0 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T215854Z-profile-4f752850.json) |
| fallback-4096 | 180 | 3 | 20 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T215858Z-profile-a1e215c8.json) |
| fallback-1 | 180 | 1 | 20 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T215901Z-profile-d42c7593.json) |
| fallback-2 | 180 | 2 | 20 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T215905Z-profile-a5970ffc.json) |
| fallback-0 | 180 | 0 | 20 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T215907Z-profile-86d36184.json) |
| fallback-restored | 180 | 3 | 20 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T215911Z-profile-fdbd12eb.json) |
| visible-fog-enabled | 180 | 3 | 0 | 3 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T215916Z-profile-de64f3d6.json) |
| visible-fog-zero | 180 | 0 | 0 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T215919Z-profile-c33bba59.json) |
| visible-fog-restored | 180 | 3 | 0 | 3 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T215921Z-profile-53280513.json) |
| fog-off | 180 | 3 | 0 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T215925Z-profile-72a9c762.json) |
| fog-reallocated | 180 | 3 | 0 | 3 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T215929Z-profile-a85d0009.json) |

Baseline, fallback and fog enabled/zero screenshots were inspected: colored projector illumination is present when enabled and absent at zero cap, with expected geometry/shadows. Avatar animation prevents pixel-equivalence claims. Screenshot wrappers and raw paths are in the [session directory](../../output/lighting-p1-hardware-2026-10-17/).

Native production-extraction checks pass for hardware admission/backfill/fades, water gates, fog success/failure/snapshot publication, ordinary alpha cache/palette readiness, and all eight lit standalone glTF traversal combinations. Existing local admission, no-shadow and MCP serialization checks pass. Alpha GPU tests pass (two sets of 36 cases, six overlay variants, 180 projector cases). Shader audit: 273 programs, zero errors, six known explicit-mapper warnings. Failure log was empty, but this does not negate the watchdog failure below.

## Ground inspection failure and remaining gates

After the eleven successful captures, `viewer_restore` succeeded. A camera-only inspection moved to (289320,278740,65), forward (0,1,-0.35), without teleporting the avatar. Terrain and incompletely streamed objects appeared. The subsequent MCP screenshot timed out; at 22:03:31 UTC the watchdog reported `Pipeline:RenderGeomDeferred` and terminated the viewer. [Preserved log](../../output/lighting-p1-hardware-2026-10-17/ground-hang-SecondLife.log). No minidump was found in that session's dump directory (only static debug information). The label is not a stack trace or established root cause. Asset HTTP timeouts also appear; causality is unknown. Do not count this as terrain/tree acceptance or dismiss it as unrelated.

Before authoritative union selection: reproduce/isolate this hang with a stack-enabled build or debugger; validate terrain/Linden-tree and changing face-pool lifetimes; exercise standalone glTF live (native traversal tests do not replace driver/scene coverage), invalid-bound fallback, and broader moving/rigged receivers. Projector time-only fades, benefit ranking/hysteresis, storage expansion and caching remain separate gates. No world objects were edited or uploaded.

## Restoration

The first post-crash restore request timed out. MCP relaunch and remembered login succeeded. All 152 original graphics settings matched after recovery. Original camera position/FOV were reapplied exactly; orientation roundtrip differs by approximately 0.006 degrees. Camera lock was released. Shared Environment was reapplied with Ctrl+Shift+X, final screenshot/metadata saved, and recovered viewer quit normally. The old watchdog application's error dialog was dismissed. Both pre-crash and recovery logs are retained. No independent reviewer was used.
