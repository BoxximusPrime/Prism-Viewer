# Material-aware shadow cache and nonempty preparation - 2026-10-18

In progress, uncommitted. Implementation scope: material-aware per-slot depth key; sampler/content dependency validation; retained texture activity; fresh-cull nonempty preparation reuse with draw-map generations; bounded retained draw/group lifetimes; diagnostics and native/GPU fixtures. Cache defaults remain off.

Source audit follows pushBatchRange/pushMaskBatches, renderAlphaObjects overlay filtering, LLFetchedGLTFMaterial::bind media/base/white substitution and packed UV transforms, opaque PBR double-sided state, updateCull/stateSort/postSort visibility/LOD/mesh publication, and all draw-map clearing/rebuild sites. No new per-light or server data. Independent reviewer remains paused.

Native material keys reject content/lifetime, cutoff, UV, sampler and shader changes. The production preparation function rejects entrants/exits, generation changes, dead/dirty/LOD groups, unsafe drawable/policy cases and newly published dirty meshes; the accepted path preserves notifications/visibility/buffer flushing. Production legacy/PBR mask/blend shaders pass hidden-GPU alpha upload/cutoff/UV/address-mode regressions.

Implementation and functional validation are complete for this bounded milestone; net-performance acceptance remains open. Unsupported animated geometry remains fresh.

## Eligibility investigation

Two initial 120-frame mode-1 captures still produced no supported key. Temporary raster diagnostics identified `GL_POLYGON_MODE` returning `6914,0` into a zero-initialized two-element buffer: fill mode in the first value, untouched sentinel in the second. The previous gate incorrectly required two fill values. It now accepts fill plus either an untouched sentinel or a second fill value, and still rejects line/point modes. A hidden-context GPU regression exercises fill and line queries. The temporary per-frame policy logging was removed after diagnosis. Avatar face-pool rejection remains separate and intentional.

This corrects the interpretation of the earlier fallback-only sprint: those zero hits cannot be attributed solely to unsupported materials. The raster gate prevented material eligibility from being evaluated. No previous timing results establish supported-cache performance.

An initial compile rejected the PBR packed-transform array argument. The call now uses the required eight-element array; all affected viewer objects and PCH were removed before rebuilding, per AGENTS.md. Subsequent Release builds pass. Final fixed-gate results are recorded below.

## Material eligibility and shared binding repair

Indexed texture lists contain null holes. pushBatchRange previously left those units carrying previous draw bindings. Shadow batches now bind white in each hole, and the key records that same resource. The production pushBatchRange fixture verifies populated units, sparse shadow units, unchanged ordinary-world behavior and empty-draw rejection.

Build 4 (703d7ea32b6b0096ca0751426cfec266c4ea2b89289561898b8dff984c253190) completed Release. Fixed Midday, saved skybox pose, 3440x1369, eight 1024 maps, frozen TAA jitter: 120 forced-refresh samples after 240 warmup and 120 mode-3 samples after 120 warmup admit slots 6/7. Bounded diagnostic logs isolate six to eight changing material/UV inputs with unchanged view, geometry, model and texture content. Slot 6 has stable final depth despite those changes; slot 7 changes depth. Neither observation authorizes ignoring animated inputs. All eight maps remain sampleable; no depth reuse or preparation reuse occurred in these captures. Fifteen earlier forced-refresh oracle pairs accumulated during loading on slot 1 with zero failures; these are not sustained steady-scene proof.

- [Forced-refresh raw capture](../../.logs/viewer-mcp/20261018T181751Z-profile-1a9bf3ee.json)
- [Mode-3 screenshot](../../.logs/viewer-mcp/20261018T181836Z-p4-material4-reuse-ff351b1e.png)

The next preparation revision admits visible bridges: fresh updateCull already traverses them, and stateSort only performs bridge-specific sorting for CAMERA_WORLD. Group identity/generation/dirty/LOD guards still apply. The production-function fixture covers this; live validation follows.

## Nonempty preparation redesign

The initial bridge-aware live capture still had zero steady-scene preparation hits. Source audit found that changeLOD includes a periodic needsUpdate check (frame modulo partition LOD period). Treating any scheduled group check as a reason to rebuild the entire light's batch list defeats reuse in larger scenes. The final path performs the normal group visibility/occlusion/stateSort/rebuildMesh work, then mesh-load/priority rebuild work, before comparing group identities and generations. Actual changed or still-dirty groups retain full preparation. Unchanged groups reuse only the prepared batch assembly; fresh culling and side effects remain. The production fixture now positively exercises scheduled LOD work without batch changes and rejects an LOD-driven generation change.

Live fallback diagnostics also identified the default 10-million surface-area limit as a blanket blocker. Preparation now checks the actual per-group hide predicate at both retention and reuse, rather than requiring the safety control to be disabled. The production remember/reuse fixture covers both default-policy admission and active hiding.

## Final functional milestone

Final Release executable: `E:/BoxxyViewer-Lighting/build-vc170-64/newview/Release/secondlife-bin.exe`, SHA-256 `0ac1677bf5b2c548730710500a97e85a1a4840d395ad0dda36522b4474b0049e`.

At the saved skybox pose (global 289293.20498, 278770.12746, 1366.97961; forward -0.46739, -0.81373, -0.34554; 60-degree vertical FOV; 3440x1369), fixed Midday, eight 1024 maps, PCSS and original hair settings, mode 3:

