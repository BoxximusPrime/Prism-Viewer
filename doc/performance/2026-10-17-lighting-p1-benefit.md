# P1 receiver-benefit scoring comparison — 2026-10-17

Status: native validation, final Release and bounded live comparison complete. Lighting worktree only, uncommitted; self-review, separate reviewer paused.

## Policy under comparison

Production selection stays projected-area plus 1.25 resident retention, with the existing time-only transitions and two physical slots. Capture-only evidence estimates normalized projected receiver/radial-box intersection coverage, bounded linear peak RGB and Rec.709 luminance, and the existing SL distance attenuation. Strengths clamp to [0,1]; SL attenuation is [0,2]. The same falloff helper now serves alpha ranking and comparison, preserving the existing formula. Projector half-space rejection reuses the existing projection matrix; it rejects wholly outside boxes but does not tightly clip intersecting boxes. Near-plane/camera-inside intersections conservatively receive full viewport coverage after homogeneous rejection. An offscreen emitter can still illuminate visible bounds.

Alpha/glTF use the actual shared receiver bounds; fog uses enclosing rotated-volume AABBs. Opaque and ground fog have no trustworthy receiver location here and use explicit radial-bound fallbacks with maximum possible attenuation. Hardware fallback uses available bounds or marks them missing. Coverage is a proxy, not actual surface visibility or the fraction of illumination that would be shadowed. No depth readback, cookie sampling, occlusion guess, server edits or new author settings.

The offline comparator takes maximum contribution over receiver rows, preventing duplicates/overlap from inflating benefit; disjoint surfaces are consequently underestimated. It applies a one-screen-pixel coverage floor and the same 1.25 residency factor, sorts by score then UUID, and reports both strength variants, known-bound-only peak ranking, fallback dependence and omissions. The comparison is a one-frame counterfactual using actual baseline residents, not a simulation of long-term alternative ownership.

## Validation

Native estimator fixtures cover bright/dim and saturated colors, finite/bounded strengths, radius/falloff invalidity, offscreen emitters, camera/near-plane cases, view/projector rejection and distance attenuation. Offline fixtures cover divergent peak/luminance choices, duplicate invariance, missing/truncated evidence and invalid numbers. Existing alpha selector passes 5,000 mixed-light brute-force comparisons plus 1,000 GLM transform checks. Production extraction passes shadow eligibility/fades, capture serializer/bounds, receiver bounds/fog, hardware admission and scheduling checks.

Evidence collection is limited to measured main-view shadow diagnostics, 128 rows/frame and 4,096 rows/capture with an independent budget. Truncation increments explicit omission counters and invalidates that frame's comparison. Probe/post-main and inactive capture checks pass. Release compilation caught an ambiguous initializer-list Bounds::include overload and LLColor3 lacking const indexing; explicit Vec3 and the existing mV channel storage fix both. No class-layout change in this checkpoint, so the failed build does not require class-layout object/PCH invalidation.

## Live evidence and decision

Release command: `cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2`. [Successful build log](../../output/lighting-benefit-2026-10-17/build-verified.log); final executable SHA256 `0B0D2B1F57CD6D79DBBBB4E7C21199A846179FC20A252CCBA74387DC9AF96BBE`, Release 0.10.0.54546. The lighting-bound MCP SDK runner launched/remembered-login and controlled all environment, camera and settings; no desktop input. The exposed Codex namespace still referenced the normal checkout, so this used the lighting server directly through MCP.

Brianconnais, 1008x699 viewport, fixed `Deterministic Midday 2` verified at both endpoints of every capture. Original skybox pose: global (289292.792707,278771.822876,1367.813232), forward (-0.008852,-0.975981,-0.217675); platform base (289293.521574,278766.805313,3005.325195), forward (-0.032669,0.381894,-0.923629); FOV 60. West pose moves six metres and looks at the same target. Motion replay uses 24 quarter-metre steps every three measured frames, from frame 15 through 84. [Exact session plan](../../output/lighting-benefit-2026-10-17/plan.json), [session log](../../output/lighting-benefit-2026-10-17/session.log), [original settings](../../output/lighting-benefit-2026-10-17/original-settings.json).

Baseline: shadow detail 2, resolution scale 2, PCSS on, alpha projectors/receivers on, ground fog on, volume fog off, SSS on, hair off. MaxFPS temporarily 60. Variants: local-light caps 0/1/2/4096, alpha receiver selection disabled (hardware fallback), volume+ground fog enabled, volume fog with ground fog disabled. Fog lighting retains its existing setting; evidence confirms lit-volume admission. Camera/settings restored between relevant variants. These are functional smoke tests, not optimization measurements: another game may compete for resources, no repeated performance comparison, GPU scopes inclusive.

Warmup/sample frames: skybox 1200/60; each cap 60/30; hardware 120/60; each fog variant 120/60; platform 600/60; motion 120/120; west 120/60; returned skybox 120/60. Twelve captures / 660 frames. Seven native suites passed: benefit estimator, offline comparison, alpha selection, capture CPU/serialization, no-shadow/transition, receiver admission and hardware admission. The comparator additionally gained a regression for LLSD null arrays in zero-light frames after the first live analysis exposed that serialization case.

