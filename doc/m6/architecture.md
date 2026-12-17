# M6 avatar architecture and implementation gates

Date: 2026-11-04  
Status: design approved; implementation started. See [implementation progress](implementation.md). Live avatar rendering and performance acceptance remain open.

Build correct SL avatars around parallel CPU evaluation, persistent GPU geometry and bounded asset streaming. The target is lower whole-frame cost with the same visible outfit, animation cadence and quality. More occupied cores, a smaller main-thread timer or a high synthetic FPS value are not acceptance evidence by themselves.

The user requested this design before implementation. Cross-viewer benchmark comparisons remain deferred by the user's M5 instruction. Internal correctness, scheduling, resource-lifetime and scaling checks remain part of M6. Functional acceptance and comparative performance acceptance must be reported separately.

## Evidence that shapes the design

### M6 closeout scope (2026-11-06)

The user included the previously deferred authored constraints, ground contact, head/look aiming and self HUD support in this closeout. Hand/IK results and look-at targets remain local: Prism must not transmit look-at effects or solved bone transforms. Incoming look-at effects from other viewers may drive local presentation; an option to display their targets must default to off. This does not change the existing simulator locomotion protocol.

Authored constraints use a bounded independent FABRIK solver and immutable simulator support-plane metadata. Missing or distant contact leaves a ground constraint pending rather than inventing a floor. Ground anchors persist in region coordinates for the active motion cycle: taken afresh each frame until the constraint's ease-in ends and held from then, and let go of while out of the chain's reach (the hold halves every 0.1 s and returns over 0.3 s), both as the reference viewer's `LLKeyframeMotion::applyConstraint`. Ground that moves from under a planted foot (a lift's floor) is therefore not stretched for. All constraints run before skin palettes and conservative bounds are published.

| Observation | Consequence |
| --- | --- |
| Prism's existing `avatar.h`/`avatar.cpp` experiment uses 32 joints, two bindings, at most four sections and generated sinusoidal motion. It is not connected to live avatars. | Reuse the test oracle, generation checks, worker experiment and skinning comparison. Replace the fixed content model with validated, variable-sized SL data. |
| In M1, 64 varied synthetic avatars took about 0.077 ms serial versus 0.032 ms with four workers. Serial was better for small populations; eight workers did not clearly improve on four. | Select execution width and batching from useful work and contention, not avatar count or logical CPU count alone. These tiny rigs do not establish a real-outfit crossover. |
| M1's small GPU fixtures favored vertex skinning in both color-only and depth-plus-color GPU scopes. The presentation follow-up found no consistent whole-frame winner. | Start the live path with vertex skinning. Keep compute skinning as a measured alternative, with real geometry and memory costs, before deciding where to enable it. |
| The inspected Boxxy reference already has shader skinning and per-avatar, per-skin palette caching. CPU rigged-volume deformation also exists for separate consumers. | Do not claim that introducing GPU skinning or any palette cache alone improves on LL. Avoid unnecessary CPU deformation, repeated preparation and per-face submission; measure the actual reference path before comparative claims. |
| Prism's mesh decoder rejects skin blocks and weights; the world excludes avatar descendants, and the object State byte is discarded. | M6 needs protocol and content integration as well as a shader. Turning on attachment drawing with ordinary parent transforms would be incorrect. |
| Baked appearance images have a dedicated appearance-service source; BoM identifiers select an avatar's baked slots. | Add typed source identity to the existing streamer. Do not send every baked-slot identifier through ordinary texture CDN lookup. |

M1 evidence: [CPU/GPU replay](../performance/2026-11-03-m1-replay.md), [presentation follow-up](../performance/2026-11-03-m1-presentation.md). Current implementation references and source identities are recorded below.

