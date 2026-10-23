# Lighting projector baseline — 2026-10-16

Status: **initial live baseline completed and independently reviewed for this scene/device; P0 remains in progress and uncommitted**. The existing two projector shadows add **0.544–0.713 ms** to the measured GPU frame interval versus sun-only mode. Shared PCSS adds **0.860–0.903 ms** versus the existing non-PCSS path. Both comparisons retain an approximately **8.475 ms frame interval**; this session establishes feature costs, not an FPS improvement or the cost of an additional projector.

The session contains **19 captures / 10,640 measured frames**, including three interleaved pairs per performance comparison, settled camera/disable/re-enable checks and a maximum-length transport check. No rendering source, shaders or build was changed. See the [current state](../../docs/LIGHTING-SHADOWS-CURRENT-STATE.md), [implementation plan](../../docs/LIGHTING-SHADOWS-IMPLEMENTATION-PLAN.md) and [independent review](../../docs/LIGHTING-SHADOWS-REVIEW-LOG.md).

## Build, scene and preserved state

- Worktree: `E:\BoxxyViewer-Lighting`, branch `codex/lighting`, baseline `db28461692d158f7dccdd87c2eb4f7e409a239b7` plus the uncommitted P0 foundation. Viewer: [Release 0.10.0.54546](../../build-vc170-64/newview/Release/secondlife-bin.exe). SHA-256: `20407a9c4bfa8d102256d3edc911b4a2927562d92477c81385fd297369194e5f`. All 19 captures agree. [Verification](../../output/lighting-baseline-2026-10-16/source-verification.json) checks all 19 non-document files in the [foundation source manifest](../../output/lighting-p0-2026-10-16/source-manifest.json) and the executable against that delivered build. No rebuild was needed.
- Device: NVIDIA RTX 5090, OpenGL 4.6.0 / NVIDIA 617.14, GLSL 4.60. This does not establish lower-capability device behavior.
- Scene: the user-prepared platform in Brianconnais, near 3,001 m altitude, with three distinguishable overlapping colored projectors, opaque receivers and an animated avatar. Content was not edited. [Original camera pose](../../.logs/viewer-mcp/20261016T144232Z-lighting-baseline-original-9dc815f6.camera.json) and [original shared-environment screenshot](../../.logs/viewer-mcp/20261016T144232Z-lighting-initial-scene-9ca4393e.png) preserve the exact local test location/view.
- Viewport: **3440 × 1369**; timed world-render buffers: **2580 × 987**. All capture start/end metadata agree. Screenshots are taken afterward at output dimensions; their temporary render-buffer metadata is not the timed buffer size.
- Environment: temporarily selected **Midday**, recorded as **Deterministic Midday 2**. Every capture has the same full sky and water metadata at start/end and across runs. Recorded sun rotation: `[0.1717330068, -0.4817489982, 0.2885420024, 0.8094249964]`. Shared Environment was restored after measurement; its day cycle continues normally.
- Controls: camera locked during measurements. The original position/FOV/viewport, effective graphics values and unlocked camera state were restored; forward/up differences are below 0.0000014 from normalization. The Shared Environment menu checkmark and final MCP sky metadata confirm environment restoration. Viewer remains running. [Restoration checks](../../output/lighting-baseline-2026-10-16/restoration-verification.json), [restored screenshot](../../.logs/viewer-mcp/20261016T145649Z-lighting-restored-shared-scene-f46eb1ec.png), [restored metadata](../../.logs/viewer-mcp/20261016T145649Z-lighting-restored-shared-scene-f46eb1ec.json).

The lighting worktree's own MCP server supplied all camera, settings, shader, screenshot and capture actions. Native UI was used only to select/restore the environment because this MCP does not expose an environment setter. [Original writable settings](../../output/lighting-baseline-2026-10-16/original-settings.json), [restored settings](../../output/lighting-baseline-2026-10-16/final-settings.json) and each raw capture's broader settings snapshot remain available locally. `RenderShadowDetail` first serializes as string `"2"` and later integer `2`; its effective value is unchanged.

| Relevant control | Baseline value |
| --- | --- |
| Shadows / scale / final cascade index | 2 (sun + projectors) / 1.0 / 3 |
| PCSS / quality / cleanup | enabled / 0 / 3.0 |
| Local-light cap / alpha projectors / alpha receiver selector | 4096 / enabled / enabled |
| SSS / enhanced hair / hair physics | enabled / enabled / disabled |
| Ground fog / volumetric fog | enabled / disabled |
| Reflection probe level / mirrors | 3 / disabled |
| VSync / MaxFPS / YieldTime / background yield | off / 0 / -1 / 0 |

