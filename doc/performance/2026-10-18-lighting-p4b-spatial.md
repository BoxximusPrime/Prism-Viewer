# P4b spatial/deformation milestone — 2026-10-18

Status: native checks, Release build and final MCP integration checks pass. No performance conclusion.

Implementation: bounded membership event journal with conservative agent-space clip-volume queries; scoped static removals/texture changes; uploaded matrix/array snapshots; joint palette, hair-guide and glTF UBO observations. Unknown bounds and deformation inputs remain invalidating. Reuse is disabled.

Native checks: test_shadow_dependency_policy.py (including distant/intersecting events, unknown events, journal overflow, immutable array updates and invalidation), test_projector_submissions.py, test_projector_cache_diagnostics.py, test_projector_texture_dependencies.py, test_render_content_revision.py and test_projector_depth_readback.py passed.

Build log: `../../output/p4b-spatial-build.log`. Original live camera/settings/environment saved via MCP under `../../output/lighting-p3-foundation-2026-10-17/p4b-spatial-original-*.json`; viewer closed via MCP for rebuilding.

Limitations: movement/rebuild destination bounds remain conservative; static scoping alone is not expected to unlock broad reuse in animated scenes. Live active hair and standalone glTF coverage must be distinguished from code-path tracking. Raw GL/sampler/raster completeness and frozen-state final-image equivalence remain open P4b gates.

## Final validation

Release executable: `E:/BoxxyViewer-Lighting/build-vc170-64/newview/Release/secondlife-bin.exe`.
SHA-256: `7A21E30CD2821C1EC1B38E61445BAD670C3CBEE86881EB9A29F2A4CBC9832690`.
The first build found a partition base-class accessor mismatch. The affected viewer objects/PCH were discarded before the successful rebuild. A live diagnostic then exposed a missing zero-radius hair bypass; the shared sampler/deformation policy and native fixture were corrected, temporary logging removed, and Release/live checks repeated.

Scene: Brianconnais skybox, camera at (289293.22854709625, 278771.2648162842, 1367.7855224609375), viewport 3440×1369. Original forward/up/FOV are saved in `../../output/lighting-p3-foundation-2026-10-17/p4b-spatial-original-camera.json`. Fixed **Deterministic Midday 2** verified in every capture. PCSS/array backend retained; temporary count/resolution 8/512 then 2/256, diagnostic depth comparison enabled and TAA jitter frozen. Camera replay moved 1 m along global X and returned.

| Capture | Warmup | Samples | Mean frame interval (diagnostic overhead included) | Artifact |
|---|---:|---:|---:|---|
| eight-depth | 240 | 120 | 29.10 ms | [raw capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T170723Z-profile-8c9f9282.json) |
| replay | 120 | 180 | 28.95 ms | [raw capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T170736Z-profile-444455b5.json) |
| two-depth | 240 | 120 | 13.60 ms | [raw capture](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T170743Z-profile-92afbf99.json) |

Across 420 frames / 2,640 slot observations, 2,639 compatible fresh-depth comparisons included 1,929 changed pairs. All observations had **zero unknown deformation draws and zero unknown texture-binding draws**, finite bounded records, current owner/resource publication, zero receiver-admission misses and disabled reuse. One replay comparison was incompatible/primed. There were no during-capture membership changes; three late membership observations were conservatively detected. Every interval still had membership changes, so there were **zero submitted-unchanged observations**: zero unexplained differences is consequently not proof that a complete cache key has been established.

Final [screenshot](E:/BoxxyViewer-Lighting/.logs/viewer-mcp/20261018T170723Z-p4b-spatial-eight-761cea81.png) inspected: scene geometry, avatar and projected lighting appear coherent. This single image is a smoke check, not temporal or pixel-exact equivalence proof. [Machine-readable analysis](../../output/lighting-p3-foundation-2026-10-17/p4b-spatial-final-analysis.json).

All 160 graphics settings match their originals; original camera/lock state and shared environment/water restored. Viewer remains running with diagnostics off. Hair physics was not enabled for these tests, and no standalone animated glTF fixture was introduced. These paths have upload/binding hooks and native lifetime tests, but active-path live acceptance remains open. No repeated diagnostics-off performance experiment was conducted; timings above must not be used as optimization evidence.

Next: resolve pending moves/rebuilds with trustworthy old/new bounds, then finish remaining raw binding/raster policy and frozen-state forced-refresh/final-receiver comparisons. Uniform payload observations cover uploaded values; they are not an assertion that all shader/raster state is a complete reuse key. P4b remains open and P4c reuse remains disabled.
