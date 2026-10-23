# P1 opaque/ground-fog coverage and near-plane bounds — 2026-10-17

Status: implementation and nine targeted native/Python suites complete; Release and live validation complete. Lighting worktree only, uncommitted. Self-review; separate reviewer remains paused.

## Implementation and architecture

Generalized the existing alpha receiver-bound field/query and glTF visitor instead of creating a second geometry ownership system. All nonrigged volume batches now retain agent-space receiver bounds; rigged batches/body avatars use live animation bounds. The opaque diagnostic traversal follows enabled lit render passes, palettes and glTF variants and consumes the retained prepared main view synchronously. It copies bounds, not borrowed draw pointers. Terrain/tree face pools and missing/overflowed bounds remain explicitly unknown.

Each opaque light starts with known-empty evidence and contributes intersecting receivers individually. Merging all geometry into a single world AABB would invent empty-space receivers and maximum attenuation; the collector instead keeps the strongest actual contribution per light/path/confidence. Counts and invalidity survive aggregation. Storage is limited to 4096 opaque bounds, 2048 estimator queries/frame, 128 aggregate rows/frame and 4096 rows/capture. Omissions invalidate offline comparisons. Draw traversal/pair scanning is not yet a measured production selection cost.

Ground-fog bounds follow water floor, altitude plus six scale heights, camera far/range limit, start distance and positive density/intensity. The envelope is conservative: no density/noise/transmittance integration or inner start-distance hole. Invalid data stays unknown; finite empty support is explicitly zero. Near/far homogeneous clipping of all twelve box edges precedes perspective division, replacing forced full-screen coverage for near-plane intersections. Camera-inside boxes can still legitimately fill the viewport. Projector planes still only reject wholly outside boxes.

No change to default projected-area ranking, 1.25 resident retention, time-only fades, two-slot storage, source admission, or current owner/frame/resource validity. Benefit scoring remains diagnostic-only. Tight projector clipping, disjoint screen coverage, unknown-confidence policy, cost measurement and rendered-choice acceptance remain subsequent gates.

## Build and native validation

Release command: `cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2`.

[Final successful build log](../../output/lighting-coverage-2026-10-17/build-verified.log). Executable SHA256 `f78d5cc3ac42347920eadb7e45e0a4b298afe640d889ab5b4a6ba8bda81aca0c`.

[Recorded test output](../../output/lighting-coverage-2026-10-17/tests.log): benefit geometry (partial near-plane, camera-inside, empty/positive ground support, invalid inputs), actual opaque traversal (masks, avatar, unknown face pools and glTF), shared receiver bounds, receiver admission/glTF variants, capture aggregation/query limits, shadow validity/fades, hardware admission, alpha binding and offline comparison all pass. Alpha binding's recording adapter was stale against earlier admission/slot lookup APIs; it now supplies those external contracts, while the binding methods remain extracted production code.

An initial link was blocked by the running viewer. State was saved and the viewer quit gracefully through MCP, then rebuilt successfully. The receiver field rename preserves type/order/layout; no class-layout compile failure occurred.

## Live method

MCP-only launch with GL debug checks and remembered login. Midday verified before captures and in both ends of each capture. Exact camera/settings/artifact manifest: [capture plan](../../output/lighting-coverage-2026-10-17/capture-plan.json), [session log](../../output/lighting-coverage-2026-10-17/session.log), [original graphics](../../output/lighting-coverage-2026-10-17/original-settings.json).

Replayed the prior skybox, platform and westward 24-step camera path in Brianconnais. Warmup/measured frames: skybox 1200/60; caps 0/1/2/4096 each 60/30; hardware fallback 120/60; ground+volume fog 120/60; ground fog deliberately below the skybox 120/60; volume-only fog 120/60; platform 600/60; motion 120/120; west 120/60; returned skybox 120/60. Thirteen captures, 720 measured frames completed. MaxFPS temporarily 60. Ground-empty case temporarily uses altitude 20 and height 1, then restores both. Other variants restore their original values.

These are integration/scoring-evidence checks, not performance conclusions. The viewport changed from the previous 1008×699 session and user fog settings changed; another game may compete for resources. No direct old/new timing or aggregate-count improvement claim is justified. Native fixtures isolate the geometry correction; live captures test contracts in this loaded scene.

## Results