These are saved live values, not proposed defaults. Enabling a feature does not establish that this scene exercises all its material paths. The comparison changes only `RenderShadowDetail` or `RenderPCSSEnabled`; all other captured effective settings match.

## Measurement method and boundaries

The viewer was already running in the loaded scene. An initial smoke used 300 warmup frames and 120 measured frames. Each performance run then used **300 warmup + 600 measured frames**, with a screenshot after completion. Order alternates within three pairs: enabled/control, control/enabled, enabled/control. The twelve performance runs total 7,200 measured frames; all 19 runs total 4,205 explicit warmup frames. Endpoint foreground state is true for every capture. Capture completion validates its guarded state, while full sky/camera/settings comparisons check metadata consistency.

This is an initial scene baseline with shorter 600-frame runs than the plan's 1,200-sample release protocol. It is useful for feature-cost attribution and behavioral checks; it does not close the longer release/performance gate. The animated avatar and live streaming were not frozen. Three paired run differences are descriptive repeat ranges, not confidence intervals. No pre-P0 executable comparison or capture-overhead comparison was performed.

**Timing boundary:** shadow event/candidate records, `end_of_render` snapshots and GPU capture scopes stop at pre-present `endFrame`. CPU scopes continue through post-present reflection updates. The smoke includes auxiliary directional CPU scopes without corresponding auxiliary event counts. Missing auxiliary events therefore do **not** prove absence of probe rendering or projector reuse. Broader auxiliary-event coverage remains P0-R7; CPU/GPU values with these different boundaries cannot be subtracted to infer waits. All GPU scopes are inclusive elapsed intervals and must not be added together or treated as isolated hardware utilization.

VSync and the viewer frame-cap controls are off, yet CPU frame means remain around 8.472 ms and frame intervals around 8.475 ms across the comparisons. The cause of that bottleneck/pacing was not measured. Do not infer an external limiter or convert the GPU deltas into an FPS gain.

## Projector-shadow feature cost

The full mode renders **two projector maps and four directional maps per measured main-view frame**. Sun-only mode renders four directional maps, zero projector maps and reports `projector_mode_disabled`; its owner state is empty. This compares the ordinary projector-shadow feature, including generation and receiver behavior. Celestial shadows remain enabled in both conditions.

| Pair / execution order | Enabled GPU mean (ms) | Control GPU mean (ms) | Difference (ms) |
| --- | ---: | ---: | ---: |
| 1: full → sun | 6.041 | 5.328 | **0.713** |
| 2: sun → full | 5.985 | 5.303 | **0.682** |
| 3: full → sun | 5.942 | 5.398 | **0.544** |

Across the three full runs, the two maps' combined `shadow.projector.raster` mean is **0.211–0.233 ms**, median **0.0808–0.0809 ms**, p95 **0.861–0.886 ms**. The long tail matters. The whole-feature delta is larger than the isolated named depth interval and includes receiver-side changes; it is not valid to assign the difference entirely to one pass.

Representative first-full CPU means are projector cull **0.0070 ms**, preparation **0.0206 ms**, submission **0.0815 ms**; ordinary `shadow.total` is **0.6044 ms** including directional work. Shared GPU `lighting.sun_pcss` is **0.6948 ms**, cleanup `lighting.shadow_filter` **0.1997 ms** in that run. These scopes describe existing boundaries, not independently additive costs. Full distributions are in the raw samples.

## Shared PCSS cost

Both conditions keep full shadow mode and **two actual projector renders per measured frame**, with the same selected light pair. PCSS changes shared directional/projector receiver filtering; the off path is the existing filtered alternative, not a hard-shadow reference. Cleanup stays at 3.0.

| Pair / execution order | Enabled GPU mean (ms) | Control GPU mean (ms) | Difference (ms) |
| --- | ---: | ---: | ---: |
| 1: on → off | 6.065 | 5.204 | **0.860** |
| 2: off → on | 6.066 | 5.163 | **0.903** |
| 3: on → off | 6.048 | 5.158 | **0.890** |

The repeatable GPU interval difference is **0.860–0.903 ms** for this shared feature and scene. It does not isolate projector-only PCSS or establish what an additional shadow map would cost.

## Ownership, lifecycle and memory observations

Three candidates are visited per ordinary full frame. Label A is UUID prefix `0a441a89`, B `b5b0c242`, and C `e1064f76`; complete identities remain in local raw captures. The settled main-view pair is A/B. B has the highest existing score (about 12.37 million), followed by A (11.61 million) and C (11.50 million) in the original view. All three can be marked nominated at their visit because later visits displace earlier nominations; that is not three final selected owners.

