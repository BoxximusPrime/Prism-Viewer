# Afternoon PCSS regression investigation — 2026-10-18

Status: raster-depth precision repair confirmed at the original live Afternoon camera; integrated Release validation passed. This repair is ready for continuous-motion user confirmation; broader P3 acceptance remains open.

## Reproduction

Lighting worktree Release executable SHA-256 `82215308aab747cf13bad05a3cf1fd225048bde881f1e833cbb7940bb5fbe66a`. User's Afternoon preset, Brianconnais platform at 3000 m; viewport 3440 × 1369. Camera position `[289289.8694553375, 278767.5733795166, 3005.776611328125]`, forward `[0.4579293132, 0.3591387272, -0.8132158518]`, up `[0.6398962736, 0.5018494129, 0.5819621086]`. Original settings, environment and camera are saved in [raw session output](../../output/lighting-p3-foundation-2026-10-17/).

These are visual diagnostic screenshots, not profiling or optimization measurements. No controlled warmup or timing samples were collected; Afternoon is deliberately preserved to reproduce the reported defect. Fixed Midday remains required for subsequent timing comparisons.

## Observations

- Original array budget eight: broad false platform shadow and clipped/scrambled projector illumination.
- Budget two: defect remains.
- PCSS disabled: broad artifact disappears and projector illumination/shadows become coherent.
- PCSS cleanup zero: defect remains, with unfiltered edges. Cleanup is not sufficient to explain it.
- Legacy two-map backend: defect remains. The variable-capacity array backend is not necessary to reproduce it.
- PCSS bias raised from 7 to 30 mm: projector shapes improve, but false platform shadow remains. This is diagnostic evidence, not an accepted fix or new default.
- Temporal upscaling disabled: defect remains.
- Legacy shader recompilation exceeded the MCP timeout; user confirmed compilation subsequently completed. Restoration then succeeded through MCP. A timeout did not mean a crash.

## Raw evidence

- [Original](../../.logs/viewer-mcp/20261018T123331Z-flicker-original-5c7fee5f.png)
- [Budget two](../../.logs/viewer-mcp/20261018T123522Z-flicker-two-0-db435ca0.png)
- [PCSS off](../../.logs/viewer-mcp/20261018T123523Z-flicker-pcf-0-00682a33.png)
- [Cleanup zero](../../.logs/viewer-mcp/20261018T123625Z-flicker-cleanup0-5c12f7ba.png)
- [Bias 30 mm](../../.logs/viewer-mcp/20261018T124302Z-flicker-bias30-0474fb5a.png)
- [Temporal upscaling off](../../.logs/viewer-mcp/20261018T124302Z-flicker-no-taa-44277f83.png)
- [Legacy backend](../../.logs/viewer-mcp/20261018T124357Z-flicker-legacy-cached-fab96f05.png)

## Diagnostic plan (historical; outcomes below)

Isolate reconstructed receiver normals from raw-depth/matrix precision. A temporary runtime-only shader substitution uses the material normal; it is not a proposed production solution, because normal maps must not tilt shadow receiver planes. Original deployed shader saved as `flicker-shadowUtil-original.glsl` in the raw session directory; restore it after this diagnostic.

Once the cause is established, fix the shared path and add a focused regression reproducing the failure. Validate original Afternoon camera with PCSS at budgets two/eight, nearby camera motion, real occluders/contact shadows, and restoration of all temporary settings. Do not mark flicker fixed from isolated screenshots alone. Broader P3 acceptance and P4 caching remain open.

## Additional isolation

The runtime-only material-normal substitution did not remove the defect ([image](../../.logs/viewer-mcp/20261018T125225Z-flicker-plane-cb6f44f1.png)); freezing TAA projection jitter also did not ([image](../../.logs/viewer-mcp/20261018T125343Z-flicker-jitter-f2dc8e5e.png)). The original geometric-normal path is restored in the next diagnostic candidate.

The existing real-D24 mesh/horizon/cascade fixture passes 461 cases on RTX 5090 ([log](../../output/flicker-mesh-baseline.log)); this does not reproduce or close the live defect. The altitude matrix fixture also needs maintenance after the earlier projector-matrix extraction into its own helper; its old extraction assumes the projector assignment remains inside `generateSunShadow`.

A second runtime-only candidate passes the original receiver position through the shared sun/projector PCSS calls, avoiding its redundant light-space inverse round trip. The adapted mesh fixture passes all 461 cases ([log](../../output/flicker-mesh-roundtrip.log)). Live outcome is pending. This is not yet an accepted production fix. Runtime originals for both modified shader helpers are saved in the session directory and must be restored if the candidate fails.

## Raster-depth precision candidate

Keeping the original receiver position inside PCSS did not remove the live artifact ([image](../../.logs/viewer-mcp/20261018T125827Z-flicker-roundtrip-20d95cc6.png)). Both PCSS helper files have been restored to their original implementations.

A native arithmetic diagnostic at the saved camera found that precomposing projection and view before transforming region-space vertices amplifies altitude-dependent rounding. A new GPU fixture, `scripts/tests/test_world_depth_precision_gpu.py`, rasterizes the actual production `diffuseNoColorV.glsl` and `shadowV.glsl` into D24 and reconstructs the floor. Baseline maxima at 0/1500/3000/4000 m are 0.054/0.294/0.367/7.351 mm in this GPU fixture. The separate view-then-projection control stays below 0.13 mm. This is a concrete numerical failure, but the exact error varies with camera/matrix rounding; it is not yet proof that it explains the entire live scene.