All 13 captures / 720 frames completed with fixed Midday at both ends and viewport 3440×1369. Zero incomplete comparisons, dropped evidence, admission misses/unknowns, main/probe mutations, ranking failures or invalid sampleable depth. All 1,274 adjacent same-owner fade recurrence checks pass. [Invariant results](../../output/lighting-coverage-2026-10-17/validation.json), [comparison](../../output/lighting-coverage-2026-10-17/comparison.json), [coverage summary](../../output/lighting-coverage-2026-10-17/coverage-summary.json).

| Capture | Frames | Peak differs | Luminance differs | Fallback changes peak | Raw artifact |
|---|---:|---:|---:|---:|---|
| skybox | 60 | 60 | 60 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005218Z-profile-79b10874.json) |
| cap0 | 30 | 0 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005222Z-profile-a3d50722.json) |
| cap1 | 30 | 30 | 30 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005224Z-profile-7413c3bf.json) |
| cap2 | 30 | 30 | 30 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005227Z-profile-26e1507b.json) |
| cap4096 | 30 | 30 | 30 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005229Z-profile-3959cb1d.json) |
| hardware | 60 | 60 | 60 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005233Z-profile-ba05f48d.json) |
| fog-ground | 60 | 60 | 60 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005236Z-profile-03c46f39.json) |
| fog-ground-empty | 60 | 60 | 60 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005240Z-profile-d6fa782c.json) |
| fog-volume-only | 60 | 60 | 60 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005244Z-profile-42322a95.json) |
| platform | 60 | 0 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005256Z-profile-53a916e5.json) |
| motion | 120 | 1 | 97 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005301Z-profile-6554fc44.json) |
| west | 60 | 0 | 60 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005305Z-profile-d5845a90.json) |
| skybox-return | 60 | 60 | 60 | 0 | [JSON](../../.logs/viewer-mcp/20261018T005309Z-profile-6889abed.json) |

Peak and luminance differ from baseline in 451/607 frames and from each other in 157 frames. Fallbacks affect neither the peak set nor completeness in this run. This is not proof of better visual selection, and changed viewport/settings preclude treating counts as a controlled improvement over the prior session.

Opaque: 2,504 positive known-bound rows; ground fog: 810 positive rows and 120 known-empty zero rows; 840 near-plane records have partial coverage, while 887 legitimately remain full-screen under the coarse-box estimate. Maximum estimator queries/frame: 797 of 2,048. No omissions. There are still 167 `opaque_unknown` records (60 platform, 107 motion) and 60 hardware fallback records; the unknown opaque cause is not distinguished by current serialization. They do not alter peak choices here and must not be generalized away. Receiver counts include the initial known-empty opaque seed, not just unique surfaces.

Skybox, platform and west screenshots were inspected: scene geometry/materials and projector footprints/shadows are present with no obvious broken rendering. This is a smoke check, not pixel-equivalent visual regression or alternative-score quality acceptance.
[skybox screenshot](../../.logs/viewer-mcp/20261018T005218Z-coverage-skybox-cca283ed.png).
[platform screenshot](../../.logs/viewer-mcp/20261018T005256Z-coverage-platform-08b0bbbd.png).
[west screenshot](../../.logs/viewer-mcp/20261018T005305Z-coverage-west-8a9025cc.png).

Restoration verified: all 152 graphics values equal pre-restart values; original Shared Environment restored without local override; pre-restart global camera position/FOV restored, direction/up within float tolerance, camera unlocked. Viewer remains logged in and connected. [Restored camera](../../output/lighting-coverage-2026-10-17/restored-camera.json), [settings](../../output/lighting-coverage-2026-10-17/final-settings.json), [environment](../../output/lighting-coverage-2026-10-17/final-environment.json).

Decision: coverage refinement accepted for diagnostics. Keep the existing default and proceed next with tighter beam intersection/shared clipping and bounded disjoint screen coverage, retaining explicit unknown policy. No capacity/storage/caching switchover in this checkpoint.

## Remaining limits

Coverage is coarse AABB support, not visible surface area or actual shadow contribution. Maximum aggregation undercounts disjoint surfaces; intersecting projector bounds remain loose. Terrain/tree unknown coverage is explicit. Dedicated standalone glTF and original Linden-tree live cases remain user-waived/unverified, not passed. No alternate-score rendered-choice acceptance or optimization benchmark was performed.
