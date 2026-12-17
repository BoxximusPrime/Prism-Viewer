# Prism Viewer Implementation Plan

Date: 2026-11-03  
Status: M3's scoped live terrain and procedural-world acceptance, M4's supported live-mesh acceptance and M5's scoped functional acceptance were satisfied locally. M6's complete test outfit renders live and offline, with boots, stable textures, reconnect/cleanup and timed replay verified. Real-outfit CPU measurements led to a bounds optimization with unchanged rendered output. Timestamped root prediction and the modular M6.2a character controller pass CPU and hidden graphics checks; live walking/orbit/focus, UI drag priority, reconnect and logout cleanup are confirmed; M6.2a is accepted for its scoped basic locomotion. Legacy 0.1 clips, ground-sit posture routing and hand-request priority are implemented; classic hand morphs use resident GPU deltas and timed weight transitions. Classic facial emotes and blinks, idle eye motion and authored Bento facial channels are now connected; the selected mesh outfit’s live eye/face check and logout cleanup passed. Remaining head/look-at and constraint compatibility, HUDs, avatar LOD/demand, end-to-end scheduling and varied-crowd lifecycle gates remain open. The implementation is uncommitted. Cross-viewer benchmark comparisons are deferred by the user; M0's controlled baseline and matched performance acceptance remain open.  
Project location: E:\Prism

## Governing requirement

Build a new C++ Second Life viewer with a clean, modular, testable engine and complete control over its rendering architecture.

> **Performance is the reason for this project and its primary acceptance criterion. If Prism cannot demonstrate a meaningful performance advantage over the normal viewer at comparable visual quality and workload, the rewrite has not justified its development effort, tokens, or time. A new architecture, a modern graphics API, and attractive screenshots do not establish success.**

Clean design, modularity, and testing must support that requirement. Prefer small, explicit systems with measurable costs. Do not add abstraction, frameworks, or elaborate infrastructure without a concrete need. Equally, do not accept fragile shortcuts that make performance, correctness, or resource ownership harder to understand.

**Avatar rendering and skinning are a primary performance risk and a central reason for the rewrite.** Complex mesh bodies, layered clothing, hair, and attachments must be represented in the architecture and benchmarks from the beginning. Efficient parallel avatar processing is a core requirement. Fast scenery rendering alone cannot justify Prism if crowded avatar scenes remain slow.

Progress is measured through working milestones and evidence, not calendar estimates or generated code volume. A milestone is complete only when its acceptance checks pass. If a performance gate fails, investigate and revise the relevant design before expanding the feature set. Record unresolved gates explicitly.

## Objective and first deliverable

The first deliverable is a standalone Windows executable that logs into the user's Second Life account, enters one region, and displays actual nearby terrain, procedural prims, and unrigged mesh. A free camera can inspect the scene while geometry continues to arrive. Creation, movement, parent transforms, and deletion update the displayed scene correctly.

Simple opaque shading is sufficient for this milestone. It is a working connection between the live world and the new renderer, not a complete viewer or a claim of superior performance.

Acceptance requires all of the following:

- Login succeeds through the viewer interface, including an authentication challenge when required. Credentials and session secrets remain outside logs, fixtures, and reports.
- The client completes simulator entry, receives region data, remains connected during inspection, and logs out cleanly.
- Terrain, procedural prims, and downloaded unrigged meshes use their real geometry and correct transforms. Placeholder boxes alone do not satisfy the milestone.
- Geometry loads from an empty Prism asset cache. A warm cache also works without duplicate work or stale scene state.
- The camera remains responsive during downloads and decoding. Queues, upload work, and retained memory are bounded.
- Scene changes reach the renderer incrementally. Destroyed objects stay destroyed even when an old asset request completes later.
- CPU timings, GPU timings, frame intervals, queue activity, and resource counts are available for investigation.

Logging into the avatar's account does not initially require rendering the user's complete avatar and outfit. Full avatar appearance and live integration form a separate substantial milestone, but the parallel animation/skinning architecture and offline stress tests begin in M0 and M1. Initial live scope is one region, with local camera inspection. Region crossings, teleport recovery, building, inventory UI, chat, voice, media, and advanced effects follow later.

Sculpted prims require their image decoding path and are outside the first geometry milestone. Track unsupported content explicitly so incomplete geometry cannot be mistaken for an optimization.

## Direction and working technology choices

The selected direction is a custom C++ application and engine. Prism owns its protocol, geometry, session, and rendering implementations. Existing Second Life viewer code is a behavioral reference and development/test oracle; its production modules are not linked into Prism.

Preserve protocol compatibility, content semantics, and comparable visual appearance, not the old viewer's rendering architecture. Choose data layouts, scheduling, resource lifetimes, GPU submission, and skinning independently; when a better approach exists, use it and validate correctness, visual quality, and measured whole-frame behavior.

The following technology choices are the proposed starting configuration. Validate them in the initial executable before treating them as permanent dependencies.

| Area | Starting choice | Reason and constraint |
| --- | --- | --- |
| Language | Modern C++, targeting C++23 where the dependency toolchain permits | Native graphics ecosystem and independently owned implementation |
| Build | CMake with a separate Prism build directory | Reproducible standalone builds without dependence on the normal viewer's build cache |
| Graphics API | DirectX 12 on Windows first | Establish one supported and measured backend before broadening platform work |
| Graphics abstraction | NVRHI, with direct backend access where a measured requirement needs it | Reuse low-level graphics infrastructure while owning scene representation, passes, scheduling, and memory policy |
| Shaders | HLSL compiled with DXC | Fits the proposed D3D12 and later Vulkan paths |
| UI | RmlUi with RML/RCSS layouts and styles, backed by C++ application state | Selected for a polished frontend with development hot reload, animation, and glass effects; integrate with Prism's rendering pipeline and measure its cost |
| Renderer | Simple opaque renderer first; GPU-driven submission and a deferred/forward combination as the scene matures | Opaque and transparent rendering have different requirements |
| Additional platforms | Vulkan and Linux after the first backend is proven | Portability is intended, not assumed validated; macOS is undecided |
| Existing renderer frameworks | Evaluate individual Donut utilities or passes only when they remove specific work | Do not import an unrelated scene or application architecture by default |