The runtime candidate applies view before projection in the opaque, masked-shadow and current-motion vertex paths. Actual production-source GPU regression is expected to fail before the fix; `--staged` selects the runtime candidate and passes GLSL 430 and 330 ([baseline](../../output/flicker-world-depth-before.log), [staged](../../output/flicker-world-depth-staged.log), [GLSL 330](../../output/flicker-world-depth-staged-330.log)). Live validation pending. Original runtime vertex files are preserved in `flicker-vertex-originals/` under the session directory.

If confirmed, integration must keep opaque, alpha, shadow, terrain/tree, auxiliary depth and motion paths consistent; previous-frame motion projection and its fixtures also need matching arithmetic. Preserve skinning, hair deformation and material behavior. This replaces neither physical occlusion nor the existing PCSS contact/occluder checks with a larger bias.

## Confirmed live repair and integration

The view-before-projection raster candidate removes the broad false platform shadow and restores coherent projector illumination while retaining cube/avatar contact shadows at the original Afternoon camera ([fixed candidate](../../.logs/viewer-mcp/20261018T130824Z-flicker-raster-3dc941d2.png)). PCSS and the original 7 mm bias remain enabled. Material-normal and inverse-roundtrip diagnostic substitutions are removed; no PCSS filtering/bias workaround is retained.

The production change applies the same transform order across 24 vertex files covering opaque/material/PBR, masked and ordinary shadows, alpha/fullbright/glow, terrain/tree, impostor/eyes/hair debug, legacy bump and current TAA motion. Previous TAA clip coordinates now use the previous projection and modelview separately; the CPU uploads that projection once per motion program. Skinning and hair deformation remain before the view/projection transforms. Standalone glTF already uses separate projection/view transforms and needs no corresponding edit.

Validation so far: new real-D24 depth regression passes GLSL 430 and 330; repaired production-matrix fixture passes 4,000 altitude checks; 109 TAA GPU checks pass; affected hair binding, density and guides fixtures pass. Existing PCSS mesh suite passed 461 cases and the PCSS helpers are unchanged by the accepted fix. See logs `flicker-world-depth-fixed*.log`, `flicker-matrix-precision.log`, `flicker-taa.log` and `flicker-hair-*.log` under `output/`.

This is a correctness repair, not an optimization claim. Extra vertex transform work may have a performance cost, especially depth-only passes; no warmed timing comparison has been performed. Final controlled camera-angle comparisons, budgets two/eight, shader-resource audit and restoration are recorded below. Continuous live motion still needs user confirmation.

## Final Release validation

Release build passed (`output/flicker-release-build.log`). Executable: `E:/BoxxyViewer-Lighting/build-vc170-64/newview/Release/secondlife-bin.exe`, SHA256 `9dd13b01c0854e5eb01bb53fb9b78406cbaf72b018a836af23d5700a23f5b7fa`. Final production depth regression passes 36 cases per GLSL version (430 and 330), worst floor reconstruction error 0.124 mm. The earlier `--staged` diagnostic mode is removed from the final test.

MCP collected 17 comparison images: original camera plus yaw +/-0.2 and +/-3 degrees and pitch +/-0.2 degrees at budgets two/eight, followed by quality levels 1/2/0. Each pose/quality settled for one second (two seconds after budget changes); these are single-frame visual smoke checks, not warmed performance samples or continuous video. Original final-build view, selected nearby-angle views and quality-two output were visually inspected: broad false self-shadow and scrambled illumination are absent, while cube/avatar occlusion remains. No blanket claim that every historical PCSS artifact is fixed follows from this result.

- [Final original view](../../.logs/viewer-mcp/20261018T132618Z-flicker-final-eight-93fa8a42.png)
- [Budget two, yaw -3 degrees](../../.logs/viewer-mcp/20261018T132654Z-flicker-final-2-yaw--3-6aadff35.png)
- [Budget eight, pitch +0.2 degrees](../../.logs/viewer-mcp/20261018T132706Z-flicker-final-8-pitch-0_2-040cadea.png)
- [Quality two](../../.logs/viewer-mcp/20261018T132713Z-flicker-final-quality-2-8cfd59ec.png)
- [Capture inventory and restoration verification](../../output/lighting-p3-foundation-2026-10-17/flicker-final-verification.json)
- [Final shader-resource audit](../../.logs/viewer-mcp/20261018T132716Z-shader-resources-6dd38309.json): 266 loaded programs pass, no errors; existing explicit-mapper warnings remain. The earlier startup audit covered a different 273-program configuration.

All 156 original live graphics values match after numeric normalization; original sky and water match exactly. Camera position/FOV are restored, orientation differs by less than 0.00001 per component, and lock is released. Viewer remains running. Restoration used saved session values: MCP startup defaults differed, so generic viewer_restore would undo this restoration. Afternoon corresponds to the sunset asset `084e26cd-a900-28e8-08d0-64a9de5c15e2` in this session.

Remaining limits: one RTX 5090/driver, no warmed timings, no continuous-video flicker metric, and budget two had two occupied maps and budget eight had three occupied maps, so this does not validate eight simultaneously occupied maps. P3 controlled handoffs, packed-pair/scratch performance and broader devices remain separate acceptance work. Water/interface transforms were not part of this geometry repair. Changes remain uncommitted.

## User follow-up

On 2026-10-18 the user reported that the scene looks much better and requested continuing P3 acceptance. Record this as user visual confirmation of the reported improvement, not universal PCSS closure. Subsequent capacity/handoff evidence is in the [P3 acceptance report](2026-10-18-lighting-p3-acceptance.md).
