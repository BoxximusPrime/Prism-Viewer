# P3 live capacity, handoff and cost acceptance — 2026-10-18

Status: this acceptance stride passes; P3 remains in progress. No production code changed or rebuild was required. The user confirms the Afternoon precision repair looks much better; this is visual acceptance of the reported improvement, not proof that every historical PCSS defect is gone.

## Build and protocol

Lighting worktree `E:/BoxxyViewer-Lighting`, `codex/lighting`, Release executable `build-vc170-64/newview/Release/secondlife-bin.exe`, SHA256 `9dd13b01c0854e5eb01bb53fb9b78406cbaf72b018a836af23d5700a23f5b7fa`. MCP launched the viewer (it was no longer running) and used remembered login. RTX 5090, NVIDIA 617.14, ordinary non-GL-debug session. No desktop controls or world-object edits.

Scene: Brianconnais skybox interior, camera global position `[289290.29144477844, 278767.8681793213, 1367.813232421875]`, 3440 x 1369, vertical FOV 60 degrees. Saved original forward `[0.9452943205833435, 0.24297396838665009, -0.21767468750476837]`; busy comparison rotates this pose 160 degrees in yaw. Exact poses/settings are retained in the session plans and raw captures. Fixed `Deterministic Midday 2` verified at capture start/end. PCSS on, bias 7 mm, cleanup 3, quality 0, shadow resolution scale 1, TAA enabled, VSync off and uncapped. Settings other than the intended test control remain matched.

## Correctness evidence

3,990 detailed frames across 26 captures pass unique-owner/cap bounds, current owner/frame/resource depth validity, zero receiver-admission misses, unchanged slot records after auxiliary views and elapsed-time fade recurrence. The reproducible [analysis script](../../output/lighting-p3-foundation-2026-10-17/analyze_acceptance.py) and [results with every raw artifact](../../output/lighting-p3-foundation-2026-10-17/accept-all-analysis.json) preserve the checks.

- All requested budgets 0–8 exercised. The initial angle only has three candidates; the busy angle fills 4, 5 and 8 slots and supplementary checks fill 1, 3, 6 and 7. Combined with the two-slot run, every supported count has live populated coverage. Eight maps are genuinely sampleable, rather than merely allocated.
- Four-slot camera replay: 1,200 measured frames after 240 warmup, ten yaw steps at 120-frame intervals. Eleven distinct owners, 13 slot-owner changes, 4,645 same-owner fade recurrences; no duplicate, stale-depth or auxiliary ownership failure. Some views have more than four eligible candidates, including a fifth and higher competitors. Completion restores the locked pose. This verifies measured handoffs, not isolated silhouette-by-silhouette visual attribution.
- Local-light count zero clears all owners/sampleable slots; restoring it recovers eight. Sorted-alpha versus Exact OIT and disabling focused skin/hair preserve ordinary eight-slot validity. These are lifecycle/routing checks, not proof of detailed focused-hair appearance.
- Volume fog enabled with no authored volumes exercises its empty fallback only. A separate temporary ground-fog layer at altitude 1365 m, height 10 m, density 0.025 admits eight fog lights while eight maps remain valid. Ground fog still has its separate four-cookie/eight-light limits; eight admissions do not imply eight textured fog projectors.
- Source image reviews at budgets four/eight and ground fog show no obvious corruption. Standalone glTF receivers are absent. This scene does not isolate four individually attributable shadow silhouettes; that visual gate remains open.
- Shader resource audit passes 266 loaded programs, zero errors; existing mapper warnings remain. No new broad shader test rerun was needed for this validation-only stride.

## Warmed packed-pair baseline

Nine captures, three repeats per budget, 300 warmup / 600 measured frames each: 5,400 samples. Orders 2/4/8, 8/4/2, 4/2/8 reduce ordering bias. Same busy camera and viewport, fixed Midday, shadow diagnostic records disabled for these timing captures. Start/end occupancy equals requested count in every run. [Run means and raw links](../../output/lighting-p3-foundation-2026-10-17/accept-cost-analysis.json).

| Budget | GPU frame mean ms | Lighting total ms | Extra-pair resolve ms | Projector raster ms |
|---|---:|---:|---:|---:|
| 2 | 5.859 | 3.338 | 0.000 | 0.326 |
| 4 | 7.379 | 3.982 | 0.566 | 0.708 |
| 8 | 9.280 | 5.433 | 1.709 | 1.507 |

These are means of three run means. GPU scopes are inclusive: do not add columns or the filter scope to resolve time. Frame mean ranges across runs are 5.789–5.918 / 7.230–7.536 / 9.148–9.366 ms for 2/4/8. The user may be gaming concurrently; external GPU contention is uncontrolled. This is a local repeated cost baseline, not a portable FPS promise or proof that packed pairs beat scratch.

## Architecture decision and next gates

Retain the current packed-pair reference until an equivalent reusable-scratch experiment exists. The measured extra-pair resolve cost (~1.71 ms at eight) makes the comparison material. The scratch experiment must preserve PCSS cleanup and all sun/AO, opaque/MRT, alpha/fog, probe and source-readiness contracts; resolve/filter/consume must finish before overwriting a light's visibility. Compare matched four/eight-light views and memory alongside timings. Do not claim a winner from estimated allocation alone or remove cleanup to manufacture a speedup. No experimental shipping mode or new UI was added in this stride.

Remaining P3 gates: isolated four-shadow visual attribution; reusable-scratch implementation and matched cost/quality comparison; preferences interaction/Cancel/Default and deliberate save/restart roundtrip; source deletion/type-change visuals; broader GPU/driver and detailed focused receiver cases. The already-saved eight-projector setting survived this launch, but MCP temporary overrides do not exercise preferences persistence. Prior P1 glTF/tree user acceptance remains recorded; this stride does not fabricate new P3 glTF coverage. P4 caching remains unimplemented. Reviewer remains paused; these are self-checks.

## Restoration and images

All 156 graphics values restored exactly; original camera position/FOV restored, orientation within 0.00001 per component, lock released. Shared Environment restored with no local override. The shared day cycle advanced naturally, so sky values differ from login; water matches. Viewer left running. No server light settings changed.

- [Four occupied slots](../../.logs/viewer-mcp/20261018T135906Z-accept-busy-4-a0be528a.png)
- [Eight occupied slots](../../.logs/viewer-mcp/20261018T135919Z-accept-busy-8-e24e649d.png)
- [Ground-fog receiver check](../../.logs/viewer-mcp/20261018T140330Z-accept-ground-d2173ec7.png)
- [Session plans and restoration evidence](../../output/lighting-p3-foundation-2026-10-17/accept-all-analysis.json)
- [Shader audit](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T140233Z-shader-resources-00f5ebb2.json)