Kirsten's claim is verified in its SVN r4310 source: ordinary avatars' `updateCharacter()` can run in chunks on `DXPool`, gated by a setting, pool availability and population. Preamble/rest remain serial; self/control avatars are excluded. The caller joins workers and applies deferred pipeline, audio and motion actions. The source uses a configurable pool width, with a fallback of three in the inspected lookup; this is not proof of the effective setting in any user's installation. Its release notes also report the parallelization. This verifies a specific CPU update stage, not independent parallel execution of the entire avatar renderer or a measured speedup for Prism. [Pinned dispatch source](https://svn.code.sf.net/p/kirstensviewers/code/!svn/rvr/4310/S24/indra/newview/llviewerobjectlist.cpp), [project release notes](https://sourceforge.net/projects/kirstensviewers/files/).

## Decisions

1. **One owner per mutable state.** The world owner retains lifecycle, appearance, outfit membership and animation commands. The frame coordinator owns evaluation state, pose jobs and render publication. They exchange immutable snapshots; pose workers produce exclusively owned results and never walk or mutate live scene objects.
2. **A bounded persistent pool for latency-sensitive avatar CPU work.** Evolve the existing avatar pool, rather than creating threads per avatar, per mesh or per frame. Keep frame jobs separate from blocking fetch and long decode tasks. Coordinate CPU concurrency with the existing asset and geometry pools; do not replace the hardened streaming service with a new job framework.
3. **One pose evaluation per avatar update.** Body, clothing, hair and rigid attachments consume that pose. Build one palette per distinct skin binding; identical content may share static resources, but different inverse binds or joint overrides must not share incompatible palettes.
4. **Persistent geometry and dirty updates.** Mesh/weight/index data stay resident. Pose updates upload palettes and changed instance records, not all clothing vertices. Material, texture, appearance, shape and LOD changes have separate invalidation paths.
5. **GPU deformation, no routine CPU vertex skinning.** CPU bounds use conservative influence bounds. Exact CPU deformation is an explicit oracle or requested picking consumer, not an automatic second copy of rendering work.
6. **Extend both existing renderer paths.** Direct drawing provides a correctness comparison; indexed indirect is the intended efficient opaque/masked path. Use the same material shading and lighting. Do not create a separate avatar renderer with duplicate texture/material ownership.
7. **Preserve authored transparency.** Blend faces join the scene's global transparent ordering. Hair and clothing cannot be silently converted to masks, culled behind opaque-looking layers or reordered merely to batch more draws.
8. **Same-frame full-quality reference mode.** Required visible poses use the declared target time. Dispatch early, overlap independent work and finish required jobs before submission. Do not hide worker overruns by silently rendering arbitrarily old poses or growing the frame queue.
9. **Quality policies are explicit.** Animation rate, mesh LOD, texture demand and impostors are separate controls with counters. Establish gains at fixed quality before reporting gains from reduced work.
10. **No speculative GPU queue or command-thread expansion.** Begin with compute, when selected, on the existing graphics queue. Parallel command recording or async compute is admitted only if profiling demonstrates a remaining bottleneck and the whole-frame result improves.

High polygon counts, many material sections and large textures stress different parts of the system. CPU animation cost primarily follows tracks, joints, constraints, bindings and preparation; vertex count directly affects GPU deformation and can become CPU cost when CPU mesh deformation is requested. Texture size also affects transfer, decoding, memory and sampling. Record these separately instead of treating an avatar's triangle count as a complete cost estimate.

## Frame flow and ownership

```mermaid
flowchart LR
    E[Ordered session events] --> W[World and avatar state]
    A[Existing asset streamer] --> W
    W --> S[Immutable frame inputs]
    S --> J[Parallel pose and attachment jobs]
    S --> U[Independent scenery preparation]
    J --> P[Validate and publish coherent results]
    U --> R[Renderer tables and uploads]
    P --> R
    R --> C[Visibility and indexed draw batches]
    C --> G[GPU skinning and material shading]
    G --> F[Fence retirement]
```

