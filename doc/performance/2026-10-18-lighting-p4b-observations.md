# P4b projector input observations - 2026-10-18

Status: first diagnostic milestone validated, uncommitted. P4b completion and P4c reuse remain open.

## Scope and architecture

The existing slot owns a bounded diagnostic record, published after fresh ordinary shadow submission. Exact numeric comparisons cover owner UUID, resource generation/backend/layer/side, light view/projection, global agent origin and prepared batch metadata (draw ranges, matrices, alpha mode/cutoff, rigged/hair classification and pass counts). Maximum 2,048 batch records per slot. No cross-frame drawable or buffer pointers are retained.

Snapshots/probes/focused skin or hair captures cannot replace the main-view record. Missing preparation cannot publish; nonfinite input, overflow and observation gaps suppress unchanged observations. Counters distinguish reasons. `RenderProjectorCacheDiagnostics` defaults false and is session-only. No changes to shadow selection, fresh-depth validity, raster submission or receiver sampling. `cache_reusable` is always false.

This census does not establish a complete caster manifest: geometry and alpha-content publication revisions, validated lifetimes, actual pool/direct-glTF submissions, deformation/policy and late changes remain unknown. It must not be interpreted as a cache hit rate. Next P4b work must add those contracts and forced-refresh depth/receiver comparisons before P4c skips any work.

## Validation

Focused production-header tests cover equality, tiny projection changes, owner/storage/origin changes, batch changes, gaps, stale preparation, overflow and nonfinite data. Existing lifecycle/eligibility/time-fade/0-8 tests pass. The first Release compile caught the Windows OVERFLOW macro collision; renamed to BATCH_LIMIT, tested with that macro present, and discarded affected target objects/PCH before rebuilding.

Logs: [diagnostics](../../output/p4b-diagnostics-test.log), [lifecycle](../../output/p4b-lifecycle-test.log), [Release](../../output/p4b-build.log). Release build passes.

## Measurement limits

User reports about 70 FPS versus 120 FPS in the skybox. This session uses the saved Brianconnais platform camera at roughly 3000 m, 3440x1369, fixed Midday; it does not measure that skybox regression. Concurrent gaming can confound timings. No optimization or FPS gain is expected from diagnostic-only work.

## Live evidence and restoration

Release executable SHA256: `6b8d18823fd46e545878d4bc4c949de041bdd4c0b50b6ad2a0c8c642ec8a57d5`. RTX 5090; fixed `Deterministic Midday 2` verified in every capture. Saved camera: [original pose](../../output/lighting-p3-foundation-2026-10-17/p4b-original-camera.json). [Analysis with raw capture paths](../../output/lighting-p3-foundation-2026-10-17/p4b-analysis.json), [exact MCP sequence](../../output/lighting-p3-foundation-2026-10-17/p4b-live-plan.json).

Seven functional captures total 1,110 detailed frames: six at 240 warmup/180 measured, plus the deliberate observation-off gap at 30/30. They cover two-slot off/on, resolution replacement (3440 to 1024; 512 MiB allowance), observation interruption/re-enable, one-metre camera translation and return, then eight-slot capacity with seven occupied maps. In every sample, occupied maps are freshly rendered and sampleable with matching owner/frame/resource; zero admission misses or duplicate owners. Slot observations match at end-of-render and end-of-views. All enabled occupied observations are current; none claim reusable depth.

Storage counters record replacement, and the deliberate gap increments gap counts. Screenshot processing also causes a conservative gap/storage observation. No overflow or nonfinite inputs were seen (those are native-test cases). Maximum census size is 210 batches per map, including about 200 marked rigged. All 2,700 enabled occupied-slot observations report changed prepared metadata. This is not a cache hit-rate estimate: prepared membership is conservative and incomplete, and the changing field is not isolated by this aggregate comparison. Native tests cover owner/origin changes; no live source edits or teleport/origin shift were performed.

[Diagnostics off screenshot](../../.logs/viewer-mcp/20261018T153239Z-p4b-off-9105580d.png) and [on screenshot](../../.logs/viewer-mcp/20261018T153245Z-p4b-on-f3b3ac8c.png) retain platform/projector appearance. Avatar texture loading differs, so these are visual smoke checks, not pixel-exact depth or receiver comparisons.

## Diagnostic overhead

Eight-slot capacity, seven occupied maps, 1024-square depth, 512 MiB allowance, unchanged camera/viewport/Midday. Detailed shadow serialization disabled for both states. Order off/on/on/off, each 360 warmup + 600 samples (2,400 total).

| Capture | Frame interval mean ms | GPU frame mean ms | Observation-copy CPU mean ms |
| --- | ---: | ---: | ---: |
| Off 1 | 8.613 | 8.073 | 0 |
| On 1 | 8.923 | 8.327 | 0.168 |
| On 2 | 9.202 | 8.494 | 0.172 |
| Off 2 | 8.708 | 8.150 | 0 |

Off/on frame means are 8.660/9.063 ms. The copy scope excludes record commit/comparison; full-frame measurements include all observation work. This small repeated comparison is confounded by concurrent gaming, streaming and animation; it establishes instrumentation cost in this scene, not cache savings or a shipping performance bound. GPU scopes are inclusive and are not summed. Diagnostics stay opt-in/off.

Restoration verifies all 158 prior graphics values plus the new diagnostic false, exact camera position and orientation within 0.00002 component tolerance, original unlocked state, and Shared Environment with no local override. Water matches; shared sky naturally advances with region time, so sky numeric equality is not a restoration requirement. Viewer remains running.

Next: complete geometry/alpha publication and lifetime contracts, actual submitted caster coverage, policy/deformation and late-change handling; then forced-refresh depth/receiver comparisons. P4b remains open; P4c reuse is disabled.
