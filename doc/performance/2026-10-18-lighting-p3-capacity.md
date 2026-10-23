# P3 bounded capacity and receiver integration — 2026-10-18

Status: uncommitted; repaired Release, focused native/GPU checks and enabled-shadow live smoke passed. P3 remains in progress.

## Build and scope

Worktree `E:/BoxxyViewer-Lighting`, branch `codex/lighting`, Release target `secondlife-bin`, built with `/m:2`. Executable SHA256 `360c52e72ce1e1ddd9561fe0b33eeba93257198b70904f8f65bde84211bd0cd6`.

Array budgets 0–8 (default two), legacy 0–2; expanded dedicated camera range and global matrices, shared alpha/glTF PCF/PCSS/SSS and fog routing. Opaque pairs now become reachable above two. No new server light properties. Independent fog admission and focused capture budgets stay unchanged.

## Focused milestone checks

- [Release build](../../output/p3-capacity-build.log): passed.
- `test_shadow_storage.py`: allocation transitions 0/1/2/3/4/5/8, negative/over-limit requests, backend limits, atomic failure retention and probe isolation passed.
- [Ownership](../../output/p3-capacity-ownership.log), [diagnostics](../../output/p3-capacity-diagnostics.log), [opaque scheduler](../../output/p3-capacity-pairs.log), [opaque routing](../../output/p3-capacity-routing.log): passed.
- [Production PCF/PCSS](../../output/p3-capacity-pcss.log): 1,400 GPU cases on RTX 5090, GLSL 330/430; all eight global slots, valid/invalid masks and pair offsets with opposite-depth neighboring layers.
- [Cleanup/resolve](../../output/p3-capacity-cleanup.log): 16 production cleanup/spotlight cases plus six resolve-mode checks passed.
- [Array fog](../../output/p3-capacity-fog.log): 412 cases, including eight isolated global slots and disabled masks. [Legacy fog](../../output/p3-capacity-fog-legacy.log): 396 cases passed. Both GLSL 330.

## Live protocol and limitations

MCP only; fixed Midday with captured sky verification, unchanged camera/viewport across budget changes, temporary settings restored. Planned short smoke at two, four, eight, odd and zero budgets with resource audit. Cold startup can exceed the MCP launch timeout while compilation continues; do not launch duplicate viewers.

Synthetic fixtures establish routing, not scene quality or performance. Four distinct visible shadows and a fifth competing light, wider device/driver coverage, expanded debug/preferences, and warmed packed-pair versus reusable-scratch comparisons remain P3 gates. GPU scopes are inclusive; do not sum them. No performance claim from short debug captures. Legacy color-byte accounting is not yet a complete VRAM budget.


### Startup integration failure and repair

The first live startup failed before login. Lit fog compiled its explicit source list without `PROJECTOR_SHADOW_CAPACITY`; standalone shader fixtures had supplied that define, so they did not expose the viewer configuration gap. The missing define is now supplied from the same backend capacity as the shared libraries.

The failure also exposed a shader-object lifetime bug: program unload deleted objects still recorded in the manager cache. Later compilation could reuse those GL IDs, attaching unrelated shader objects (duplicate `main`/output linker errors) or invalid IDs. GL-debug then deliberately halted on invalid attachment, producing the reported application-error dialog. The cache now owns its current shader handles; program unload only deletes uncached handles, cache replacement releases displaced handles, and full reload releases cached handles before clearing the maps. A production-unload native regression covers retained shared handles and uncached/reused/displaced handles.

[Sanitized startup errors](../../output/p3-capacity-startup-failure.log), [cache-lifetime regression](../../output/p3-capacity-cache-lifetime.log), [repair build](../../output/p3-capacity-repair-build.log). The initial binary is not accepted; repaired-build startup and live checks are pending. This is a concrete supporting-system repair under the architecture directive.


## Repaired build live results

Accepted Release SHA256: `072eb966b8d1031ba77303e5e385a12c289a9fde425a915c16d25b3a794aac33`. The earlier build/hash above records the failed first attempt. Repair compiled successfully; startup and shadow-enabled reload both completed with 273 programs. [Initial audit](../../output/lighting-p3-foundation-2026-10-17/capacity-resources.json) and [shadow-enabled audit](../../output/lighting-p3-foundation-2026-10-17/capacity-enabled-resources.json) pass.

Scene: existing Brianconnais skybox, unchanged camera across all enabled captures (exact pose in linked analysis), 3440×1369. GL-debug RTX 5090; fixed `Deterministic Midday 2` verified at both ends of every capture. PCSS enabled, cleanup 3, shadow resolution scale 1, local-light count 8. Explicit temporary shadow detail 2. Each row uses 120 warmup and 30 measured frames. Scope means below are debug smoke observations, not warmed performance comparisons; GPU scopes are inclusive and must not be summed.

| Requested budget | Committed slots | Valid projectors | Extra pair resolve mean ms | Raw capture |
|---|---:|---:|---:|---|
| 2 | 2 | 2 | absent | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T121254Z-profile-bfd65c47.json) |
| 4 | 4 | 4 | 0.973 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T121257Z-profile-51b17a57.json) |
| 8 | 8 | 5 | 1.743 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T121300Z-profile-b8642399.json) |
| 3 | 3 | 3 | 0.677 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T121303Z-profile-6d5ab131.json) |
| 0 | 0 | 0 | absent | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T121306Z-profile-10cf3503.json) |
| 2-return | 2 | 2 | absent | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T121308Z-profile-fd456888.json) |

All 180 enabled frames have zero receiver admission misses and identical slot records at end-of-render/end-of-views. Higher-pair work appears only above two. The scene supplies five projectors: the eight-slot allocation exercises five owners, not eight. Final receiver counts include 55 alpha receivers, seven fog admissions and seven opaque lights; standalone glTF count is zero. Auxiliary slot records remain unchanged, but these captures are not a dedicated probe-update stress run.

[Analysis and exact camera/settings restoration](../../output/lighting-p3-foundation-2026-10-17/capacity-analysis.json). All 155 settings and the full original camera match exactly; Shared Environment/no local override restored. Original shadow detail was zero, so six earlier captures are disabled-path smoke only, excluded from the enabled table. Shadow-enable compilation exceeded the 150-second MCP response timeout; the viewer completed 273/273 successfully before captures resumed. No GL errors, shader-link failures or watchdog markers were found in the repaired-session log scan.

Visual inspection of the two/eight budget room images shows no obvious corruption. It does not establish individually isolated four-shadow silhouettes or fifth-light handoff behavior. Captures are a short integration milestone, not a packed-pair performance acceptance. The viewer was closed through MCP after restoration.

- [Budget 2 screenshot](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T121254Z-capacity-enabled-2-c48bbfcd.png)
- [Budget 4 screenshot](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T121257Z-capacity-enabled-4-8fc139ab.png)
- [Budget 8 screenshot](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T121300Z-capacity-enabled-8-79b97ecb.png)