NVRHI supports D3D12 and Vulkan, bindless resources, compute, and ray-tracing interfaces. These are capabilities to evaluate, not evidence that Prism will be fast. See the [NVRHI project](https://github.com/NVIDIA-RTX/NVRHI) and [Donut project](https://github.com/NVIDIA-RTX/Donut).

Unity and Unreal remain useful reference points, but are not implementation targets for this plan. Aurora demonstrates a related Rust and wgpu approach; its published performance claims are not Prism acceptance evidence. See [Aurora Viewer](https://github.com/Aurora-Viewer/Aurora-Viewer).

## Architecture and ownership

Keep five principal modules. Diagnostics and tests support these modules rather than forming a second application framework.

| Module | Owns | Boundary |
| --- | --- | --- |
| Application | Startup, shutdown, minimal UI, input, camera, configuration, orchestration | Connects modules and handles user decisions; contains no mesh decoder or rendering algorithm |
| Session | Authentication, simulator connection, capabilities, reliable messaging, event delivery, connection state | Publishes typed events and capability information; knows nothing about GPU resources |
| World | Region and object identities, transforms, hierarchy, geometry references, object lifecycle | Consumes events and produces scene changes; can run in a replay test without a network or graphics device |
| Assets | Fetch scheduling, decoding, validated CPU asset data, cache, deduplication, cancellation | Uses explicit request context and publishes results; does not manipulate live scene objects or graphics resources |
| Renderer | GPU resources, uploads, frame scheduling, visibility, passes, presentation | Consumes scene changes and decoded assets; does not parse SL network messages |

The application routes session events into the world, asset requests into the asset scheduler, and completed assets and scene changes into the renderer. Keep the data handoffs explicit. Avoid a general event bus or plugin framework unless concrete requirements justify one.

Implemented streaming boundary: `streaming::AssetStreamer` owns shared bounded fetch/decode workers and typed mesh, texture and material engines. Request handles track consumer lifetimes; the world selects quality and the renderer owns bounded GPU uploads. See [asset streaming](doc/asset-streaming.md) for limits, cancellation, retries, quality policy and measured synthetic concurrency. Native reduced-resolution JPEG2000 decoding, prefix previews, parallel geometry and asynchronous GPU copies are implemented. Recorded-scene and encoded-cache benchmarks are documented there; live CDN comparisons remain open.

### Required design properties

1. **Explicit identities and lifetimes.** Distinguish global object IDs, region-local IDs, connection generations, and renderer handles. Late results from an old region or object generation must not attach to a new object that reused an ID.
2. **Incremental scene changes.** A transform update changes instance data. A material update changes material data. Unchanged geometry remains uploaded. Broad scene rebuilds require an identified correctness need and measured cost.
3. **Clear ownership.** Worker jobs produce owned results. The world owns scene state. The renderer owns GPU resources and retires them only after their in-flight use has ended.
4. **Bounded asynchronous work.** Limit requests, decoded results waiting for upload, upload bytes, staging memory, and cache residency. Apply backpressure rather than allowing queues to grow indefinitely.
5. **No blocking asset dependency in a normal frame.** Downloads, decompression, disk operations, and expensive geometry generation run outside the frame's critical path. Missing data uses an explicit temporary state.
6. **Compact hot data.** Keep transforms, bounds, material indices, and mesh references in structures suited to bulk processing. Avoid per-object heap allocation and virtual dispatch in hot loops unless measurement supports the cost.
7. **Small abstractions.** Use interfaces where they enable actual replacement or testing. Do not duplicate NVRHI with another full graphics API wrapper or adopt a general ECS merely for architectural fashion.
8. **Observable costs.** Name expensive stages, expose queue and memory counters, and distinguish CPU execution, waiting, GPU execution, and presentation. Profiling must be available before major optimization decisions.
9. **Deterministic CPU behavior where practical.** Event order, clocks, and asset completions can be supplied by replay fixtures. GPU tests use tolerances and reference images rather than assuming identical pixels across devices.

### Rendering foundation

Use persistent mesh storage, stable instance records, and explicit material records from the first renderer. A basic draw loop is acceptable for initial correctness, provided it is a small replaceable submission path and does not define the entire world representation.

The intended optimized path uses bindless resources, GPU visibility work, and indirect draw lists grouped by compatible pipeline state. Unique moving objects can share submission infrastructure even when they cannot share an instanced mesh. Indirect submission reduces CPU overhead; it does not remove triangle processing, overdraw, transparency sorting, or all GPU command overhead.

Introduce a render graph when multiple passes require resource lifetime and synchronization management. Do not build a general graph editor or speculative scheduling framework for the first shaded mesh.

### UI direction: RmlUi

RmlUi is the selected starting UI framework. Implement it when UI work begins; this decision does not add a UI dependency or implementation to M0. Use RML/RCSS for layout and visual styling, C++ for application state and actions, and Prism's NVRHI/D3D12 rendering pipeline for integration. See the [RmlUi project](https://github.com/mikke89/RmlUi) and [filter documentation](https://mikke89.github.io/RmlUiDoc/pages/rcss/filters.html).

- **Visual quality.** Build a polished frontend with semitransparent glass panels and purposeful animations. Cut taglines, helper text, and secondary labels; if a screen needs them to make sense, fix the layout.
- **Development hot reload.** Watch layout, style, and image files and refresh affected UI without restarting the world or session. Keep application state outside the UI documents, and explicitly preserve text drafts, selected tabs, focus, and scroll positions where practical. C++ behavior changes still require rebuilding. Preserve the last working UI when an edit cannot load.
- **Glass and motion.** Connect backdrop effects to the actual rendered scene while keeping text and controls sharp. Evaluate a shared, reduced-resolution world blur as the initial approach, with measured quality and cost. Support reduced transparency and reduced motion. RmlUi styling alone does not supply the required renderer integration.
- **First UI proof.** Build one settings panel over a moving scene with glass, open/close animation, editable text, and live style reload. Check keyboard focus, clipboard/IME input, DPI scaling, clipping, and state preservation before expanding to login and other screens.
- **Performance.** Measure UI update/layout CPU time, GPU rendering/blur time, memory, and whole-frame impact. Keep UI resource lifetime and compositing under Prism's control; visual polish must satisfy the project's performance requirement.

The first RmlUi/NVRHI backend, hot reload, visual proof, and bounded cost sample work locally. Live login passed on the target host. Actual IME language composition, system clipboard interaction, live MFA/terms challenges, and broader UI performance and content coverage remain open.

### Avatar processing and skinning

Design the avatar path to scale across CPU cores and use GPU parallelism effectively. Keep animation evaluation, pose construction, attachment transforms, bounds, skinning, draw preparation, and GPU shading separately measurable. Moving one stage off the main thread is useful only if it shortens the frame's critical path without increasing latency or stalls elsewhere.

- **Parallel CPU work.** Schedule independent avatars across a bounded worker pool. Use immutable frame inputs and owned outputs, then publish completed pose/instance data coherently. Respect bone hierarchy and animation dependencies within each avatar. Avoid a thread per avatar, tiny jobs that cost more to schedule than execute, and shared scene locks that serialize the workers.
- **Reuse pose work correctly.** Evaluate an avatar's pose once per required update and reuse it for its body and attachments where compatible. Cache joint palettes by pose and skin-binding identity; different joint mappings, bind transforms, shape changes, or LODs must invalidate the affected results. Do not assume every clothing mesh uses an identical binding.
- **Measure GPU skinning choices early.** Compare vertex-shader skinning with compute skinning that writes reusable deformed geometry. Compute reuse across depth, shadows, reflections, and color may reduce repeated work, but adds storage, bandwidth, and synchronization. Choose from whole-frame measurements on representative outfits. GPU skinning by itself is not proof of an advantage over the baseline's actual rendering path.
- **Avoid duplicate deformation.** Keep static mesh data resident, update the required pose data, and reuse compatible results across passes. Track current and previous pose/deformation data for motion vectors. Make CPU deformation needed for picking or other consumers explicit; avoid unconditional duplicate CPU skinning or blocking GPU readbacks every frame.
- **Parallel preparation with controlled submission.** Batch visibility and draw preparation across avatars; evaluate concurrent command recording when profiling identifies a submission bottleneck. Preserve graphics API ownership, ordering, and synchronization. More worker threads or GPU queues are not automatic wins.
- **Preserve coverage and appearance.** Bounds must remain conservative for animation, attachments, and shadow/reflection views. Treat transparent hair and layered clothing as GPU overdraw and material-work cases as well as skinning cases. Any LOD, impostor, culling, or animation-rate reduction must be explicit and matched in performance comparisons.

Prototype these decisions with replayable rigged meshes and poses before complete SL appearance support. Include varied bodies and outfits, not only copies of one inexpensive avatar. Full live avatar compatibility remains M6; discovering that the engine serializes avatar work must happen much earlier.

## Behavioral reference and isolation

The normal viewer at E:\BoxxyViewer is the reference implementation and initial comparison baseline. Keep its working tree and build outputs independent of Prism. Do not copy or share CMake caches, compiled objects, precompiled headers, or build directories.

The following sources describe behavior to study, not production modules to import:

| Behavior | Existing location | Work to establish independently |
| --- | --- | --- |
| Login transport | [login component](E:/BoxxyViewer/indra/viewer_components/login/CMakeLists.txt) | Understand the transport and credential flow without importing its event system |
| Authentication and entry behavior | [login orchestration](E:/BoxxyViewer/indra/newview/lllogininstance.cpp) and [startup](E:/BoxxyViewer/indra/newview/llstartup.cpp) | Preserve challenge handling and simulator entry in Prism-owned code |
| Message decoding and reliability | [message library](E:/BoxxyViewer/indra/llmessage/CMakeLists.txt) | Document its dependencies and implement bounded message handling in Prism |
| Procedural and mesh geometry | [volume implementation](E:/BoxxyViewer/indra/llmath/llvolume.cpp) | Produce validated renderer-independent geometry and preserve format behavior |
| Primitive parameters | [primitive library](E:/BoxxyViewer/indra/llprimitive/CMakeLists.txt) | Preserve content semantics without the existing llrender dependency |
| Mesh acquisition | [mesh repository](E:/BoxxyViewer/indra/newview/llmeshrepository.cpp) | Use format knowledge while implementing scheduling against Prism's explicit ownership and budgets |
| Object update behavior | [object list](E:/BoxxyViewer/indra/newview/llviewerobjectlist.cpp) | Preserve full, compressed, cached, and terse update semantics in the new world representation |

Record reference source origins, revisions, local modifications, notices, and dependency licenses. Pin reference snapshots so tests do not silently change when the normal viewer checkout changes. Original codec code may run only as a separate, opt-in fixture oracle, never as a linked production dependency.

The first independence check must answer whether a small standalone target can authenticate or replay session data and decode representative geometry with Prism-owned code and without linking legacy viewer modules. Document the reference dependency closure and the unimplemented behavior before expanding the application.

## Implementation milestones

M1's stated offline acceptance, M2's basic live-session acceptance, M3's scoped terrain/prim acceptance and M4's supported live-mesh acceptance are satisfied locally with uncommitted work. M0's controlled baseline and matched performance comparison remain open. Each implementation change should name its milestone, acceptance evidence, and unresolved limitations.

### M0 Baseline and standalone dependency proof

Create the independent CMake project and pin the initial graphics dependencies. Establish Release builds, shader compilation, a small CPU test target, and a graphics validation configuration. Dependency source stays independent of the normal viewer's build products.

Compile a minimal executable and an independent SL geometry/session experiment. Document the reference dependency closure and the boundaries Prism must implement. Capture the baseline viewer identity and select reproducible scenes for later comparisons.

Include a crowded-scene baseline and separate avatar animation, pose/palette work, CPU deformation, render preparation, and GPU rigged passes where the baseline instrumentation permits. Record outfit complexity and visible coverage. Define the first rigged-mesh replay and parallel scheduling experiment before finalizing scene/frame ownership.

**Exit evidence:** reproducible standalone build; one decoded geometry fixture; explicit source provenance; baseline manifest and benchmark scene definitions; an instrumentation plan with matching timer meanings.

**Gate:** proceed only when the engine can remain independent of the old renderer and the proposed backend exposes the required resource and submission capabilities. Resolve the unknowns here rather than after building the application around them.

Current evidence: [dependency and independence proof](doc/m0/dependencies-and-proof.md), [baseline diagnostics](doc/performance/2026-11-03-m0-baseline.md), [candidate scenes](doc/performance/benchmark-scenes.md), and [instrumentation and avatar replay plan](doc/performance/instrumentation-and-avatar-replay.md). The baseline captures are historical diagnostics, and M0 remains open pending frozen identities, representative coverage, and the remaining gates recorded in those documents.

### M1 Offline renderer and replay foundation

Implement the window, device, swapchain, depth testing, simple shading, camera, persistent geometry, instance transforms, upload queue, and safe resource retirement. Load a saved scene without login. Add the first CPU and GPU timers and memory counters.

Exercise many unique meshes, repeated meshes, changing transforms, and asset creation/removal. Keep the initial direct submission path as a reference for later indirect submission comparisons.

Add an early avatar experiment using rigged meshes and recorded or generated poses. Compare a single-worker reference with bounded parallel pose/preparation jobs, and compare vertex and compute skinning on the same geometry and poses. Measure main/render-thread waits, worker costs, GPU costs, and memory as crowd size increases. This experiment does not require login or the complete appearance system.

**Exit evidence:** inspectable offline scene; correct resizing and normal shutdown; no known graphics validation errors; replayable stress cases; frame timing and memory reports.

**Gate:** identify the first scaling bottlenecks and set budgets from measured behavior, including avatar work. Demonstrate an effective parallel path or resolve the measured serialization before committing the engine to that ownership model. A synthetic scene is architectural evidence, not proof of superiority over the normal viewer.

M1 acceptance is satisfied locally: the user confirmed interactive camera/focus behavior; Release and graphics-validation tests cover the offline scene, resize, retirement, replay, and avatar paths; measurements identify synthetic avatar scaling and presentation constraints and establish fixture investigation budgets. See [implementation and validation](doc/m1/implementation.md), [replay measurements](doc/performance/2026-11-03-m1-replay.md), and the [presentation follow-up](doc/performance/2026-11-03-m1-presentation.md). The work is uncommitted. M0's matched baseline, production residency, representative outfits, and live-avatar acceptance remain open in their respective milestones; no general skinning or worker policy is selected from the synthetic fixture alone.

### M2 Authenticated region session

Implement login through minimal RmlUi controls, challenge/error handling, capability discovery, simulator circuit establishment, entry completion, acknowledgements, keepalives, necessary agent/camera updates, and logout. Follow the UI direction above and use the existing viewer implementation as the session behavioral reference.

Publish decoded world events through an explicit interface. Keep credentials and capability/session secrets out of saved replays and logs. The user handles authentication interaction in the application.

**Exit evidence:** login and region entry; recorded connection transitions and nonsecret counters; continued reception of updates; clean logout; repeat login; tests for timeout, rejection, and a dropped connection.

**Gate:** an authentication success response alone is not a completed live session. Confirm that the region is sending usable world data and that failures produce a recoverable application state.

**Status:** the basic live-session exit checks passed on this Windows host: two entries with sustained decoded land and capability events, followed by validated logout replies. The earlier repeat-entry queue failure and its fix remain in the [live record](doc/m2/live-burst.md). Live MFA/terms challenges, actual IME composition, and system clipboard interaction were not exercised; live-world rendering begins in M3.

### M3 Terrain and procedural world geometry

Implement region-local coordinates, object identities, parent-child relationships, full and partial updates, cached-object miss recovery, deletion, terrain decoding, and procedural prim geometry. Feed incremental changes to the offline-tested renderer.

Test a child arriving before its parent, a terse update before a full object description, duplicate updates, and deletion while work remains queued. Keep server-controlled avatar position separate from the local inspection camera.

**Exit evidence:** live terrain and prims at correct positions and scales; moving and linked objects update correctly; a saved event replay reproduces the same final world state.

**Status:** scoped acceptance is satisfied on this host. The user confirmed live terrain and ordinary prim placement, reconnect, logout, camera and focus. A captured live scene replayed to the same final state; a deterministic motion applied to its linked objects passed separately, without a live scripted-motion observation. See [M3 acceptance](doc/m3/acceptance.md) and [implementation boundaries](doc/m3/implementation.md). Mesh assets, materials, avatars and their attachments remain later work.

### M4 Streamed mesh and first live geometry deliverable

Add mesh asset requests through capabilities, header and LOD handling, decoding, request deduplication, cache keys, cancellation, and bounded GPU upload scheduling. Multiple instances share the same decoded/uploaded mesh where appropriate.

Handle late completions, missing assets, invalid data, empty cache startup, and warm cache reuse. Maintain a visible diagnostic count of unsupported or unresolved objects.

**Exit evidence:** the first deliverable described above passes in a real region; screenshots and telemetry show actual terrain, prims, and unrigged mesh; repeated load/unload activity does not cause unbounded retained memory.

**Status:** supported-scope acceptance is satisfied on this host. Three live entries displayed 216 supported mesh instances alongside terrain and prims; the user confirmed the scene and camera. Two warm reconnects reused loaded assets and each logout cleared world GPU resources. The [M4 acceptance record](doc/m4/acceptance.md) records the 1 MiB geometry limit, missing content, transport behavior and other boundaries.

**Gate:** demonstrate promising submission and streaming behavior on supported workloads. Any comparison with the normal viewer must state missing rendering work. A plain-shaded Prism scene cannot be presented as faster than a fully shaded baseline at equivalent quality.

### M5 Representative materials and GPU submission advantage

Add texture fetching/decoding and residency, face texture transforms, required legacy and PBR material behavior, alpha masking and blending, fullbright/emissive handling, and sculpted prim geometry. Add the lighting and shadows required by the selected comparison scenes. Validate material compatibility before interpreting performance.

The [dynamic sun shadows implementation](doc/dynamic-shadows.md) covers both renderer paths, dense-scene submission cost, modern engine comparisons, measurements and the later PCSS filtering path.

Implement the measured submission improvements: bindless resource selection, compact instance/material tables, visibility work, and indirect commands. Use compatible pipeline groups; retain the necessary transparency behavior. Introduce occlusion culling only with tests that catch disappearing geometry and delayed visibility after camera movement.

**Exit evidence:** representative opaque and transparent scenery renders at the declared comparison quality; paired images and workload counters establish comparable content; matched captures meet the first performance gate.

**Status:** [scoped functional acceptance is complete](doc/m5/acceptance.md), including the final live scene/UI/camera/reconnect/logout check. The room's authored overrides, material mapping, curved normals, color/data mip filtering and representative sculpt appearance have live confirmation or rendered checks. Full/adaptive replays settle at the same supported asset coverage using the hardened streaming service. Scoped lighting/HDR renders authored lights and projectors with a corrected sun/sky convention; sky-probe contents and projector ambiance retain documented differences. Optional compact/bindless/visibility/indirect drawing matches the direct validation images at both tested room views and passes update, UI, pressure and idle-retirement checks. On 2026-11-04 the user deferred benchmarking comparisons. Those remain future acceptance work, not a blocker to the functional handoff through `run-indirect.bat`; `run.bat` retains direct drawing. The [M5 implementation notes](doc/m5/implementation.md) retain the evidence and limitations. No M5 performance gate has passed.

**Gate:** stop feature expansion if the expected CPU advantage is absent or merely shifts the bottleneck into worse total frame time, stutter, or memory pressure. Diagnose the limiting stage and revise it. Do not compensate by silently reducing draw distance, LOD, texture quality, or visible content.

### M6 Avatar integration and crowded scene performance

**Status:** selected-avatar functional checks are complete following the approved [M6 avatar design](doc/m6/architecture.md). [Implementation evidence and remaining gates](doc/m6/implementation.md) cover live rigged/system avatars, appearance and animation, parallel pose evaluation, LOD/cache reuse, local constraints/look aiming, self HUD rendering/touch/hover, camera-relative locomotion and lifecycle cleanup. The user confirmed both selected outfits, incremental loading, distance transitions, accessory changes and HUD reconnect. Internal worker and vertex/compute skinning measurements are documented; broader live-crowd acceptance remains open. Cross-viewer comparisons remain separately deferred.

Integrate the early parallel avatar path with the appearance data needed for the target scenes, skeletons and shape changes, skinning, animation, attachments, baked textures, and rigged materials. Add complexity and visibility policies with equivalent settings in the baseline. Treat transparent hair and clothing as first-class performance cases.

Validate outfit replacement, attachment removal, shape/LOD changes, and disappearing avatars while jobs and GPU work are in flight. Compare parallel results with the single-worker reference using appropriate numerical tolerances. Measure synchronization and scheduling overhead alongside useful work.

**Exit evidence:** the user's selected test avatar/outfit and representative nearby avatars render and animate correctly; a deterministic animation/scene replay is available where practical; worker scaling and GPU skinning tradeoffs are documented; live crowded-scene comparisons pass visual and performance gates.

**Gate:** the crowded workload must demonstrate a meaningful end-to-end advantage with comparable avatars, outfits, animation cadence, LOD, shadows, and transparency. Lower main-thread time that merely moves the bottleneck into worker waits, GPU work, memory traffic, or extra frame latency does not pass. Scenery-only results cannot establish that Prism is a faster general SL viewer or justify a broad advanced-effects program.

The 2026-11-05 foundation pass implements projected avatar mesh/texture demand and bounded automatic pose scheduling, and measures real-content vertex/compute skinning. See [current implementation](doc/m6/implementation.md#avatar-scaling-foundations) and [local measurements](doc/performance/2026-11-05-m6-foundations.md). On 2026-11-06 the user included animation/HUD expansion in closeout: authored local constraints, receive-only head/eye look targets, optional target display (off by default), and self HUD rendering/touch/hover are implemented, with scoped automated and live acceptance recorded. Prism sends no look-at targets or bone/IK results. These local controls do not close the broader live-crowd or separately deferred cross-viewer gate above.

#### M6.2a Basic character locomotion (user-added submilestone)

Build a separate C++ character-controller module with camera-relative WASD walking, avatar facing toward travel, and a player-follow camera rotated by left-click dragging over the scene. A press over UI belongs to the UI, while a scene-started camera drag can continue across UI. Preserve ordinary UI clicks and text entry. The simulator owns movement speed, physics and collisions; input is delivered through AgentUpdate rather than moving only the rendered avatar. The avatar and follow camera consume the same timestamped root pose. Focus loss, minimization, stalled input, logout and reconnect must stop or reset controls safely.

Acceptance: CPU direction/orbit/timing tests, mock-simulator movement/release/heartbeat checks, hidden UI capture checks, and a live walk/orbit/focus/reconnect check. Running/jumping/flying, camera collision and region crossings are separate follow-ups. Implementation and automated checks pass (53 CPU tests and four UI/avatar graphics checks in both configurations). Live walking/orbit/focus and logout cleanup are confirmed. Revised UI input priority passes both window-test paths in Release and validation; the user confirmed live UI priority, movement and reconnect on November 5.

### M7 Advanced graphics built on measured headroom

Add correct motion vectors and temporal history management before relying on TAA, temporal upscaling, accumulated GI, or denoising. Include skinned motion, newly visible geometry, material changes, LOD transitions, and region changes in history validity tests.

Build the requested features in independently measurable increments: TAA and upscaler integration, SSGI with an explicit off-screen fallback strategy, volumetric fog, and optional selective ray-traced effects. Temporal upscaling normally replaces the TAA resolve rather than stacking two complete temporal resolves.

Choose each feature's quality and cost budget before implementing its full version. Measure whole-frame incremental cost as well as its GPU stages. Ray tracing needs separate budgets for acceleration-structure storage, construction, updates, tracing, and denoising, including deforming avatars.

**Exit evidence:** matching before/after images, temporal stability checks, bounded memory, repeatable timings, and a maintained performance advantage at the agreed comparison preset. Report a higher-quality showcase preset separately from the comparable-performance preset.

## Performance contract

### Baseline identity

The initial meaning of normal viewer is the stable Boxxy Release executable:

E:\BoxxyViewer\build-vc170-64\newview\Release\secondlife-bin.exe

Use the existing build convention when a baseline rebuild is needed: cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2.

The baseline must be frozen for each comparison series. Record the executable SHA-256, source revision and dirty state, relevant source snapshot or patch identity, shader identity, build configuration, settings, driver, hardware, and capture metadata. The normal checkout currently contains uncommitted work, so its Git commit alone does not identify the executable. No baseline is frozen by this plan.

Do not use a lighting worktree executable as the normal-viewer baseline. Additional comparisons against an official or other viewer can be added under their own identities; they must not silently replace the primary baseline.

Prism performance captures also use Release builds. Graphics validation and expensive diagnostic checks run separately unless their overhead is intentionally matched and reported.

### Comparison levels

| Level | What it establishes | What it cannot establish |
| --- | --- | --- |
| CPU tests and synthetic render replay | Correctness, scaling, isolated costs, regressions within Prism | A general speed advantage over an existing viewer |
| Matched supported scene or subsystem | An advantage for the named content, effects, and work that both implementations actually perform | A claim about omitted avatars, materials, effects, or other viewer work |
| Representative live and replay suite | End-to-end advantage across the declared viewer workloads, with image and behavior checks | Unmeasured hardware, every SL region, or universal speedup |

If equivalent work cannot be configured in the baseline, label the result as an internal measurement and leave the comparison gate open. Record visible mesh and instance counts, LODs, triangle counts, material categories, texture residency/quality, avatar coverage, lights, and shadow settings where available. Counters support image inspection; different culling implementations need not produce identical draw counts.

### Initial acceptance targets

The following are **proposed engineering thresholds**, not measured outcomes or promises. Establish the scene set and baseline variability in M0, then freeze the thresholds before optimization comparisons. Any revision must include its reason in the decision log; do not lower a threshold after seeing a failing result merely to declare success.

- **Primary target:** at least 25 percent lower median end-to-end frame interval in each designated draw-call-heavy reference scene at comparable content and visual quality. This is a frame-time reduction, not a 25 percent FPS increase.
- **Submission target:** at least 50 percent lower CPU render-submission time in the designated CPU-submission-limited case, using comparable timer boundaries. This supports the architectural claim but cannot substitute for the whole-frame target.
- **Avatar target:** apply the proposed 25 percent whole-frame reduction target to the designated avatar-heavy reference scene as well. Demonstrate effective parallel processing across the agreed crowd-size range and record its saturation point. Do not claim a win by omitting attachments, simplifying skinning, reducing animation frequency, substituting more impostors, or hiding expensive avatars relative to the baseline.
- **Tail behavior:** p95 and p99 frame intervals must not show a repeatable material regression. Begin with a 5 percent investigation threshold and use baseline variability to judge smaller differences. An unresolved repeatable regression blocks the gate.
- **Coverage:** no material end-to-end regression in the other declared reference scenes. Include a GPU-limited scene so improvement in CPU submission cannot conceal worse GPU work.
- **Streaming:** measure empty-cache arrival and warm revisits separately. Preserve camera responsiveness, asset completeness, and resident quality while improving or matching the declared streaming budgets.
- **Memory:** remain within explicit system-memory, VRAM, staging, and queue budgets established for the target device. Repeated scene loading and unloading must settle rather than accumulate resources. Any increase over baseline must be quantified and justified; paging or stutter is not an acceptable trade for a higher average FPS.

For a metric where lower is better, report improvement as (baseline - Prism) / baseline multiplied by 100 percent. Use per-run statistics and paired comparisons; do not hide variation by pooling all frames from different runs into one number.

Passing one scene does not pass the suite. Missing data, unsupported content, or unmatched quality leaves the applicable gate unresolved.

### Reference workloads

1. Dense scenery with many unique small meshes and materials, stressing CPU submission and state changes.
2. Moving and linked objects with mostly unchanged geometry, stressing incremental updates and invalidation.
3. Transparent foliage and layered surfaces, stressing overdraw and ordering.
4. A textured scene at a GPU-limited resolution, stressing shading and memory bandwidth.
5. Empty-cache arrival, a warm revisit, and repeated scene/resource turnover, stressing streaming and residency.
6. An avatar scaling suite with complex mesh bodies, layered rigged clothing, attachments, and transparent hair. Record the normal-viewer crowded baseline in M0, exercise increasing crowd sizes through offline poses in M1, and complete matched live comparisons in M6. Include both repeated and varied outfits, outfit changes, and multiple shadow/reflection passes.

A small empty region is useful for smoke testing but is insufficient to justify the rewrite. Synthetic scale tests complement real scenes; they do not replace them.

### Capture method

Use the existing [viewer MCP measurement procedure](E:/BoxxyViewer/doc/viewer-mcp.md) for the normal viewer. Launch its explicit executable through prism-viewer, use remembered login, and record the actual build identity. Prism will need its own compatible diagnostics/control integration; the existing bridge does not automatically control the new engine.

For controlled lighting captures, use environment_set("midday"), verify the returned sky is Deterministic Midday 2, and verify capture start/end sky metadata. Reapply after restarts. Restore the original environment with environment_set("restore") when finished. Match the effective lighting in Prism; an unmatched sky leaves a lighting comparison unresolved.

Save the original camera and any settings before changing them. Match viewport and internal render dimensions, camera pose and field of view, draw distance, LOD, textures, shadows, effects, and avatar settings. Record VSync, frame caps, background throttling, and power state. Restore temporary changes afterward. A direct capture must not silently change camera or graphics settings.

Use an initial protocol of at least five paired captures per case, alternating order. For steady-state tests, allow asset and shader work to settle, then warm up at least 300 frames and capture 1000 frames per run. Increase warmup or sample counts when the workload remains unstable. Use explicit empty/warm cache procedures for streaming tests; do not warm away the behavior being measured. Run competing viewers sequentially so they do not contend for the GPU or memory. Live changes in population or scene content can invalidate a pair.

Report median, p95, and p99 frame interval; CPU submission and relevant CPU stages; GPU execution intervals; memory and residency; queue depth and work/byte counts; and streaming completion criteria. Preserve raw samples and paired screenshots. Short captures establish integration only.

For avatar captures, also record visible/full-detail/impostor counts, rigged vertices and meshes, material sections, pose updates, palette builds/cache hits, deformation passes, upload bytes, worker occupancy, job overhead, critical-path waits, and pose-to-presentation latency where measurable. Report worker execution separately from elapsed frame time; summed CPU work across workers is not frame time. Match timer coverage to the baseline, whose main-thread scopes alone cannot account for all Prism worker work.

Keep timer meanings consistent. The current baseline's GPU frame scope excludes presentation and some later work, while frame interval includes pacing and other application work. CPU and GPU execution overlap; do not add them to derive frame time. GPU scopes are inclusive and must not be summed with their children. A dedicated Prism render thread changes attribution, so compare equivalent boundaries and total frame intervals rather than assuming matching labels imply matching work.

### Evidence and stop conditions

Store every measurement session under E:\Prism\doc\performance with a dated Markdown report and links to raw artifacts. Include build identity, scene/camera, settings, effective sky, feature coverage, warmup/sample counts, repeated results, images, memory observations, and comparison limitations.

When a gate fails, record the bottleneck and choose a concrete response: remove avoidable work, improve data layout, change scheduling, reduce unnecessary synchronization, revise the abstraction boundary, or reconsider the backend. Re-run the affected matched cases after the change.

If repeated controlled comparisons show no credible path to a meaningful advantage, recommend stopping or redirecting the rewrite. Continuing to add features is not a substitute for satisfying the project's purpose. Keep the gate failed until evidence changes it.

## Testing and Codex work discipline

Use tests that exercise failure-prone behavior and module boundaries. Avoid tests that merely mirror implementation details or inflate coverage statistics.

- CPU fixtures cover object lifetimes, parent transforms, update variants, terrain/mesh decoding, malformed input limits, and geometry equivalence.
- Replay cases control event ordering, clocks, asset completions, cancellation, and region/session generations. Remove credentials, session tokens, capability secrets, and unnecessary personal data from fixtures.
- Renderer cases cover known geometry, depth, transforms, winding, materials, transparency, resource retirement, resizing, and later temporal history. Use graphics validation separately from Release performance measurements.
- Avatar cases compare single-worker and parallel pose results, CPU/reference and GPU deformation, valid palette reuse, animated bounds, shape/LOD changes, outfit changes during in-flight work, and current/previous pose consistency. Stress tests must detect races, stale attachment data, and resources retained after avatar removal.
- Integration cases cover login, reconnect/retry behavior within supported scope, an empty cache, a warm cache, live updates, shutdown, and cleanup after failure.
- Performance cases are reproducible and run on identified hardware. A unit test pass or a successful build never substitutes for a performance result.

Each Codex implementation task should be bounded by an observable result, identify the modules affected, and finish with the smallest meaningful validation. Keep functional fixes separate from unrelated refactors. Record what changed, why, evidence, and remaining limits.

Do not construct the entire engine in one large unvalidated change. Preserve a working build and replay at each milestone. Update this plan and a concise feature inventory as features become available; mark incomplete or uncommitted implementation as in progress. Reviews must accurately state whether they were self-reviews or independent reviews.

## Initial work queue

- [x] Establish the independent Prism project and build layout.
- [ ] Record a reproducible normal-viewer baseline identity and select reference scenes.
- [ ] Profile a complex-avatar baseline and define crowd scaling, pose, skinning, and synchronization budgets.
- [x] Validate NVRHI, DXC, and the D3D12 device with direct and indirect compute on the target machine; M1 also exercises drawing and resource lifetime.
- [x] Implement one independent geometry decoder against a pinned reference oracle and document its boundary.
- [x] Document the session/login reference dependencies and required independent adaptations; M2's basic live-session exit checks pass on this host.
- [x] Build the offline renderer and first deterministic scene replay. The [M1 notes](doc/m1/implementation.md) record local checks and later production limits.
- [ ] Integrate RmlUi and validate the glass-panel, animation, text-input, and hot-reload proof. The [local proof](doc/m2/implementation.md), [cost sample](doc/m2/ui-cost.md), and live login pass; actual IME composition and system clipboard interaction remain unverified.
- [x] Prototype parallel avatar processing and compare vertex versus compute skinning with rigged-mesh replays. [Measurements](doc/performance/2026-11-03-m1-replay.md) use two synthetic outfits; general scheduling and representative live-content decisions remain open.
- [x] Implement the authenticated region session. Two live entries, sustained decoded updates, and confirmed logouts passed after the [burst fix](doc/m2/live-burst.md); live MFA/terms challenges remain unverified.
- [x] Render terrain and supported procedural prims from live updates. The [M3 acceptance record](doc/m3/acceptance.md) distinguishes live static placement from the captured-scene motion regression.
- [x] Stream and render supported unrigged meshes with bounded resource use. The [M4 record](doc/m4/acceptance.md) includes the seven over-limit assets and warm-cache behavior.
- [x] Validate the first live geometry deliverable within the declared supported scope and publish its remaining limitations.
- [ ] Establish matched scenery quality and pass the first performance gate.
- [ ] Add representative avatars and pass the crowded-scene gate.
- [ ] Expand advanced graphics only while preserving measured performance headroom.

## Decisions and unresolved gates

| Item | Current state | Resolution point |
| --- | --- | --- |
| C++ custom engine with owned rendering architecture | Selected direction | Preserve throughout implementation |
| Clean, modular, testable, and above all performant | Governing requirement | Every milestone and performance gate |
| Parallel avatar processing and efficient skinning | Synthetic M1 prototype measured; general scheduling, representative outfits, and live performance unproven | Representative and live acceptance in M6 |
| Existing SL code as behavioral reference and opt-in test oracle only | Selected; no legacy production linkage | Preserve throughout implementation |
| NVRHI with D3D12 first | Offline drawing, presentation, frame-slot fencing, resize, and bounded retirement exercised; production residency and wider hardware unproven | Production content and broader hardware validation |
| RmlUi frontend with hot reload, glass, and animation | Local first proof, bounded cost sample, and live login pass; actual IME/clipboard and live challenges unverified | Later UI coverage |
| Independent session and geometry proof | Basic live session, scoped terrain/prim and supported mesh acceptance pass on this host; broader compatibility remains unproven | Broader live content and M0 comparison |
| First live geometry deliverable | Supported one-region terrain, prim and unrigged mesh scene passes locally; M5's larger mesh limit showed no oversized assets in the first material scene. One malformed-UV face has finite fallback geometry but unsupported texturing. | M5 content and matched quality |
| Numeric performance thresholds | Proposed defaults | Freeze after M0 baseline characterization |
| Matched scenery advantage | Unproven | M5 |
| Avatar and crowded-scene advantage | Unproven | M6 |
| Advanced graphics budgets | Unset | Define before each M7 feature |
| Linux/Vulkan validation and macOS scope | Deferred | After the primary backend is proven |

### History

2026-11-03: Established this plan from the viewer architecture discussion. No implementation, benchmark, or performance gate is marked complete.

2026-11-03: Elevated complex avatar rendering and skinning to a primary performance requirement. Added early parallel-processing and GPU-skinning experiments, correctness tests, and an explicit crowded-scene performance target.

2026-11-03: M0 implementation started. Prism owns its production protocol and geometry code; the old viewer is a behavioral reference and opt-in fixture oracle. The initial build, synthetic terrain replay, and D3D12 compute proofs pass. Performance, live session, drawing, and full content gates remain open.

2026-11-03: Selected RmlUi for future UI work. Recorded development hot reload, semitransparent/glass blur, animations, explicit UI-state preservation, and a measured first UI proof. No UI implementation is claimed.

2026-11-03: Started M1 with an inspectable offline scene and synthetic avatar replay. Release and validation checks pass; the first internal measurements identify small-crowd scheduling overhead and presentation pacing variability. M0's controlled baseline, M1's remaining acceptance checks, and all matched viewer performance claims remain open.

2026-11-03: Completed M1's stated offline acceptance locally. The user confirmed camera/focus behavior and removed an existing 118 FPS global driver cap after read-only diagnosis. Repeated captures exercise both interval-zero tearing modes and the avatar paths; DXGI process-memory sampling and fixture budgets are recorded. Work remains uncommitted, and M0's controlled baseline and later live/matched performance gates remain open.

2026-11-03: At the initial M2 checkpoint, RmlUi settings/login and local protocol, capability, cancellation, and mock-simulator checks were in place; the live checks were still open.

2026-11-03: One live session received decoded terrain and capability events for over 105 seconds and received a validated logout reply. Two repeat entries failed during a terrain burst at the previous queue limit. The first bounded capacity fix passed a paused-consumer regression; repeat live verification was still open at that checkpoint.

2026-11-03: M2's basic live-session exit checks passed on the target Windows host after the burst fix. Two entries in one application instance received sustained land and capability updates and ended with validated logout replies. Live MFA/terms challenges, actual IME composition, system clipboard interaction, live-world rendering, and matched performance comparisons remain open.

2026-11-03: Added optional remembered login using the current Windows user's Credential Manager, with explicit login, online-only saving, deletion on uncheck, and isolated synthetic tests. The storage feature has not been exercised with a live account; prior live evidence remains tied to its archived build.

2026-11-03: Completed M3's scoped terrain and procedural-prim acceptance locally. Two live entries and logouts, a recorded scene replay, linked-object motion applied offline to that capture, and the user's camera/focus check are recorded in [M3 acceptance](doc/m3/acceptance.md). M4 assets/materials, live scripted-motion coverage and M0's matched baseline remain open.

2026-11-03: Completed M4's supported live-mesh acceptance locally. Three entries displayed supported meshes with terrain and prims; warm reconnects reused the decoded cache and logout cleared world resources. The [acceptance record](doc/m4/acceptance.md) documents seven oversized assets, transport, testing and measurement limits. Textures, materials, avatars and matched viewer performance remain open.

2026-11-06: Replaced fixed runtime asset/cache/queue byte ceilings with a shared RAM policy that uses physical and commit headroom, idle trimming and retryable pressure. GPU residency, index pages and retirement follow DXGI budgets; slot capacity scales with VRAM. See [the memory policy and retained-limit audit](doc/memory-budgets.md). Input validation, execution bounds and disk/diagnostic limits remain explicit. All 100 validation checks have passed across the suite and an isolated UI rerun; live crowd convergence remains open.