| Owner | Work and permitted handoff |
| --- | --- |
| Session | Decode bounded typed appearance, animation, attachment and motion events. No skeleton evaluation or GPU access. |
| World owner (`WorldWorker`) | Apply events in order; resolve identities, outfit and shape versions; retain appropriate asset interests; publish immutable scene/appearance/command snapshots. Continue servicing session events while pose jobs execute. |
| Avatar frame coordinator | On the application/render side, combine the world snapshot, target clock and prior evaluation state; dispatch jobs, validate completed dependencies against published revisions and install coherent render records. Own mutable evaluator state here, not in both coordinators. |
| Existing asset fetch/decode workers | Fetch and validate animation assets, skin blocks, baked images and required appearance data; share immutable decoded results. Preserve current cancellation, deduplication, byte reservations, cache behavior and upload pipeline. |
| Avatar CPU workers | Sample/blend motion, evaluate procedural motion and constraints, propagate hierarchy, build distinct palettes, attachment transforms and conservative bounds; fill assigned render-preparation ranges. No network, disk, scene mutation or graphics API calls. |
| Renderer owner | Resolve stable GPU handles, allocate frame ranges, bind resources, record and submit commands, maintain previous rendered state and retire resources after fences. |

The existing main/render thread remains the submission owner initially. A new dedicated UI or render thread is not required to parallelize pose work. If recording is later split, each recorder owns its command list, allocator and mutable tracking state; resource transitions and submission order remain explicitly coordinated. D3D12 permits concurrent recording of different command lists, not simultaneous recording into one list. [Microsoft's command-list model](https://learn.microsoft.com/en-us/windows/win32/direct3d12/design-philosophy-of-command-queues-and-command-lists), [NVRHI capabilities](https://github.com/NVIDIA-RTX/NVRHI).

Keep the required-pose join on the frame coordinator, outside the world/event owner and every world/event lock. Use a bounded latest-snapshot handoff with explicit sequence/revision markers, while preserving ordered commands until consumed. Drain published lifecycle invalidations before installing results; a renderer must not fetch mutable world pointers to validate a result. Test a deliberately gated pose job while object removal, appearance changes, minimize and logout arrive. The event owner must keep progressing, and cancellation/idle polling must release obsolete work even when no frame is drawn.

### Scheduling contract

- Snapshot small changing inputs; retain immutable skeleton, clip and binding references. Use reusable contiguous storage, not deep copies of geometry or allocations per bone/face every frame.
- Each avatar has at most one executing stateful evaluation. The previous animation/constraint state is part of its input; the next state is part of its result. Never concurrently advance two jobs that share motion cursors or physics state.
- Batch inexpensive avatars. Schedule expensive avatars as independent jobs, with estimates based on recent cost, tracks, joints and binding counts. Use a shared bounded work index or queue so one fixed chunk does not hold up every worker.
- Keep hierarchy traversal within an avatar ordered and local. Do not schedule individual bones as jobs. Split an unusually expensive avatar's independent binding/bounds work only after pose completion and only if measurement justifies the extra dependency.
- Start jobs after input collection and overlap them with unrelated scenery preparation. At the required-pose join, the coordinator may execute unclaimed jobs; it must not busy-spin while workers need CPU time.
- Keep one published CPU result and one building result per avatar; retain previous rendered state separately in the GPU frame lifetime. A pending desired update can be coalesced before execution. Do not discard ordered animation start/stop or appearance changes as if they were redundant pose samples.
- Compare direct execution, one worker and several widths, including 2/4/8 and higher where topology and workload justify it. Inspect physical/logical topology and actual process availability; do not assume every gaming PC has spare homogeneous cores. Avoid hard affinity until evidence requires it.
- Avatar workers compete with four decode workers, two geometry workers, upload preparation, session work and the application. Measure cold-streaming contention as well as warm-cache performance. A shared CPU concurrency policy may throttle background admission; this is a small integration change, not a second asset scheduler. Do not assign `hardware_concurrency()` workers independently to every pool.

Full-quality validation waits for the required coherent pose rather than silently skipping it. A later explicit budgeted mode can reduce distant update cadence and interpolate, but must count stale age, cadence and skipped work; it cannot stand in for fixed-quality scaling evidence. Self, selected and nearby avatars receive priority without starving other visible avatars. Keep root motion timestamps and skeleton timestamps coherent.

### Identity and publication

Every result identifies the session/region generation, avatar UUID and lifetime, appearance/outfit revision, skeleton/shape revision, animation command revision, target time and relevant mesh/binding versions. Validate dependencies per component: an arriving attachment must not turn the rest of the outfit into removals. Keep evaluated geometry and its matching palette together until the next completed replacement; independently refresh current materials and explicit visibility. Removal or incompatible component identity invalidates that component immediately, and logout invalidates the actor. Results own references until workers finish; cancellation cannot free their inputs early.

An attachment's geometry, skin binding, material selection, palette and bounds must agree on an installed version. Publish a completed component transaction atomically. Preserve an old compatible representation while a refinement is pending; an explicit detach or hide takes effect immediately and cannot be undone by a late completion. Missing data has a counted pending/unsupported state, not a plausible but incorrect rigid rendering of a skinned mesh.

## SL compatibility is part of the design

| Area | Required implementation and fixtures |
| --- | --- |
| Skeleton and shape | Canonical SL/Bento hierarchy, collision/volume bones and attachment points; parameter ordering and ranges; shape-driven bone scale/translation, body morphs, pelvis/hover and sex-dependent behavior. The inspected skeleton declares 133 bones and 26 collision volumes; its 110-joint mesh limit is per binding, not the skeleton size. Use validated variable-sized data, not the prototype's 32-joint assumption. Audit provenance and redistribution terms for any required skeleton/base-mesh/default-animation data before packaging. |
| Skin data | Preserve named-joint maps, bind-shape matrix, inverse bind matrices, alternate binds, pelvis offsets and scale-lock semantics. Validate compressed blocks, checked ranges, finite matrices and influence indices/weights. An unusable inverse bind in a slot no vertex is weighted to is repaired, not rejected (old exporters wrote garbage there, and the reference viewer reads it); only a weighted one fails the mesh. Use reference-compatible linear blend skinning; dual-quaternion substitution changes authored results. |
| Binding resolution | Resolve joint names once on load/rebind. Honor SL's joint-override conflict and detach behavior deterministically; asynchronous download order must not decide the final skeleton. Different clothing pieces may share the skeleton but have different bind transforms. |
| Appearance events | Parse current message-template fields, including appearance/COF versions, ordered visual parameters, texture entries, hover and attachment metadata. Bound and retain relevant events arriving before object creation. The old public wiki layouts are insufficient alone. |
| Self appearance | Establish how the current outfit, wearables, visual parameters, baked slots and attachments are obtained for the logged-in agent. Do not assume a self avatar receives the same complete appearance bootstrap as a remote avatar. Implement the minimum read-only appearance/inventory/service requests required to restore the existing outfit; no inventory editor or outfit-changing UI is needed. Preserve the account's outfit. |
| Animation | Treat AvatarAnimation as a complete signaled list with sequence IDs, not a single start/stop delta. Decode asset tracks, priorities, per-joint channels, ease-in/out, looping, sequence restarts, stop semantics, blend order, hand poses and constraints. Include built-in/procedural behavior needed for standing, walking, sitting, eyes/face and shape-sensitive motion. Sample from an explicit clock. Independent phases and animation sources must remain independent. |
| Motion inputs | Preserve required velocity, acceleration, collision plane, angular and root-motion information currently discarded by Prism. Supply immutable ground/terrain samples, targets and motion inputs to procedural/constraint evaluation. Workers cannot query mutable world state to solve a foot or look-at constraint. |
| Attachments | Preserve the object State attachment selector. Resolve rigid attachments through their attachment joint and local transform; resolve rigged attachments through their skin binding. Handle linked children, detach/reparent, parent-before-child and child-before-parent. Treat HUD attachments in their own view with self-only visibility, not as world scenery. |
| Bakes and BoM | Retain the login appearance-service context. Resolve special BoM slot identifiers per avatar to the correct baked image; distinguish service-backed baked images from ordinary texture assets. Include alpha masks and extended bake slots. Keep hidden system-body regions hidden; missing bake data must not reveal a default body underneath clothing. |
| Materials | Reuse M5 legacy/PBR resolution, authored face overrides, alpha modes, fullbright/emissive and color/data roles. Preserve skin-deformed normals and tangent orientation under shape scale and mirrored UVs; test the chosen normal convention against known fixtures and the reference. |
| Animated objects | Keep world animated-mesh/control rigs distinct from worn-avatar instances. The data and scheduling boundary must support them without claiming unimplemented Animesh behavior as accepted avatar coverage. Record target-scene coverage explicitly. |

Every visible feature present in the selected avatar/outfits belongs to the acceptance workload. If a required motion, wearable behavior or material cannot be implemented yet, M6's corresponding acceptance remains open; do not substitute a bind-pose mannequin and call the milestone complete. General inventory UI, avatar editing UI and a client-side baking editor are separate features, but read-only data needed to render an existing outfit is not optional.

### Asset integration

Extend `AssetClient` with typed animation and appearance-source requests, and extend mesh results to carry immutable skin/weight data. Reuse the existing mesh, texture and material interests for shared content. Fetch mesh header/LOD/skin ranges through the current bounded runtime; keep static and rigged consumers from poisoning each other's representation cache. The inspected ViewerAsset animation wire type is `animatn`; verify its source contract rather than reusing the mesh or baked-image route.

An appearance image key includes its source namespace, avatar/bake identity and representation where needed. A BoM slot is a reference to resolve, not a globally shared image UUID. Endpoint/context changes invalidate requests without putting capability URLs or secrets into cache names, metrics or replay. Follow existing transport validation; do not bypass TLS, range checks or retry limits. Capture/replay must preserve the new typed dependencies using consistent local pseudonyms.

Replay needs two additions beyond the current scene recorder. Record bounded monotonic relative event times/ticks, animation sequence restarts and the relevant motion/ground inputs; packet sequence alone cannot reproduce animation phase. Test selected intermediate poses under a fixed replay clock, including clock discontinuities. Also preserve the comparison relation used by joint-override precedence: the reference selects by original mesh identity, whereas arrival-ordered pseudonyms can reverse that order. Store a privacy-preserving precedence rank or explicit winner transitions alongside pseudonyms, without raw source UUIDs. A two-mesh conflict, reversed arrival order and detach must produce the same skeleton live and in replay.

Pseudonymous events do not anonymize encoded mesh/animation payloads or avatar images. Prefer sanitized typed capture records with consistent references. Any opt-in raw diagnostic assets remain size-bounded private local material, excluded from public evidence; never retain endpoint URLs or credentials in them. Baked textures and screenshots can identify the avatar regardless of renamed files.

Texture demand derives from projected coverage and quality settings, with hysteresis and priority for visible faces/body before offscreen refinements. Shared images are counted once. Avatar textures consume the same adaptive DXGI-derived allowance as scenery; do not give each avatar a separate budget. Admission includes staging, retiring resources and any compute deformation cache. Under pressure, reduce optional caches before forcing quality changes; quality changes remain visible in telemetry.

## Cache and invalidation contract

| Result | Identity and invalidation |
| --- | --- |
| Static rigged geometry | Asset/LOD/decoder representation. Includes immutable indices, geometry, weights and influence bounds. Share across instances of the same content. |
| Resolved skin binding | Skin asset, skeleton definition, joint mapping, bind-shape/inverse-bind and override semantics. Cache resolution, not a pointer into mutable joints. |
| Shape-adjusted skeleton/base mesh | Appearance parameters, shape and override revisions. Change only when those inputs change; retain prior GPU version until safe retirement. |
| Evaluated pose | Avatar lifetime, motion state, shape/override revision and target time. Do not share merely because two avatars play the same clip. |
| Skin palette | Pose revision plus resolved binding revision. One palette per compatible binding, reused across sections and passes. |
| Deformed geometry, if enabled | Geometry/LOD, shape/morph, binding and pose revisions. Different instances can share only if every deformation input is identical. |
| Material/BoM resolution | Face/material override revision and avatar bake-slot revision. A bake change is not a geometry rebuild. |
| Previous-frame state | Last state actually rendered, including its root transform. A newly evaluated but never rendered pose is not the previous image's pose. Reset validity on replacement, discontinuity, LOD/topology change or reappearance as needed. |

Separate immutable asset data from per-avatar state. Do not rebuild an entire outfit because one image finishes downloading. Shape and joint-override changes may affect several bindings and must invalidate the full affected dependency set, not just the mesh that triggered them.

## GPU path, bounds and transparency

**Initial production deformation: vertex shader.** Keep existing scenery vertices unchanged; add a separate static skin-influence stream or rigged representation rather than enlarging every scenery vertex. Keep mesh-local indices and M5's indexed post-transform reuse. Upload compact affine palettes into frame-owned ranges; validate C++/HLSL layout. Precision or weight packing changes require an error test before adoption.

Extend draw records with skin representation, palette range and current/previous state identity. Reuse persistent object/material records, generation-checked texture descriptors, index pages, GPU frustum visibility and indirect grouping. Unique outfits do not need unique pipeline objects. Direct and indirect paths must agree, including stale-handle fallback and transparent ordering. Both CPU culling and GPU culling must consume animated bounds, not static upload-time bounds.

**Conservative bounds without scanning deformed vertices.** On validated asset/shape preparation, build bounds for vertices influenced by each joint in the correct binding space. Transform those bounds with the current pose and union them. For nonnegative normalized linear-blend weights, every deformed vertex lies within the union's enclosing box because its position is a convex combination of transformed influences. Include bind-shape, morph changes, collision-bone scaling, root transform and rigid attachments. Validate the bound against exact CPU deformation over adversarial poses.

Culling order matters: an old pose's tight bounds cannot safely reject a newly posed avatar. Use current-pose bounds for final culling. Coarse pre-evaluation rejection needs a proven animation/motion envelope; if unavailable, evaluate conservatively. Visibility must cover all enabled views, including shadow/reflection views when those passes exist. Do not derive future pass visibility only from the main camera. Re-entry invalidates stale visibility history.

**Selective compute skinning experiment.** Reuse the existing comparison harness with realistic rigs. Compute becomes a candidate when repeated passes or another actual consumer reuse deformed output. The decision compares repeated vertex work against compute dispatch, output writes, reads, barriers, storage and any lost overlap. One color pass does not justify a compute cache by assumption. Keep a vertex fallback and account for cache misses/eviction; allocate no compute output buffers for vertex-only instances.

The compute cache is renderer-owned and bounded in bytes. Its admission accounts for all in-flight and previous-state copies, not merely the newest mesh. Shape/LOD/pose invalidation and logout retire outputs through fences. Use compact deformed output only where its precision supports normals and materials. Async compute and ray-tracing skin/BLAS reuse remain decisions for actual consumers; they are not prerequisites for M6.

**Hair and clothing.** Measure alpha-blend GPU time, material sections, projected coverage and diagnostic overdraw separately from opaque skinning. Sort avatar blends together with scenery blends using the current stable ordering rules. Only opaque/masked geometry participates in ordinary depth-occluder treatment. Preserve double-sided and alpha-mask semantics. Intersecting transparent surfaces may expose the limits of face sorting; retain and report the fixture before considering a separate order-independent transparency experiment. Do not introduce an unvalidated OIT algorithm or automatic hidden-body removal as a performance shortcut.

## Required measurements and gates

Record CPU dispatch, queue delay, animation sampling/blending, procedural/constraint work, hierarchy, palette construction, bounds, attachment preparation, publication, command recording and required-pose wait. Report worker sum and critical path separately, plus pose age and pose-to-submit age. Actual pose-to-display latency needs presentation evidence; neither a successful Present call nor summed worker milliseconds measures it.

GPU timestamps cover palette upload, optional deformation, visibility, opaque/masked drawing and blended drawing, alongside the inclusive renderer scope. Track avatar count, independently animated poses, joints/tracks/bindings, source and visible vertices/triangles, material sections, draws/batches, passes, texture representations, cache hits, uploaded bytes and logical/allocated/resident memory. Sampling gaps must be distinguishable from zero work. GPU readback for tests remains outside timed rendering runs.

Use three orthogonal workload axes: one extremely complex avatar; many independently animated varied avatars; and dense transparent outfits. Add cold loading, warm cache, shape/outfit churn and concurrent scenery streaming. Repeating one mesh at one pose is a useful control, not a crowd acceptance test. Include 1/8/16/32/64 avatars in the reproducible matrix, then extend to the target scene; those are test populations, not a viewer population limit.

| Stage | Deliverable | Gate before moving on |
| --- | --- | --- |
| M6.0 Content contract and capture | Pin skeleton/default-content provenance and protocol reference; add typed bounded events, attachment State, appearance-service context and sanitized replay schema. Establish self appearance bootstrap. | Offline fixtures cover out-of-order/duplicate events and every required field; documented bounds exist for decoded sizes, tracks, joints, constraints, queues and result storage. No credential/service URL leakage. |
| M6.1 Real rig and skin correctness | Decode real skin/weights and animation assets through the existing streamer; variable skeleton and shape/override resolution; CPU oracle plus direct GPU vertex skinning. | Analytical tests and a representative real binding agree within declared numerical tolerances; bad assets fail safely; no regression to unrigged M4/M5 assets. Missing skin remains explicitly pending. |
| M6.2 Complete one-avatar slice | Restore the test account's existing appearance, body and clothing, bakes/BoM, required animation and rigid/rigged attachments with M5 materials. | Live and replay agreement for the chosen outfit; no bind-pose or generic-body substitution. Shape and detach changes are coherent. Capture sufficient material/animation data once for offline iteration. |
| M6.2a Basic character locomotion | User-added: modular camera-relative WASD controller, scene-started left-drag follow camera with UI input priority, authoritative simulator movement, timestamped root prediction and input expiry. | Camera/avatar root coherence; direction/orbit/clock tests; real wire movement/release; focus/UI/reconnect safety and live walking confirmation. |
| M6.3 Parallel live evaluation | Integrate immutable inputs, bounded persistent workers, early dispatch, weighted batches, cancellation and coherent publication; retain serial reference. | Serial/worker poses, attachments and bounds agree; stale generations never publish; no duplicate stateful evaluation. Low-load serial path and cold-streaming contention checks pass. |
| M6.4 Renderer scaling | Rigged draw tables, animated culling and indexed indirect submission; global transparent ordering; selective compute experiment using the same geometry/poses. | Direct/indirect and vertex/compute correctness checks pass. Report 1/2/4/8+ worker curves, p50/p95/p99, waits and memory. Select defaults only from end-to-end evidence; compare at identical quality/cadence. |
| M6.5 Lifecycle and crowded coverage | Nearby varied avatars, heavy hair/clothing, appearance/shape/LOD changes, late arrivals, detach, deletion, logout/reconnect and idle retirement. | Repeated load/unload reaches a stable memory plateau; no stale poses/textures/handles, missing animated geometry or stuck loading; selected and nearby avatar behavior confirmed. Record unsupported cases explicitly. |
| Comparative performance | Matched normal-viewer scenes, quality and workload with provenance. | Deferred at the user's request. No LL/Kirsten/Boxxy speedup claim until measured; remains separate from functional M6 completion. |

The worker interface, identity model and telemetry are designed before M6.1; M6.3 integrates the proven evaluator with concurrent live state. This ordering does not license a throwaway global-state implementation in the earlier stages.

For scheduling experiments, retain numerical tolerances from the existing oracle where appropriate (initial position tolerance `1e-4` model-space units) and declare normal/pose tolerances. Keep data order deterministic; compare outputs, not incidental completion order. Validate malformed weights, joint cycles, huge counts, truncated animation data, singular transforms and nonfinite values before scheduling.

Safety ceilings and budget-pressure behavior must be explicit before each new asset type is admitted. Tune scheduling thresholds and optional cache sizes from measurements; do not manufacture production performance budgets from M1's small tubes. No fixed frame-time promise is made before a real outfit is measured. Fail a design choice if useful work moves off the main thread but p95/p99 frame time, latency or memory pressure materially worsens without an explained tradeoff.

## Expected code boundaries

These are ownership boundaries, not a requirement for a new framework or a prescribed number of files.

- `session_login`, `session_messages`, `session`, `world_protocol`: appearance-service context and bounded typed events; preserve attachment selectors and avatar motion inputs.
- `mesh_decode`, `mesh_assets`, `asset_streamer`, texture/source/cache adapters: typed skin/animation/bake representations using existing pools, interest lifetimes, range fetching and cache separation. Add codec/source tests and keep all current streaming tests.
- `avatar` plus small content/evaluator modules as needed: immutable definitions, binding/shape resolution, animation state/evaluation, pose pool and CPU oracle. Retain synthetic fixtures as regression controls.
- `world`, `world_worker`, `world_scene`: avatar ownership, attachment membership, incremental dirty work and publication. Remove exclusions only when the corresponding path is correct.
- `scene`, `renderer`, `gpu_uploads`, indirect ABI and shaders: rigged representation, palette lifetime, animated bounds, material reuse, indirect integration and optional deformation cache. Preserve direct path and M5 UI/retirement tests.
- `world_replay`, capture bundle, metrics, test executables and CMake: versioned replay, pseudonym consistency, deterministic clocks, codec/correctness/lifecycle/scaling evidence. Update launchers only when a working path needs a user-facing entry point.

## Reference notes and open implementation questions

Local source inspection used Boxxy checkout HEAD `39d62fbf2e3fed259223b6845e290c8c3e483117`; local modifications may differ from that commit. The accompanying [source manifest](planning-sources.json) hashes the inspected files. This is a behavioral reference, not a claim about every current LL viewer build. Do not link its production modules into Prism.

- Prism: `src/avatar.h:13`, `src/avatar.cpp:143`, `src/mesh_decode.cpp:123`, `src/world_protocol.cpp:120`, `src/world_worker.cpp:440`, `src/asset_streamer.h:13`, `src/scene.h:16`.
- Boxxy skin semantics: `indra/llprimitive/llmodel.cpp:1631`; palette cache: `indra/newview/llvoavatar.cpp:10707`; CPU rigged consumer: `indra/newview/llvovolume.cpp:5369`; shader skinning: `indra/newview/app_settings/shaders/class1/avatar/objectSkinV.glsl`.
- Appearance and attachments: `indra/newview/llvoavatar.cpp:2884,6368,8098,10253`; startup service context: `indra/newview/llstartup.cpp:4017`; skin override behavior: `indra/llcharacter/lljoint.cpp:40`.
- Public format orientation: [mesh asset specification](https://wiki.secondlife.com/wiki/Mesh/Mesh_Asset_Format), [AvatarAppearance](https://wiki.secondlife.com/wiki/AvatarAppearance), [AvatarAnimation](https://wiki.secondlife.com/wiki/AvatarAnimation). The appearance/animation wiki pages are historical; pin and inspect the current message template and reference behavior for implementation.
- Independent design reference: [Epic skeletal mesh rendering paths](https://dev.epicgames.com/documentation/en-us/unreal-engine/skeletal-mesh-rendering-paths-in-unreal-engine) describes vertex skinning and a compute skin cache. This is evidence that both are practical approaches, not a reason to import Unreal's architecture or assume compute is faster here.

Resolve during M6.0/M6.1: the test account's exact self-appearance bootstrap, default-content packaging, built-in/procedural motion requirements, missing-joint repair semantics, and texture-channel/mask requirements for system avatars. Resolve during real-workload experiments: worker crossover, binding-job split threshold, optional compute-cache admission and any need for parallel command recording. These questions stay visible; none is silently replaced by default-shape, frozen-animation or lower-quality behavior.


## Foundation implementation decision, 2026-11-05

The projected LOD/texture-demand and cost-based serial/batched worker policies are now implemented. Fixed-quality controls remain available, and recording interests are separated from ordinary adaptive rendering. The real-content direct-queue compute-cache experiment did not justify replacing production vertex skinning on the measured RTX 5090 workload. See [implementation](implementation.md#avatar-scaling-foundations) and [measurements](../performance/2026-11-05-m6-foundations.md). Animation/HUD work was deferred at this checkpoint and included in closeout by the user on 2026-11-06 (see the scope note above). Binding-level task splits, parallel command recording, future multipass compute admission and broad live-crowd acceptance remain evidence-driven follow-ups.
