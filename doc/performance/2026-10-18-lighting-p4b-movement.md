# P4b movement bounds — 2026-10-18

Status: Release, focused native checks and MCP integration passed; uncommitted. P4b remains open and reuse remains disabled.

Build: `E:/BoxxyViewer-Lighting/build-vc170-64/newview/Release/secondlife-bin.exe`, SHA-256 `1B7176BBEA0307429270A55CBD579A0923C885DEA9B2B5BA76713C3961434ABA`. [Build log](../../output/p4b-movement-build.log).

Drawable-owned movement transactions retain old published bounds, coalesce queued movement, resolve the original journal event only if retained, and append completion for captures made while pending. Pending movement blocks even newer capture cursors. Publication/destruction is lifetime-safe with no retained drawable pointers. Unknown destination at destruction, origin shifts, unknown bounds and ring overflow fail conservatively. Ordinary bridge bounds and static unrigged-volume bounds are spatially scoped; deformed/attachment/animesh and unresolved local-space bounds are not assumed complete.

Native checks passed: `test_shadow_dependency_policy.py`, `test_projector_submissions.py`, `test_projector_cache_diagnostics.py`. New cases exercise old-location exit, destination entry, distant exclusion after completion, repeated queueing, pending queries newer than begin, origin shifts, journal overflow, destruction and pending destruction. Production publication hooks were reviewed against volume generation, spatial update/bridge rebound, avatar override and partition-move ordering. Self-review only; reviewer remains paused.

## MCP scene and samples

Brianconnais skybox, fixed **Deterministic Midday 2** verified in all captures, 3440×1369 viewport. Original camera position: `[289293.6673336029, 278770.2801361084, 1369.0406494140625]`. [Saved full camera](../../output/lighting-p3-foundation-2026-10-17/p4b-movement-original-camera.json). Retained user PCSS/backend settings; temporary diagnostic configuration: count 8/resolution 512 then count 2/resolution 256, exact depth comparisons and frozen TAA jitter. Replay offsets the camera 1 m on global X and returns.

| Capture | Warmup frames | Sample frames | Mean frame interval, with diagnostic overhead | Raw data |
|---|---:|---:|---:|---|
| eight-depth | 240 | 120 | 28.32 ms | [capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T172230Z-profile-74159fa6.json) |
| replay | 120 | 180 | 28.50 ms | [capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T172244Z-profile-90082a2b.json) |
| two-depth | 240 | 120 | 13.53 ms | [capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T172251Z-profile-ed117e49.json) |

420 frames / 2,640 slot observations and compatible fresh-depth comparisons; 1,922 depth-changing pairs. All sampled slots had current owner/resource publication and fresh rendering, zero receiver-admission misses, finite bounded observations and zero unknown deformation draws. Unknown texture-binding draw observations totaled 420 and remain conservative; this run does not establish a complete binding key. There were 16 during-capture and 16 late membership-invalidated slot observations. Pending movements ranged 0–3 in the first capture and returned to zero; replay and two-slot samples remained at zero. No evidence of accumulating pending movement in these captures.

Membership changed in every interval, so submitted-unchanged observations remained zero. **This is not cache-hit equivalence or optimization evidence.** Group rebuild/membership uncertainty and incomplete deformation bounds still prevent profitable reuse. No repeated diagnostics-off timing comparison was performed.

[Inspected screenshot](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T172231Z-p4b-spatial-eight-e99cf436.png): room geometry, avatar and projector illumination appear coherent. Still-image smoke check only. [Machine-readable analysis](../../output/lighting-p3-foundation-2026-10-17/p4b-movement-analysis.json).

All 160 graphics settings, original camera/lock state and shared environment/water restored and compared. Viewer remains running with diagnostics off; desktop input was untouched.

Remaining validation: controlled live caster entry/exit/teleport and destruction, moving linksets across partition/region changes, active hair and standalone animated glTF. Camera replay does not substitute for moving-object validation. Next implementation: resolve group rebuild/membership uncertainty and prove deformation envelopes where possible, then finish raw binding/raster completeness and frozen-state forced-refresh/final-receiver equivalence before P4c.
