# P3 preferences and projector-pair diagnostics — 2026-10-18

Status: uncommitted; final Release, focused native/GPU checks and MCP diagnostic smoke pass. P3 remains in progress.

## Implementation and scope

Saved maximum-projector shadow budget on the Shadows page, 0–8/default two. The backend still determines the effective ceiling (legacy two). Existing control hierarchy handles Apply/Cancel and graphics presets; category/global defaults include the new controls. Budget changes reuse the existing transactional resize callback.

PCSS diagnostics select the sun/moon plus first projector pair, or pairs 3–4, 5–6, 7–8. Pair selection is session-only and MCP-allowlisted 0–3. Opaque lighting and diagnostics share target readiness checks; missing/incomplete/unready pairs return neutral visibility, and valid owners supply each channel's fade. No additional debug render targets or shader permutations were introduced.

## Focused milestone checks

- [Shared routing regression](../../output/p3-controls-routing.log): production getter and binding, capacities 0–8, missing/incomplete/unready sources and arbitrary transitions pass.
- [Diagnostic GPU test](../../output/p3-controls-debug.log): twelve production shader cases pass (sun, each channel, fade, AO exclusion, background, neutral).
- XUI/settings check: saved budget/default two, nonpersistent debug pair, unique bound controls, dropdown 0–3 and panel bounds pass.
- Source audit: recursive preference save/cancel and preset control enumeration include the new controls. No new persistence mechanism.
- [Initial Release build](../../output/p3-controls-build.log) passes; [final build](../../output/p3-controls-final-build.log) includes the hardware-availability correction.

## Live protocol and limits

Use MCP only, fixed Midday, original camera and viewport; temporarily enable projector shadows and PCSS debug with an eight-slot budget. Capture each pair and a budget-shrink fallback, then restore all settings/environment. These are short smoke checks, not performance measurements. GPU scopes are inclusive.

Actual mouse/keyboard Apply/Cancel/default/preset interaction and visual preferences layout inspection are not exercised: available viewer MCP has no preferences UI automation. XML bounds/bindings and existing lifecycle code are checked. Distinct-shadow/handoff scene acceptance, packed-pair versus scratch comparisons and broader hardware remain separate P3 gates.


## Live milestone results

Release executable SHA256 `82215308aab747cf13bad05a3cf1fd225048bde881f1e833cbb7940bb5fbe66a`; built in the lighting worktree with `/m:2`. Startup and settings reload completed 273/273 programs. RTX 5090, GL-debug, existing Brianconnais skybox, unchanged camera, 3440×1369. Fixed `Deterministic Midday 2` verified at both ends of every capture. PCSS enabled, shadow detail 2, cleanup 3, resolution scale 1. Each capture uses 60 warmup and 10 measured frames. No optimization conclusions.

| Case | Budget | Pair | Valid projectors | Raw capture | Image |
|---|---:|---:|---:|---|---|
| pair0 | 8 | 0 | 5 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T122441Z-profile-2366e182.json) | [PNG](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T122441Z-controls-pair0-b97808b2.png) |
| pair1 | 8 | 1 | 5 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T122442Z-profile-d5dd0704.json) | [PNG](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T122442Z-controls-pair1-6cd5ff4a.png) |
| pair2 | 8 | 2 | 5 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T122444Z-profile-d1b8f49c.json) | [PNG](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T122444Z-controls-pair2-de34cc24.png) |
| pair3 | 8 | 3 | 5 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T122446Z-profile-3cc32c01.json) | [PNG](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T122446Z-controls-pair3-e533e92f.png) |
| shrink | 2 | 1 | 2 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T122447Z-profile-fbc4d9af.json) | [PNG](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T122447Z-controls-shrink-19b5ae48.png) |
| zero | 0 | 0 | 0 | [JSON](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T122449Z-profile-80511461.json) | [PNG](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T122449Z-controls-zero-de657449.png) |

The scene supplies five valid projectors at budget eight. Visual inspection confirms distinct patterns in pairs 3–4 and 5–6, and neutral geometry after shrinking to budget two while inspecting pair 3–4. Pair 7–8 has no owners in this scene; native fixtures cover all four source pairs. No admission misses; slot records remain identical after views. No GL/link/watchdog error markers in the repaired-session scan.

All 156 settings, the exact original camera and Shared Environment/no local override were restored. Viewer quit via MCP and process exit verified. [Analysis and exact camera](../../output/lighting-p3-foundation-2026-10-17/controls-analysis.json). No desktop input used. Preferences UI interaction/layout and actual disk persistence after a user UI edit remain untested; XUI controls and persistence configuration were verified. No broad unrelated rendering suite was repeated.