| Capture | Frames (complete) | Peak set differs | Luminance set differs | Metrics disagree | Fallback affects peak set | Raw artifact |
|---|---:|---:|---:|---:|---:|---|
| skybox | 60 (60) | 60 | 60 | 0 | 60 | [JSON](../../.logs/viewer-mcp/20261018T002443Z-profile-e194e393.json) |
| cap0 | 30 (30) | 0 | 0 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T002446Z-profile-cab4183f.json) |
| cap1 | 30 (30) | 30 | 30 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T002449Z-profile-edc45cc2.json) |
| cap2 | 30 (30) | 30 | 30 | 0 | 0 | [JSON](../../.logs/viewer-mcp/20261018T002451Z-profile-da8d4037.json) |
| cap4096 | 30 (30) | 30 | 30 | 0 | 30 | [JSON](../../.logs/viewer-mcp/20261018T002454Z-profile-d97ad1d6.json) |
| hardware | 60 (60) | 60 | 60 | 0 | 60 | [JSON](../../.logs/viewer-mcp/20261018T002458Z-profile-a0d8d69f.json) |
| fog-ground | 60 (60) | 60 | 60 | 0 | 60 | [JSON](../../.logs/viewer-mcp/20261018T002502Z-profile-a813b567.json) |
| fog-volume-only | 60 (60) | 60 | 60 | 0 | 60 | [JSON](../../.logs/viewer-mcp/20261018T002506Z-profile-e0b2de08.json) |
| platform | 60 (60) | 0 | 0 | 0 | 60 | [JSON](../../.logs/viewer-mcp/20261018T002518Z-profile-f93f9f21.json) |
| motion | 120 (120) | 1 | 99 | 99 | 120 | [JSON](../../.logs/viewer-mcp/20261018T002524Z-profile-551cb1a8.json) |
| west | 60 (60) | 0 | 60 | 60 | 60 | [JSON](../../.logs/viewer-mcp/20261018T002527Z-profile-665b87ef.json) |
| skybox-return | 60 (60) | 60 | 60 | 0 | 60 | [JSON](../../.logs/viewer-mcp/20261018T002531Z-profile-ce3c9768.json) |

Totals: 660/660 complete frames, no invalid or dropped comparison evidence. Peak changes the selected set in 391 frames, luminance in 549; they disagree in 159. Fallbacks affect the peak set in 570 frames (including cases where all known-bound-only scores are absent). These counts are correlated frames, not independent quality trials. [Per-frame scores/comparisons](../../output/lighting-benefit-2026-10-17/comparison.json), [shadow invariant validation](../../output/lighting-benefit-2026-10-17/validation.json). All existing invariant checks pass, including 1,158 adjacent same-owner fade recurrences; no main/probe mutation, admission misses/unknowns, invalid sampling or ranking changes under the production policy.

Concrete finding: at the skybox baseline, source `668d721f-4b8f-a328-f354-055284830268` has retained peak benefit 1.254902 with fallback evidence, versus 0.008465 from known alpha bounds (~148x). That does not prove the fallback is wrong: opaque/fog receivers are absent from the known-only estimate. It proves that the data cannot establish a receiver-benefit improvement. At the west platform, all three candidates have only opaque fallback evidence and near-plane/full-viewport coverage. Peak retains the current pair; luminance replaces one source. This is real saturated-projector disagreement, not evidence that either alternative is visually superior.

Decision: **do not enable receiver-benefit scoring yet**. Keep projected-area plus retention as the default. First obtain useful opaque/ground-fog evidence, tighten beam/view clipping, and define how unknown coverage participates without being mistaken for measured full-screen benefit. Do not compensate for missing data by arbitrary multipliers. The implementation plan records this architecture work and the next comparison gates.

Screenshots from [skybox](../../output/lighting-benefit-2026-10-17/skybox-image.json), [platform](../../output/lighting-benefit-2026-10-17/platform-image.json) and [west view](../../output/lighting-benefit-2026-10-17/west-image.json) were saved; skybox and west inspected. No alternative score was rendered, so no claim of improved visual quality. Current material/scene appearance remained recognizable; this is not pixel-equivalence validation.

Restoration verified: all 152 effective graphics values exactly match originals; camera position matches, forward/up within 1e-5 and FOV unchanged, unlocked; original Shared Environment selected, no local override/pending load. Viewer remains logged in. This session exercised camera transitions, not another actual avatar teleport.

Remaining limits: no known opaque receiver coverage, coarse-volume bounds do not integrate fog density/transmittance, max aggregation undercounts disjoint surfaces, near-plane fallback can overestimate, and alternative-score residency feedback was not simulated. Dedicated glTF/Linden-tree live coverage remains waived, not passed. No variable-capacity storage, cache activation or performance claim. Separate reviewer remains paused; this is self-review.
