# P3 closeout — 2026-10-18

Status: P3 scoped implementation complete, uncommitted. Preferences UI interaction/persistence and additional GPU/driver checks remain release follow-ups by explicit user agreement.

## Routing experiment

A temporary live Release implementation compares the existing packed-pair path with reusable per-light scratch for slots above the shared base pair. It reuses the production resolve/filter shaders, retains PCSS cleanup and restores lighting MRT draw buffers after nested render-target flush. Main-view debug and auxiliary views retain the packed reference. Focused production scheduling/routing tests and a 266-program live audit pass. Source patch and test fixtures are retained under `output/lighting-p3-foundation-2026-10-17/scratch-experiment*`; the experimental mode is removed from final source.

Experimental executable SHA256 `d0d3c3d7cfafabee69c620636faa3d5e2162750a93b3aa9a1c45958430286d3f`. Fixed Midday, 3440x1369 viewport, 2580x987 internal rendering, RTX 5090, PCSS quality 0/cleanup 3. Three alternating captures per mode per budget, each 360 warmup and 600 measured frames; diagnostic records disabled for timing. The first four-budget capture changes owners during warmup; all end-owner sets match within each budget. The high-budget view initially contains seven active sources, not eight. A scout subsequently finds eight occupied slots at 200/240-degree room angles. The user then supplied a clearer seven-caster platform; the final repeated visual/cost comparison uses that scene and explicitly reports seven active lights at budget eight. Prior acceptance already populated all eight slots; no eight-active-light timing result is claimed. See [raw-linked analysis](../../output/lighting-p3-foundation-2026-10-17/scratch-cost-analysis.json).

| Budget / actual lights | Packed GPU frame ms | Scratch GPU frame ms | Packed extra resolve ms | Scratch extra resolve ms |
|---|---:|---:|---:|---:|
| 4 / 4 | 12.238 | 12.813 | 0.873 | 1.215 |
| 8 / 7 | 15.387 | 16.570 | 2.669 | 3.771 |

Scopes are inclusive and cannot be added. The two implementations' inspected smoke images agree visually; they are not bitwise image comparisons. Concurrent gaming makes absolute timing unsuitable for a portable performance claim. This experiment tests a straightforward full-screen per-light schedule; it does not prove every scissored/clustered design slower.

Packed pairs remain the chosen P3 implementation. Reusable scratch adds resolve/filter and shader rebind work; at four lights it needs two persistent extra RGBA16F images instead of one, because the already-populated lighting target cannot be used as scratch. At eight it saves one image versus three extra packed outputs. At the recorded internal resolution, each image is 20,371,680 bytes (~19.4 MiB). That tradeoff does not justify the measured extra work or maintaining another mode here. P4 should address depth resolution/update budgets independently.

## Individual diagnostic attribution

The existing PCSS debug selector is extended with eight individual slot choices, preserving the four original pair selections and default behavior. Individual mode excludes the directional and other projector channels while preserving fade, unavailable-source neutralization and the geometry/background mask. It uses the same ready filtered visibility as actual opaque lighting. This is a reusable diagnostic, not an alternative lighting path. Sixteen production shader GPU cases pass, including independent channel selection and inactive-slot fallback. Final live attribution and Release validation pass (details below).

## Clear platform comparison

The user positioned the avatar and camera at the 3000 m test platform: global camera `[289293.04151153564, 278768.91569519043, 3008.73046875]`, nearly vertical downward view, unchanged 3440x1369 viewport. Teleport reset the local environment; the first timing attempt was cancelled and excluded. Fixed Midday was reapplied and verified in all accepted captures. Two alternating repeats per mode/budget, 360 warmup + 600 measured frames: 4,800 accepted samples. Seven active projector maps at budget eight. [Raw-linked platform analysis](../../output/lighting-p3-foundation-2026-10-17/scratch-platform-analysis.json).

| Budget / active lights | Packed frame ms | Scratch frame ms | Packed extra resolve ms | Scratch extra resolve ms |
|---|---:|---:|---:|---:|
| 4 / 4 | 7.455 | 7.726 | 0.561 | 0.962 |
| 8 / 7 | 9.294 | 9.537 | 1.724 | 2.203 |

The two scenes total 12,000 accepted comparison samples. Results support retaining packed pairs for P3; they do not prove a universal performance ordering. Both platform screenshots preserve the separate colored projector shadows and cube/avatar occlusion. [Packed](../../.logs/viewer-mcp/20261018T143041Z-scratch-fixed-platform-8-0-0-image-a54435d6.png), [scratch](../../.logs/viewer-mcp/20261018T143052Z-scratch-fixed-platform-8-0-1-image-b891cb8b.png).

## Final Release acceptance and restoration

Final executable: `E:/BoxxyViewer-Lighting/build-vc170-64/newview/Release/secondlife-bin.exe`, SHA256 `454ab87b8bfee6ec710a40d8b61f7d9fe6b2e6d06a49205c8762e5f04cd2ba6a`. [Build log](../../output/p3-close-build.log). Experimental scratch code/settings are absent from final source; the patch remains archived for reproducibility.

At the user-supplied camera, normal budgets four/eight captured 180 measured frames each after 360 warmup; eight individual diagnostics captured 30 each after 120 warmup. Fixed Midday and matching viewport verified. All 600 detailed frames pass unique owners within capacity, zero receiver-admission misses, matching depth owner/frame/resource generation, bounded/time-based fades and unchanged auxiliary-view slots. Four and seven slots respectively are occupied. Seven individual images show distinct cube-shadow positions/directions; slot eight is neutral white on geometry. Normal combined output agrees with those distinct shadows. These short final runs establish integration/attribution, not performance. [Reproducible analysis](../../output/lighting-p3-foundation-2026-10-17/analyze_closeout.py), [results and raw capture links](../../output/lighting-p3-foundation-2026-10-17/close-final-analysis.json).

The final 266-program resource audit passes with no errors; mapper advisories for explicitly assigned utility samplers remain in the raw audit. Sixteen diagnostic GPU cases and native routing, scheduling and source eligibility/removal/type regression checks pass. No server objects were edited. Prior acceptance retains full eight-slot coverage and measured competing-owner handoffs; this final platform contains seven active projectors.

All 156 final graphics values match the saved user state (excluding the removed experimental scratch key), camera position/FOV/orientation restored and lock released, Shared Environment restored with no local override or pending restore. The viewer remains running. Shared sky evolves with region time and is not byte-identical to the earlier snapshot.

## Release follow-ups and scope

- Preferences UI interaction/layout, Cancel/Default and saved-budget restart roundtrip; configuration bindings were checked, but MCP cannot operate the UI.
- Another GPU/driver and broader content/device coverage. Concurrent gaming limits portable timing conclusions; no claim that all historical PCSS failures are solved.
- Source deletion/type behavior has production-native coverage, not a live destructive object-edit test. Standalone glTF/tree acceptance follows the earlier user visual acceptance and production routing tests; this platform does not independently re-exercise every content class.

Reviewer remains paused; this is implementation-agent self-review. P4 automatic resolution/caching is not implemented. Next is P4a independent projector resolution and memory accounting.