Two maps are **3440 × 3440** each, at a four-byte D24 planning estimate of **94,668,800 bytes / 90.28 MiB total**. This excludes directional, focused transmission, receiver and driver overhead. It supports an explicit texel budget before increasing count. It is not a measured GPU allocation footprint.

- Fixed-camera full runs retain the same two owner identities throughout. The first run has A/B physical ordering; clearing via sun-only mode allows later runs to fill B/A. A rank or physical slot is not a permanent light identity.
- A 6 m east camera move retains B/A. A 6 m west move selects C/A; returning restores B/A. The retained A stays in its physical slot. These are settled selection observations, not proof that the chosen score is optimal.
- All 300 samples at each moved pose already report fade 1. The time between the camera action and capture start missed the handoff interval despite one warmup frame. Fade duration, flicker and continuous-motion stability remain unmeasured.
- Mode 0 reports **zero allocated maps**, zero ordinary shadow renders and `generation_disabled` in all 120 samples, but retains **two owner IDs and fade 1**. Mode 2 resumes two projector renders per frame in all 300 samples. Ownership, allocation and validity must be separate in P1/P4. This observation is not a claim of visible stale shadows.
- Side-view captures render three directional maps and clear the fourth; they are different cameras and cannot be compared numerically with the baseline performance series.

Representative matched screenshots show the projector footprints remain in sun-only mode while the additional projected avatar shadows disappear. PCSS on/off retains those shadows with different filtering. Shadows-off and restored-mode screenshots show the expected removal/return. Avatar poses vary, so this is visual inspection, not pixel-identical parity or complete alpha/PBR/material verification.

## Shader resources and capture transport

Initial audit: **266 programs, zero errors, six retained explicit-binding warnings**, all freshly linked. Final audit after the mode/PCSS cycles: **266 programs, zero errors, the same six warnings**, with **265 restored from cached binaries**. This supplies actual cached-program sampler-restoration coverage for the current configuration. The earlier foundation's 273-program count came from different settings. Warning provenance is retained in the [foundation report](2026-10-16-lighting-p0-foundation.md#remaining-warnings-and-coverage); these exports do not validate textures/FBOs at every draw or untested feature/device permutations.

Initial [resource audit](../../.logs/viewer-mcp/20261016T144233Z-shader-resources-a0b525e4.json); final [resource audit](../../.logs/viewer-mcp/20261016T145050Z-shader-resources-86377c92.json).

Capture details cap at 4,096 events and 4,096 candidates across a run. Each 600-frame full capture drops 104 event details while retaining all aggregate counts and owner snapshots; its 1,800 candidate records fit. The 2,000-frame run returns **all 2,000 samples**, **4,000 projector renders**, **8,000 directional renders** and **6,000 candidate visits**. Event details are 4,096 retained + 9,904 dropped; candidate details 4,096 retained + 1,904 dropped. The local JSON is 14,216,689 bytes. Raw samples are assembled from identity-checked pages capped at 64 frames. Missing detailed entries after the cap must not be read as zero work.

The maximum-duration run validates real transport and settled state in this scene, alongside the prior synthetic worst-case payload tests. It is not a separate optimization result. The system still has `cache_enabled=false` and `validity_tracking=not_implemented`; every occupied ordinary projector map is refreshed during sampled full frames.

## Raw evidence

The following twelve runs each use 300 warmup / 600 measured frames. GPU `frame` and viewer frame interval have different boundaries as described above. Units are milliseconds.

