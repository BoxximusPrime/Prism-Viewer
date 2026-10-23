# P3 allocation and camera-ID milestone — 2026-10-17

Status: milestone validated, uncommitted. P3 remains in progress.

## Implementation

A temporary `RenderProjectorShadowCount` setting defaults to two. Current receiver support clamps requests to 0-2. Array allocation uses the committed count; legacy maps are allocated/released as a set. Count zero releases maps and owners. Replacement failure retains previous capacity and storage. Main/probe resource isolation, generation invalidation and current-frame validity remain intact. Existing fixed-pair fade/fog adapters now reject missing slots. Successful transitions do not reload shaders.

Hair and skin each receive three distinct camera IDs instead of aliasing sun/projector views. The ordinary projector range is bounded separately from water and checked against render capacity at compile time. NUM_CAMERAS lifecycle loops already initialize/release the new entries. Memory increase: 120 bytes per occlusion group, 24 bytes per object-cache entry and 24 bytes per traversal mask. Arbitrary receiver routing and persistent UI are later P3 work.

## Validation

Focused production fixtures passed: `test_shadow_storage.py` (both backends; 2/1/0/2/8/negative requests; failed shrink retains capacity; dimension/peak/bound failures; probe isolation; production camera enum separation), `test_no_shadow.py` (owner/content lifecycle, including release clearing slots), and `test_viewer_mcp_cpu.py` (diagnostic count follows 0/1/2 slots). Release build passed: [log](../../output/p3-allocation-build.log). Initial tested executable SHA-256: `5d74f6bd632d3aab56708ee62e41349d81a2d8b2e04d7691a254af74ea1530a18abee140a41ffaa6f`.

MCP-only debug session, remembered login, user's skybox in Brianconnais; original unlocked camera at global (289292.793, 278771.823, 1367.813), forward (-0.00885, -0.97598, -0.21767), FOV 60 degrees, viewport 3440x1369, RTX 5090. Fixed `Deterministic Midday 2` verified in capture sky metadata. Original settings include shadows 2, scale 1, PCSS enabled/quality 0/cleanup 3, local count 4096, ground fog on, volume fog off, SSS on, hair off, alpha projectors on. No camera movement or locking. Warmup 120 frames for the first capture and 45 thereafter; 30 samples each.

| Requested | Committed/sampleable | Depth bytes estimate | Mean frame interval ms | Mean inclusive shadow GPU ms | Raw capture |
|---:|---:|---:|---:|---:|---|
| 2 | 2 | 94668800 | 8.987 | 0.707 | [allocation-2](../../.logs/viewer-mcp/20261018T035618Z-profile-1ca95a74.json) |
| 1 | 1 | 47334400 | 10.731 | 0.477 | [allocation-1](../../.logs/viewer-mcp/20261018T035620Z-profile-64ff7fb5.json) |
| 0 | 0 | 0 | 9.899 | 0.271 | [allocation-0](../../.logs/viewer-mcp/20261018T035623Z-profile-6988b42c.json) |
| 2 | 2 | 94668800 | 10.396 | 0.758 | [allocation-2-restored](../../.logs/viewer-mcp/20261018T035625Z-profile-e1a6be4e.json) |
| 8 | 2 | 94668800 | 11.538 | 0.682 | [allocation-8](../../.logs/viewer-mcp/20261018T035627Z-profile-6a0c29b1.json) |

All 150 frames have the expected allocation, sampleable-owner and main-render counts, zero receiver-admission misses, and unchanged slot snapshots after 150 auxiliary views. No auxiliary projector renders. Requested eight reports `receiver_routing_limit`. Bounded log scan found no GL-error/watchdog indicators. [Analysis](../../output/lighting-p3-foundation-2026-10-17/allocation-analysis.json), [log check](../../output/lighting-p3-foundation-2026-10-17/allocation-log-check.json).

One stale diagnostic (`policy_capacity`) was discovered after the smoke: it reported the legacy physical ceiling instead of the committed count. Corrected in source and covered by a 0/1/2 native regression; final rebuild/check passed. Other capacity, owner, render and memory observations above were correct.

All 155 exported settings match their original snapshot, the entire camera snapshot matches, and Shared Environment/no local override was restored before the diagnostic rebuild. [One-map screenshot](../../.logs/viewer-mcp/20261018T035620Z-allocation-1-ca2fece4.png), [zero-map screenshot](../../.logs/viewer-mcp/20261018T035623Z-allocation-0-85974eb3.png). Room rendering shows no obvious corruption; avatar asset streaming changes between captures, so these are not image-parity evidence.

These short debug captures establish functional lifecycle behavior, not performance gains. GPU scopes are inclusive and must not be added. Native failure injection covers the legacy backend; it was not separately rerun live. Focused hair was disabled in this scene; its camera range is compiled/native checked but not exercised live here. No broad GPU suite or additional device testing was run. Four-plus simultaneous projectors remain unsupported until receiver routing is replaced. Self-review only; separate reviewer remains paused.


## Final build verification

Final Release build passed: [build log](../../output/p3-allocation-final-build.log). Executable SHA-256: `6104f2e5aa5dfdd69132a3c44f2f4a49da6dde63fee5d89d02580dd36f1d8899`. [Final capture](../../.logs/viewer-mcp/20261018T040034Z-profile-208b80dd.json): 120 warmup/30 samples, same camera/viewport, verified fixed Midday, count one. Effective policy/slot/sampleable counts are all one throughout, with zero admission misses and unchanged auxiliary slot snapshots. This final source change affects diagnostics only. Total milestone smoke coverage: 180 frames.

All 155 settings and the full camera snapshot again match the original; Shared Environment/no local override restored. The final Release viewer remains running. Normal checkout untouched. P3 continues with opaque routing; budgets above two are still intentionally capped.
