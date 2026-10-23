# P4a projector resolution and memory budget — 2026-10-18

Status: first P4a equal-resolution budget milestone validated, uncommitted. P4a broader quality/default decisions remain open.

## Scope

Independent equal-resolution bank only; session controls default to the existing viewport/sun-scale mode. No caching, mixed per-light tiers or automatic shipping-default change. Production allocation tests cover budget/neutral bytes, peak replacement storage, low-budget count reduction, independent viewport sizing, legacy/array failures and disabled paths. Production lifecycle tests also pass. Tests use extracted production allocation code and the production budget helper.

The user reports an approximately 40 FPS reduction in their skybox; this is context, not a controlled measurement. Earlier P3 platform maps were 3440 square at eight allocated layers, 378,675,200 bytes (~361 MiB) before neutral fallback images. Resolution reductions deliberately change quality; they must not be presented as identical-output optimization. P4a does not reduce screen-space visibility/filter or receiver-evaluation cost.

## Planned live checks

Use saved current camera, fixed Midday, matching viewport and original settings. Compare reference and independent mode at identical 3440 resolution with sufficient budget, then quality tiers and tight budget/count transitions. Verify owner/content/frame validity, actual dimensions, total and transition bytes. Restore original settings, camera and environment. Record raw links, build identity and limits after completion.

## Initial live measurement and discovered resize issue

Initial Release SHA256 `c007b96cc8b3bbf128df6637fdc92c6602dc334ff4f027f0e3efd440bfe06b60`. Seven checks (840 detailed frames, 240 warmup/120 measured each) verify count/size/budget and frame/content identity. Three alternating captures per resolution, each 360 warmup + 600 measured frames, give 3,600 timing samples. Fixed Midday, RTX 5090, 3440x1369 viewport; seven occupied maps at budget eight. Original current camera is saved in `output/lighting-p3-foundation-2026-10-17/p4a-original-camera.json`. [Analysis and raw links](../../output/lighting-p3-foundation-2026-10-17/p4a-analysis.json).

| Mode | Projector depth including neutral fallback | GPU frame mean ms | Projector raster mean ms | Lighting mean ms |
|---|---:|---:|---:|---:|
| Reference 3440 | 378,675,212 bytes | 11.740 | 0.509 | 7.786 |
| Independent 1024 | 33,554,444 bytes | 11.644 | 0.519 | 7.525 |

GPU frame p95 ranges across repeats: reference 15.764–16.357 ms, independent 15.813–16.033 ms. Scopes are inclusive; do not add them. Another game was running; the small overall difference and high variability do not establish an FPS improvement. Lower resolution is a deliberate quality tradeoff. This sparse platform does not represent a dense skybox's caster workload. The measured memory reduction is about 91%, but screen-space filtering and receiver work remain. No claim that the reported 40 FPS loss is fixed.

An additional individual-slot screenshot exposed a correctness issue: a request for an unchanged large bank could release it to fit old+replacement storage, retiring owners during snapshot rendering. The first large-bank isolated image is neutral and fails attribution; it is not accepted as quality parity. The repair recognizes matching dimensions/layer count and preserves that storage and ownership. New native array/legacy cases exercise this exact failure, including a budget unable to hold two copies. Final Release/live rerun passes below. The initial timing captures did not take screenshots within measured frames; they retain their original-build identity and are not represented as final-build measurements.

## Final repaired build and acceptance

Release executable: `E:/BoxxyViewer-Lighting/build-vc170-64/newview/Release/secondlife-bin.exe`, SHA256 `d1e2d890475bc59f9cecca328f225d2fa000b09d583ebc3a63c4debc94f5fc87`. [Build log](../../output/p4a-repair-build.log), [native allocation test](../../output/p4a-storage-test.log). Production eligibility/lifecycle test and settings defaults/callback/MCP checks also passed.

Final driver NVIDIA 617.14, RTX 5090, 3440x1369 viewport / 2580x987 internal, PCSS enabled quality 0 / cleanup 3, verified fixed Midday. Seven 240-warmup/120-measured budget checks plus three 180-warmup/60-measured isolated checks and four settled-scene 240-warmup/60-measured parity checks total **1,260 detailed final-build frames**. An early startup reference image had not yet streamed all visible geometry, so the later settled reference/independent normal and isolated images are used for parity assessment. Visually consistent at identical 3440 resolution; no bitwise assertion. The same slot owner produces the expected shadow at 3440 and 1024, with lower-resolution edge-detail changes; changing sun scale to 0.5 leaves projector dimensions at 1024. No owner duplication, receiver-admission miss, stale owner/frame/resource generation or auxiliary slot mutation in the captured frames. Every independent-mode allocation and recorded transition estimate fits its allowance. The 1 MiB case retains three 256 maps; zero releases the bank and recovery restores eight layers/seven occupied sources. Final audit: 266 programs, passed with no errors (existing explicit utility-sampler advisories retained).

[Final analysis and raw capture/image links](../../output/lighting-p3-foundation-2026-10-17/p4a-final-analysis.json), [reproducible checker](../../output/lighting-p3-foundation-2026-10-17/analyze_p4a_final.py). Cost rows in that analysis remain explicitly from the initial build; only the validation rows are final-build captures. CPU submission p95 across initial timing repeats: reference 6.167–6.178 ms, 1024 mode 6.153–6.258 ms. No additional timing rerun after the targeted resize repair, which changes allocation requests rather than steady-state rasterization.

All 156 original settings match; both added experimental controls are back to defaults (0 / 64), camera restored/unlocked, Shared Environment restored with no local override or restore pending. Viewer left running. No desktop input used.

## Remaining P4a work / limitations

This milestone completes the opt-in equal-bank foundation, not the full P4 roadmap. Evaluate dense scenes and thin/alpha/animated caster quality before choosing default tiers or persistent preferences. Existing legacy allocation behavior has native coverage; this live run uses the array backend on one GPU. The format-based memory accounting uses four bytes per depth texel and includes fallback/transition depth; it is not a physical-VRAM measurement and excludes sun/focused maps and screen-space visibility. Tight-budget replacement may reset ownership/fades when old storage must be released. Per-light quality assignment, mixed banks, stable quality migrations and all caching remain unimplemented. Existing settings remain the shipping/reference behavior. Reviewer paused; self-review only.