- 180 samples after 240 warmup: slots 6 and 7 each reuse nonempty preparation in 179/180 frames. Their material keys are supported, but changing UV inputs prevent whole-map depth hits. Slot 6 has unchanged final depth; slot 7 changes depth in all 180 samples.
- 180 samples after 60 warmup, with a two-meter camera displacement and return: both maps reuse preparation in all 180 frames. MCP confirms restoration of the original locked pose.
- All eight occupied maps remain sampleable in every measured frame; zero receiver-admission misses. No oracle failures. Thirty depth hits accumulated during loading on slot 1 before the measured steady scene; they do not establish sustained whole-map reuse.
- Actual caster movement/LOD replacement/texture upload invalidation is covered by production native/GPU fixtures; the camera replay is not a live object-edit test.

Artifacts:
- [Steady preparation capture](../../.logs/viewer-mcp/20261018T183515Z-profile-62eeb337.json)
- [Camera transition capture](../../.logs/viewer-mcp/20261018T183551Z-profile-5eaad2a5.json)
- [Preparation screenshot](../../.logs/viewer-mcp/20261018T183515Z-p4-material8-preparation-5c4eb668.png)

MCP environment snapshots before/after the timing series record the actual sky. Profile schema 4 does not itself embed sky parameters, so those snapshots accompany the raw captures. Timing results and verified restoration follow below.

## Repeated timing comparison

Three alternating mode-0/mode-3 pairs, each 300 warmup plus 600 measured frames (3,600 measured total), same saved pose, 3440x1369, eight 1024 maps, fixed Midday verified before/after. Material diagnostics, depth readback and per-frame shadow snapshots were disabled; CPU/GPU scopes remained enabled. RTX 5090; other applications/the user's game may add contention. Inclusive GPU scopes are not summed. This is one animated skybox, not a general benchmark.

| Mode / repetition | Frame mean ms | GPU frame mean ms | Projector prepare CPU ms | Key validation CPU ms | Raw capture |
|---|---:|---:|---:|---:|---|
| 0 / 1 | 11.881 | 10.759 | 0.130 | 0.000 | [JSON](../../.logs/viewer-mcp/20261018T183605Z-profile-d7c0e830.json) |
| 3 / 1 | 12.537 | 11.913 | 0.127 | 0.237 | [JSON](../../.logs/viewer-mcp/20261018T183618Z-profile-1b1345d7.json) |
| 0 / 2 | 11.910 | 11.403 | 0.132 | 0.000 | [JSON](../../.logs/viewer-mcp/20261018T183631Z-profile-d77b533f.json) |
| 3 / 2 | 12.351 | 11.843 | 0.127 | 0.227 | [JSON](../../.logs/viewer-mcp/20261018T183643Z-profile-3663c376.json) |
| 0 / 3 | 11.978 | 11.515 | 0.132 | 0.000 | [JSON](../../.logs/viewer-mcp/20261018T183656Z-profile-095c12b2.json) |
| 3 / 3 | 12.336 | 11.867 | 0.126 | 0.228 | [JSON](../../.logs/viewer-mcp/20261018T183709Z-profile-d62cede4.json) |

Across the equal-sized repeats: mode 0 averages **11.923 ms/frame**, mode 3 **12.408 ms/frame** (about 0.485 ms / 4.1% slower). Projector preparation declines only from 0.132 to 0.126 ms; key validation adds about 0.230 ms. The experiment does not deliver a net skybox performance gain and remains off by default. GPU timings also increased, but these inclusive scopes and concurrent workloads do not isolate a GPU root cause.

Visual inspection of the matched-pose screenshots shows the same room/projector layout and static shadows; avatar pose and animated materials differ, so this is a visual smoke check, not pixel identity:
- [Fresh screenshot](../../.logs/viewer-mcp/20261018T183552Z-p4-material8-fresh-63fd4282.png)
- [Mode-3 screenshot](../../.logs/viewer-mcp/20261018T183709Z-p4-material8-timing-reuse-bee48b9c.png)
- [Midday before timings](../../output/lighting-p3-foundation-2026-10-17/p4-material8-verified-sky.json)
- [Midday after timings](../../output/lighting-p3-foundation-2026-10-17/p4-material8-final-sky.json)

Next work: replace repeated sampler GL queries with authoritative mutation-tracked state or a cheap rejection stage, preserving exact correctness; decouple preparation eligibility from full depth-key validation; evaluate the planned P4f stable/dynamic separation against measured copy/memory costs. Animated UVs and avatar/pool content make whole-map reuse ineffective here. Do not ignore changes just because the previous depth happened to be identical. Sustained supported-depth oracle/hit acceptance and positive net performance remain open; P4b/c/d are not closed.

## Checks and restoration

Passed: Release build; `test_projector_cache.py`, `test_projector_preparation.py` (production reuse and retention functions), `test_projector_sparse_bindings.py` (production shared renderer), `test_projector_material_gpu.py` (production legacy/PBR shaders), `test_projector_cache_gpu.py` (depth lifecycle and core polygon query), `test_projector_cache_diagnostics.py`, and `test_no_shadow.py`. Self-review only; independent reviewer remains paused. Other GPU/driver coverage and sustained live supported-depth oracle/hit acceptance remain open.

MCP restoration verified all **161** original graphics values with zero differences, cache mode 0, diagnostics/depth comparison off, original camera position exactly and direction within 0.00033 degrees, camera unlocked, and Shared Environment (selected 1, no local override). Viewer remains logged in and running. Restoration requests were split to respect the 128-setting limit and typed from settings.xml after two rejected, unapplied requests; final readback is authoritative.

- [Restored graphics](../../output/lighting-p3-foundation-2026-10-17/p4-material-verified-settings.json)
- [Restored camera](../../output/lighting-p3-foundation-2026-10-17/p4-material-verified-camera.json)
- [Restored environment](../../output/lighting-p3-foundation-2026-10-17/p4-material-verified-environment.json)