| Capture | GPU frame mean / median / p95 (ms) | Frame interval mean / median / p95 (ms) | Raw samples | Visual evidence |
| --- | ---: | ---: | --- | --- |
| projectors-r1-full | 6.041 / 6.060 / 7.029 | 8.474 / 8.463 / 9.365 | [JSON](../../.logs/viewer-mcp/20261016T144512Z-profile-4c74afbb.json) | [PNG](../../.logs/viewer-mcp/20261016T144512Z-projectors-r1-full-82706c50.png), [metadata](../../.logs/viewer-mcp/20261016T144512Z-projectors-r1-full-82706c50.json) |
| projectors-r1-sun | 5.328 / 5.328 / 6.317 | 8.474 / 8.489 / 9.304 | [JSON](../../.logs/viewer-mcp/20261016T144544Z-profile-2083fbce.json) | [PNG](../../.logs/viewer-mcp/20261016T144544Z-projectors-r1-sun-561071e5.png), [metadata](../../.logs/viewer-mcp/20261016T144544Z-projectors-r1-sun-561071e5.json) |
| projectors-r2-sun | 5.303 / 5.286 / 6.315 | 8.474 / 8.487 / 9.244 | [JSON](../../.logs/viewer-mcp/20261016T144554Z-profile-545b2b5e.json) | [PNG](../../.logs/viewer-mcp/20261016T144554Z-projectors-r2-sun-a1617c71.png), [metadata](../../.logs/viewer-mcp/20261016T144554Z-projectors-r2-sun-a1617c71.json) |
| projectors-r2-full | 5.985 / 5.985 / 7.009 | 8.475 / 8.468 / 9.229 | [JSON](../../.logs/viewer-mcp/20261016T144604Z-profile-6c22a0b3.json) | [PNG](../../.logs/viewer-mcp/20261016T144604Z-projectors-r2-full-b63e8532.png), [metadata](../../.logs/viewer-mcp/20261016T144604Z-projectors-r2-full-b63e8532.json) |
| projectors-r3-full | 5.942 / 5.975 / 6.903 | 8.474 / 8.492 / 9.276 | [JSON](../../.logs/viewer-mcp/20261016T144614Z-profile-418eeb34.json) | [PNG](../../.logs/viewer-mcp/20261016T144614Z-projectors-r3-full-08adc3c9.png), [metadata](../../.logs/viewer-mcp/20261016T144614Z-projectors-r3-full-08adc3c9.json) |
| projectors-r3-sun | 5.398 / 5.397 / 6.391 | 8.473 / 8.492 / 9.260 | [JSON](../../.logs/viewer-mcp/20261016T144624Z-profile-143e3626.json) | [PNG](../../.logs/viewer-mcp/20261016T144624Z-projectors-r3-sun-bfbd2039.png), [metadata](../../.logs/viewer-mcp/20261016T144624Z-projectors-r3-sun-bfbd2039.json) |
| pcss-r1-on | 6.065 / 6.011 / 7.082 | 8.475 / 8.482 / 9.217 | [JSON](../../.logs/viewer-mcp/20261016T144710Z-profile-f33e2ed8.json) | [PNG](../../.logs/viewer-mcp/20261016T144710Z-pcss-r1-on-e1cf4f2b.png), [metadata](../../.logs/viewer-mcp/20261016T144710Z-pcss-r1-on-e1cf4f2b.json) |
| pcss-r1-off | 5.204 / 5.186 / 6.216 | 8.475 / 8.486 / 9.268 | [JSON](../../.logs/viewer-mcp/20261016T144720Z-profile-757018da.json) | [PNG](../../.logs/viewer-mcp/20261016T144720Z-pcss-r1-off-c3dc95bb.png), [metadata](../../.logs/viewer-mcp/20261016T144720Z-pcss-r1-off-c3dc95bb.json) |
| pcss-r2-off | 5.163 / 5.147 / 6.142 | 8.475 / 8.475 / 9.322 | [JSON](../../.logs/viewer-mcp/20261016T144730Z-profile-66cf17ed.json) | [PNG](../../.logs/viewer-mcp/20261016T144730Z-pcss-r2-off-f374a152.png), [metadata](../../.logs/viewer-mcp/20261016T144730Z-pcss-r2-off-f374a152.json) |
| pcss-r2-on | 6.066 / 6.065 / 7.033 | 8.474 / 8.479 / 9.270 | [JSON](../../.logs/viewer-mcp/20261016T144740Z-profile-de959a4c.json) | [PNG](../../.logs/viewer-mcp/20261016T144740Z-pcss-r2-on-8790df76.png), [metadata](../../.logs/viewer-mcp/20261016T144740Z-pcss-r2-on-8790df76.json) |
| pcss-r3-on | 6.048 / 6.021 / 7.097 | 8.475 / 8.495 / 9.295 | [JSON](../../.logs/viewer-mcp/20261016T144750Z-profile-ef0ae2ec.json) | [PNG](../../.logs/viewer-mcp/20261016T144750Z-pcss-r3-on-ff122330.png), [metadata](../../.logs/viewer-mcp/20261016T144750Z-pcss-r3-on-ff122330.json) |
| pcss-r3-off | 5.158 / 5.159 / 6.106 | 8.475 / 8.479 / 9.241 | [JSON](../../.logs/viewer-mcp/20261016T144800Z-profile-50407f03.json) | [PNG](../../.logs/viewer-mcp/20261016T144800Z-pcss-r3-off-d8744f1e.png), [metadata](../../.logs/viewer-mcp/20261016T144800Z-pcss-r3-off-d8744f1e.json) |

