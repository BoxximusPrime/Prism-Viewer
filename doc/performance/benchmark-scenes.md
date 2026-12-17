# Benchmark scene definitions

Status: M0 candidate definitions. No scene is yet frozen for an acceptance comparison. The [initial evidence report](2026-11-03-m0-baseline.md) records what is currently measured.

The old viewer supplies protocol/content behavior and a performance baseline. Prism chooses its own world representation, scheduling and rendering algorithms. Equivalent visible content and behavior are required; matching internal draw counts, pass organization or legacy bottlenecks is not.

## Common capture contract

Before accepting a scene, record the executable and runtime shader identities, effective settings, camera/region, viewport and internal resolution, sky, driver, power mode and content coverage. Save original settings/camera/environment and restore after testing. Use `Deterministic Midday 2` for lighting comparisons; verify both endpoints. Run viewers sequentially. Do not silently disable effects or reduce avatar detail to obtain a match.

For steady-state cases, settle loading, warm up at least 300 frames, collect 1000 frames, and repeat at least five times. Once Prism supports the case, use five alternating baseline/Prism pairs. Report median/p95/p99 per run and variation between runs. Unmatched content or a changing crowd invalidates a pair. Streaming cases use the explicit cache procedure below instead of warming away arrival work.

Historical seeds use 3440×1369 viewport, 3440×1316 internal rendering, 60-degree vertical field of view and 128 m draw distance. Their actual settings are saved in the evidence JSON. These are starting values, not a permanent hardware or UI requirement.

| ID | Workload and selected candidate | Replay/control | Required evidence and unresolved selection |
| --- | --- | --- | --- |
| S1 | Dense meshes/materials: ORKOT/FAVWAY event area | Start from [saved pose](artifacts/2026-11-03-m0/orkot-return-b-candidate-camera.json), then validate a fixed pose and a fixed sweep | Mesh/instance/material counts, residency, CPU preparation/submission, GPU stages, image coverage. Must demonstrate actual CPU submission limitation before naming it the submission gate. |
| S2 | Moving linked objects and lifecycle | Deterministic offline replay in M1: spawn parent/child, move parent, update material, delete child while its asset finishes, reuse local ID with a new generation | Golden transforms, incremental upload bytes, no stale resurrection, bounded memory after repeated cycles. Live location not selected; synthetic evidence cannot establish SL speedup. |
| S3 | Transparency and layered surfaces | Fixed camera through foliage plus transparent layered clothing/hair | Freeze a real scene after initial inspection. Record alpha categories, covered pixels/paired images, sorting behavior and GPU overdraw cost. Crowd views alone do not isolate this workload. |
| S4 | GPU-limited textured scene | S1 candidate at higher internal resolution only if measurements prove GPU limitation | Keep material/texture/shadow quality comparable. Record total frame interval, GPU intervals and VRAM. Resolution changes are separate cases. Scene and resolution remain open. |
| S5 | Empty cache, warm return, repeated turnover | Designate a dedicated disposable Prism cache; preserve the user's ordinary viewer cache. Use a separately configured baseline cache for comparison. Enter S1, follow a saved sweep, leave, repeat | Record cache identity/state, requested/completed/unsupported content, pending and in-flight bytes, arrival-to-completeness, input latency, frame tails, post-unload residency. Do not count incomplete arrival as faster rendering. No cache was cleared in M0. |
| S6 | Crowded avatars: Mystic Harbor club | Begin with [entrance pose](artifacts/2026-11-03-m0/club-settled-candidate-camera.json); [later pose](artifacts/2026-11-03-m0/club-later-a-candidate-camera.json) is a separate case | Record actual visible/full-detail/impostor counts, outfit geometry/material/binding hashes, pose cadence, attachments and shadow/reflection coverage. Crowd population and outfits are not frozen. Existing screenshots have incomplete-looking surfaces and are diagnostic only. |

## Crowd scaling and reproducibility

M1's deterministic suite uses 1, 8, 16, 32 and 64 avatars, with repeated-outfit and varied-outfit cases. Add 128 only if the target device can sustain the declared memory budget. Each population uses fixed animation timestamps and seeds, identical camera/frustum and geometry across serial/parallel and vertex/compute variants. Keep mesh count, triangle count, rigged vertex count, binding count, material count, transparent coverage and updated poses in the result metadata.

Use original synthetic rigged assets for the first architectural experiment. Their provenance and expected transforms must be reviewable. They cannot stand in for actual complex SL outfit compatibility. Later add permitted saved outfit fixtures and a controlled live population; do not export credentials, capabilities or personal avatar identifiers into fixtures. Bindings and LODs must vary, rather than merely duplicating one cheap mesh.

## Acceptance status

The implementation plan's 25% median frame-interval and 50% submission reductions remain proposed thresholds. Freeze them only after baseline variability and coverage are established, before optimization comparisons. A 5% tail regression triggers investigation. No scene in this file is currently accepted, and none authorizes a general performance claim.
