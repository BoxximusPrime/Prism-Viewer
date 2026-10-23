# Same-region teleport crash repair — 2026-10-17

Status: fixed and validated in the lighting worktree; uncommitted. Lighting-plan progression remains paused for this checkpoint.

## Failure and repair

The user reported immediate closure during a same-region teleport from the 3000 m platform to the lower skybox (described as 1500 m; the later saved camera is at 1367.804 m). Windows recorded access violation 0xc0000005 at RVA 0x186695b in the old Release build. A fresh remembered login reproduced the exact fault. The temporary Windows exception monitor recorded RCX=0 and attempted read 0xb0. Symbol resolution identifies LLVertexBuffer::setBuffer, line 1676. Its direct return slot resolves to LLRenderPass::pushBatchRange; additional stack addresses identify pushBatches, LLDrawPoolSimple::renderDeferred, renderGeomDeferred and display. [Raw exception/register/stack evidence](../../output/lighting-teleport-fix-2026-10-17/exception.json), [symbolized stack scan](../../output/lighting-teleport-fix-2026-10-17/stack-symbols.txt). This is a stack scan with a confirmed direct return slot, not a complete debugger unwind. Installed LLDB crashed internally; that failed debugger attempt is separate from viewer evidence.

The new scheduling placed shadow sorting after main-view sorting. Spatial-group geometry rebuilds in an intervening view can clear the group-owned LLDrawInfo records while the main LLCullResult still holds borrowed pointers. Saving face-pool order does not protect those batch records and their vertex buffers.

The main view now retains LLPointer references to every active prepared draw record before shadow/SSS/hair generation and through main submission. References release at render-scope exit. This preserves the record and its owned buffers without suppressing invalid binds, copying geometry or running a second sort. Retaining all persistent cull arrays was rejected because inactive shadow/impostor views could hold obsolete geometry until reuse or GL shutdown. The extra pointer/reference work is proportional to the main render-map entries; performance impact has not been benchmarked. This is lifetime protection, not caching or an immutable geometry snapshot.

## Build and automated validation

Release build succeeded with the required /m:2 target command. No class data layout changed and no compile failure occurred in this repair. [Executable](../../build-vc170-64/newview/Release/secondlife-bin.exe), SHA256 `249accbf344c38dea2b1092fe2c5d131d5e16949ab063bdf8441c575b893cc62`. [Build log](../../output/lighting-teleport-fix-2026-10-17/build.log).

New test_draw_info_lifetime.py compiles the production retention method and actual LLPointer implementation. It replaces the owning group's map, verifies main batches and buffers survive, covers duplicate passes and inactive capacity, and verifies destruction at scope exit. Existing receiver admission, hardware/fog admission, local-light admission, no-shadow/content validity and MCP CPU/serialization tests all pass. git diff --check passes. No shaders changed, so prior shader GPU suites were not repeated.

## Live validation

GL-debug Release with exception monitoring, remembered login, RTX 5090. Original camera and all 152 graphics settings saved. Fixed Deterministic Midday 2 verified in start/end metadata of all seven captures. Viewport 1008×699, render 756×485. Settings remained at their saved values: shadow detail 2, scale 2, PCSS enabled, local-light cap 4096, alpha receiver selection/projectors enabled, ground fog enabled, volume fog disabled, SSS enabled, hair disabled. Exact settings and camera are in the [session directory](../../output/lighting-teleport-fix-2026-10-17/).

Each capture measured 240 frames; initial skybox warmup 240, subsequent warmups 120. Camera targets: saved lower skybox, original projector test pose at z3005.325, previous failing ground pose (289320,278740,65), and back; repeat twice. No exception or watchdog failure occurred during loading, transitions, captures or screenshots. All 1,680 measured frames had zero admission misses/unknowns, current admission, main/probe snapshot equality and valid sampleable owner/frame/resource generation. These are integration smoke checks with debugger/GL checks active, not performance comparisons.

| Capture | Frames | Invariant failures | Evidence |
|---|---:|---:|---|
| skybox | 240 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T231830Z-profile-79cb191e.json) |
| high | 240 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T231833Z-profile-742f7b29.json) |
| ground | 240 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T231838Z-profile-46a4e49a.json) |
| return | 240 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T231844Z-profile-c5e20cc0.json) |
| high-repeat | 240 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T231847Z-profile-fa716a45.json) |
| ground-repeat | 240 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T231852Z-profile-9ecdcc04.json) |
| return-repeat | 240 | 0 | [raw](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261017T231857Z-profile-9a91f420.json) |

Ground and skybox screenshots were inspected for loaded geometry. They do not establish pixel parity or broader rendering-quality acceptance. The previously failing ground camera now completes twice, but there was no original watchdog stack: a shared cause is plausible, not proven. Standalone glTF, Linden-tree identity and full dynamic face-pool coverage remain broader lighting gates.

After restoring settings/camera and Shared Environment and releasing the camera lock, the user repeated the actual platform/skybox teleport and confirmed: "yup looks like the fix is holding, no crashing". No access violation was recorded. The exception monitor was detached with kill-on-debugger-exit disabled; the viewer was left running. All 152 settings matched before the user test. No world content was edited. Separate reviewer remained paused; this was self-review.

Cleanup correction: ending the MCP test runner also closed its child viewer after the health check (host process lifetime). The repaired Release was relaunched through MCP with remembered login in an ordinary, non-GL-debug session; its MCP host is kept alive. Crash monitor is detached. This closure was a test-host lifecycle effect, not an observed teleport exception.