Functional and transport checks are separate from the paired performance comparisons:

| Check | Warmup / measured frames | Result | Raw samples | Visual evidence |
| --- | ---: | --- | --- | --- |
| smoke-midday | 300 / 120 | Initial Midday/diagnostic verification | [JSON](../../.logs/viewer-mcp/20261016T144343Z-profile-d31ad9c5.json) | — |
| camera-east | 1 / 300 | Baseline pair retained | [JSON](../../.logs/viewer-mcp/20261016T144913Z-profile-421e11ab.json) | [PNG](../../.logs/viewer-mcp/20261016T144913Z-lighting-camera-east-6516f65a.png), [metadata](../../.logs/viewer-mcp/20261016T144913Z-lighting-camera-east-6516f65a.json) |
| camera-west | 1 / 300 | Third candidate replaces one owner | [JSON](../../.logs/viewer-mcp/20261016T145015Z-profile-0ce9db26.json) | [PNG](../../.logs/viewer-mcp/20261016T145015Z-lighting-camera-west-70a9924d.png), [metadata](../../.logs/viewer-mcp/20261016T145015Z-lighting-camera-west-70a9924d.json) |
| camera-return | 1 / 300 | Baseline pair restored | [JSON](../../.logs/viewer-mcp/20261016T145019Z-profile-3ef3885b.json) | — |
| transition-off | 1 / 120 | No allocated maps; owner IDs retained | [JSON](../../.logs/viewer-mcp/20261016T145021Z-profile-587cb2e3.json) | [PNG](../../.logs/viewer-mcp/20261016T145021Z-lighting-shadows-off-48911f5f.png), [metadata](../../.logs/viewer-mcp/20261016T145021Z-lighting-shadows-off-48911f5f.json) |
| transition-on | 1 / 300 | Two maps render again | [JSON](../../.logs/viewer-mcp/20261016T145026Z-profile-e04c773f.json) | [PNG](../../.logs/viewer-mcp/20261016T145026Z-lighting-shadows-restored-595c67e1.png), [metadata](../../.logs/viewer-mcp/20261016T145026Z-lighting-shadows-restored-595c67e1.json) |
| capacity-2000 | 300 / 2000 | All 2,000 samples returned; caps/counts verified | [JSON](../../.logs/viewer-mcp/20261016T145049Z-profile-3d4299db.json) | [PNG](../../.logs/viewer-mcp/20261016T145049Z-lighting-capture-2000-a175cf15.png), [metadata](../../.logs/viewer-mcp/20261016T145049Z-lighting-capture-2000-a175cf15.json) |

The smoke's [Midday setup screenshot](../../.logs/viewer-mcp/20261016T144338Z-lighting-midday-scene-8e10fbff.png) precedes that capture. All raw artifacts, screenshots and saved poses are local ignored files; keep them with this worktree when reproducing results. [Derived per-run analysis](../../output/lighting-baseline-2026-10-16/capture-analysis.json) preserves settings/metadata equality, counts, owner sets, truncation and timing summaries. The [session folder](../../output/lighting-baseline-2026-10-16) includes the exact action plans and MCP run logs.

## Consequences for the implementation plan

1. Retain this three-candidate baseline for two-slot P1 comparisons. Collect transitions inside a continuous capture before accepting changes to fades/hysteresis. Add bright-small/dim-large and four-plus-projector scenes before judging the new score or expanded count.
2. Make eligibility, owner identity, resource generation and sampleable validity explicit. The mode-0 observation supplies a concrete regression for release/re-enable semantics; do not carry owner state into a cache-validity shortcut.
3. Keep generation, receiver filtering and resident bytes as separate budget measurements. Two present maps already consume a 90.28 MiB planning budget at this output width; multiplying the count and hoping caching offsets it is not a design.
4. Correct/extend P0 auxiliary-event coverage before using those counters to validate probe ownership or reuse. Preserve clear timing boundaries and quantify capture overhead before small-regression claims.
5. Keep P0 open for draw-time resource checks, longer release-protocol runs, targeted material/alpha/direct-glTF/fog/focused-map tests, active hair deformation, mirrors/probes/preview/large screenshots, sampled handoffs, light movement/edit/removal/type changes, tags, local-lights-zero, empty directional receivers, teleport/origin/resource-failure paths, physical lower-capability GPUs and macOS compilation. No new content was authored during this session.

This closes the first prepared-scene measurement task. It does not implement a variable count, caching or new selection policy, and it does not establish the full P0 acceptance matrix.
