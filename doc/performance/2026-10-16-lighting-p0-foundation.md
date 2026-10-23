# Lighting P0 foundation validation

Date: **2026-10-16**, America/Denver. Status: **first P0 implementation slice ready for user scene testing; uncommitted**. The independent Release build, automated regressions and actual linked-program resource audit pass. Full P0 acceptance remains open for controlled scenes, draw-time resources, feature/view permutations and other devices.

This report supports the [current-state analysis](../../docs/LIGHTING-SHADOWS-CURRENT-STATE.md), [implementation plan](../../docs/LIGHTING-SHADOWS-IMPLEMENTATION-PLAN.md) and [independent review log](../../docs/LIGHTING-SHADOWS-REVIEW-LOG.md). Ordinary projector capacity remains **two**; selection policy and caching are not changed by this slice.

## Build and isolation

- Worktree: `E:\BoxxyViewer-Lighting`, branch `codex/lighting`, baseline `db28461692d158f7dccdd87c2eb4f7e409a239b7` plus the uncommitted P0 changes. The normal checkout's tracked state was verified clean afterward.
- Executable: [Release viewer](../../build-vc170-64/newview/Release/secondlife-bin.exe), `Prism Release 0.10.0.54546`.
- Final executable SHA-256: `20407a9c4bfa8d102256d3edc911b4a2927562d92477c81385fd297369194e5f`. The actual report records its path, hash and timestamp. [Source manifest](../../output/lighting-p0-2026-10-16/source-manifest.json) records hashes for the changed source, tests and documentation.
- Build command: `cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2`. [Final build log](../../output/lighting-p0-2026-10-16/build-bump-fix.log).
- CMake generated a separate VS 2022 x64 tree and installed its own packages. No CMake cache, compiled objects or build directory was copied from the normal checkout. Configuration: Release, AVX2/LTO, Tracy CPU/GPU on, OpenAL on, KDU off, `LL_TESTS=OFF`; targeted Python/native/GPU checks below were run explicitly. [Configure log](../../output/lighting-p0-2026-10-16/configure.log).
- Existing Python/autobuild executables under `E:\BoxxyViewer\.venv` were reused as tools. MCP has its own Python environment/configuration in the lighting worktree. SDL3 was installed into this worktree's packages for the hidden-GL tests. [MCP setup](../../output/lighting-p0-2026-10-16/mcp-setup.log), [SDL installation](../../output/lighting-p0-2026-10-16/sdl-install.log).
- The [first build attempt](../../output/lighting-p0-2026-10-16/build-first-attempt.log) found an ambiguous unsigned-to-LLSD assignment in the new report. An explicit signed diagnostic value fixed it; the [next build passed](../../output/lighting-p0-2026-10-16/build.log). No C++ class layout was changed in a header. The final build includes the subsequent bump binding repair.

## Actual viewer audit and resulting repair

The worktree's local MCP launched the Release executable, logged in with the remembered account, exported `shader_resources`, and closed the final viewer normally. No camera or graphics setting was changed. This is an integration/resource check, not a timed scene benchmark.

| Audit | Result | Raw evidence |
| --- | --- | --- |
| Before bump repair | 273 programs, two incompatible sampler aliases, ten explicit-mapping warnings | [Initial report](../../.logs/viewer-mcp/20261016T140928Z-shader-resources-73d9dd0d.json), [summary](../../output/lighting-p0-2026-10-16/viewer-audit-before-bump.json) |
| After bump repair | 273 programs, **zero errors**, six explicit-mapping warnings | [Final report](../../.logs/viewer-mcp/20261016T142306Z-shader-resources-c46509b8.json), [MCP run log](../../output/lighting-p0-2026-10-16/viewer-audit-after-bump.log) |

The initial audit found both `Bump Shader` and `Skinned Bump Shader` assigning a `sampler2D` (`texture0`) and the `samplerBuffer` `hair_guides` to unit 0. Manually assigning the two emboss textures bypassed the engine's sampler allocator. A local unit-number patch would preserve that fragile contract.

The repair instead renames the emboss inputs to the existing `diffuseMap`/`bumpMap` reserved uniforms, removes their hardcoded assignments, and follows the mapper's returned channels through begin/bind/end. The explicit-channel deferred binding path, including its required normal `bind()` call, stays intact. The bump vertex shader's `texture_matrix0` convention stays intact. Final actual assignments are `diffuseMap=0`, `bumpMap=1`, `hair_guides=2` for both variants. The native regression deliberately displaces the two texture channels differently for static and rigged programs, so it does not merely reproduce those observed numbers.

This is the first concrete application of the project's architecture directive: repair the shared binding contract before adding more resources. Independent review traced all bump callers, on-demand bump-image generation, deferred binding, hair helpers and texture matrices.

### Remaining warnings and coverage

The six warnings are deliberately retained for explicit assignments outside the reserved/indexed mapper:

| Program | Samplers | Source inspection |
| --- | --- | --- |
| Two Texture Compare | `tex0`, `tex1`, `dither_tex` | `loadShadersInterface()` assigns 0/1/2; `LLSceneMonitor::compare()` binds the corresponding frame/dither textures. |
| One Texture Filter | `tex0` | Interface setup assigns 0; scene-monitor filtering uses the existing unit-0 scaled-target path. |
| Normal Map Generation | `srcMap` | Single sampler retains the linked default 0; `LLBumpImageList::onSourceUpdated()` binds its source to 0. |
| Solid Color | `tex0` | Interface setup assigns 0; the image drawing utility binds the UI texture through its unit-0 path. |

There are no incompatible aliases in these programs. Source inspection explains the warnings; it does not validate the texture bound during every draw. Do not suppress all explicit-binding warnings, since this category exposed the bump defect.

All **273 programs were freshly linked** (`cached_binary=false`). This run does not exercise cached-binary restoration or every feature combination. Hashes, definitions, retained source stages, reflected active sizes and final sampler units are in the raw report. Per-stage references were available. The audit does not prove source-declared array lengths, texture completeness or framebuffer completeness; missing uniforms may be undeclared or optimized out.

### Resource limits and headroom

Actual viewer context: NVIDIA GeForce RTX 5090/PCIe/SSE2, **OpenGL 4.6.0 NVIDIA 617.14**, GLSL 4.60. Hidden tests requested GL 4.3 and reported 4.3.0 with the same driver; their GLSL 330 cases are not a physical older-device test.

| Limit | Reported value |
| --- | ---: |
| Fragment / vertex / other supported stage samplers | 32 each |
| Combined stage sampler references | 192 |
| Viewer binding slots | 32 |
| Maximum array layers | 2048 |
| Maximum 2D texture side | 32768 |
| Fragment uniform components | 4096 |
| Maximum uniform block size | 65536 bytes |
| Maximum color attachments | 8 |

Four PBR alpha programs (static/rigged, ordinary/Exact OIT) occupy **32 distinct units: 31 fragment sampler elements plus one vertex sampler**. Selected legacy material variants occupy 31 units and ordinary legacy alpha variants 30. The viewer binding space, stage sampler counts and combined limit are distinct constraints. This is direct evidence against adding more separate projector samplers to the current fullest variants. It strengthens the planned depth-array experiment; it does not prove array filtering parity or a safe shipping count.

Selected saved settings during this audit: `RenderShadowDetail=2`, shadow scale 2.0, local-light count 4096, PCSS enabled/quality 0/cleanup 3, alpha projectors and per-receiver selection enabled, reflection probe level 3, mirrors off, fog off, SSS on, enhanced hair/rope physics off. The raw report retains the complete captured setting snapshot. Saved window dimensions were 1024×738; no timed viewport comparison was made. A disabled runtime feature can still leave live helper samplers in a linked program.

## Automated checks

Each row passed. Logs are local ignored artifacts; test source and this report remain in the worktree. Native tests compile extracted production functions with controlled inputs, while GPU fixtures assemble the stated production helpers. Neither is a replacement for live scene coverage.

| Check | Coverage / result | Log |
| --- | --- | --- |
| Projector cleanup | 16 existing cases; repaired fixture links production hair helpers, both spotlight variants and legacy/PBR receivers | [cleanup](../../output/lighting-p0-2026-10-16/projector-cleanup.log) |
| Shader audit | Seven policy tests; complete GLSL 330/430 links, active arrays, optimized-out sampler, indexed offset and deliberate incompatible alias | [policy/GPU](../../output/lighting-p0-2026-10-16/shader-resources-tests.log), [final policy rerun](../../output/lighting-p0-2026-10-16/test_shader_resources.py.log) |
| Bump binding | Production static/rigged begin/bind/end with displaced units, explicit-channel bind behavior and cleanup | [binding](../../output/lighting-p0-2026-10-16/bump-binding.log) |
| Hair deformation | 281 pinned-root GPU checks including color/glow/shadow paths | [hair](../../output/lighting-p0-2026-10-16/hair-deform.log) |
| Capture lifecycle | Native CPU scopes, nesting, frame/GPU pairing, cancellation/failure, diagnostic caps/counts, snapshots, pages and stale IDs | [capture](../../output/lighting-p0-2026-10-16/capture-cpu.log) |
| MCP integration | 15 tests: actual bridge pipes/auth/allowlist, resource export, client/benchmark callers, 2,000-frame paginated transfer and stale-page rejection | [MCP](../../output/lighting-p0-2026-10-16/mcp-tests.log) |
| No-shadow tags | Parsing, exact-prim scope, refresh/deduplication, cubemap behavior, binding/slot release and re-eligibility | [tags](../../output/lighting-p0-2026-10-16/test_no_shadow.py.log) |
| Receiver selection | 5,000 mixed-light comparisons and 1,000 affine round trips | [selection](../../output/lighting-p0-2026-10-16/test_alpha_light_selection.py.log) |
| Shadow submission | Static batching, static/rigged masks, alpha routing, identity/state boundaries and platform limits | [batching](../../output/lighting-p0-2026-10-16/test_shadow_batching.py.log), [masks](../../output/lighting-p0-2026-10-16/test_shadow_mask_batching.py.log), [alpha](../../output/lighting-p0-2026-10-16/test_shadow_alpha_submission.py.log) |
| PCSS | 752 GPU cases | [PCSS](../../output/lighting-p0-2026-10-16/test_pcss_gpu.py.log) |
| Alpha lighting | 36 lighting cases each with/without projectors, 180 projector cases, six transparency variants' overlay/fallback checks | [alpha lighting](../../output/lighting-p0-2026-10-16/test_alpha_lighting_gpu.py.log) |
| Fog | 284 production GLSL 330 cases with `lighting=False`, plus 16 composite checks; other lighting modes were not run here | [fog](../../output/lighting-p0-2026-10-16/test_volume_fog_gpu.py.log), [composite](../../output/lighting-p0-2026-10-16/test_volume_fog_composite_gpu.py.log) |

## Diagnostic contracts and next scene session

Capture schema 3 distinguishes allocation from ownership and actual generation. It explicitly reports absent cache-validity tracking. Candidate records describe visits and nomination at that visit, not a final exhaustive ranking; lighting still nominates for later shadow generation. Clear-only directional cascades and actual raster work have different events.

Details are capped at 64 events / 256 candidate visits per frame and 4,096 of each per capture, with totals/drop counts. Raw captures are fetched in identity-checked pages of at most 64 frames, then saved as one artifact. The transport tests cover a full 2,000-frame capture under the 16 MiB packet limit. This replaces the unsafe single-response assumption rather than reducing useful capture duration. Native tests exercise the production capture methods; a live diagnostic frame capture is still pending.

CPU/GPU subdivisions are capture-only. GPU intervals remain inclusive and must not be added together. End-of-frame diagnostic snapshots contribute to capture CPU time, including `render_submit`; overhead needs measurement before attributing small timing differences to an optimization.

**No live frame benchmark was collected:** warmup frames 0, sample frames 0, repeated captures 0. No Midday environment was applied or compared because the viewer run only inspected program resources. No screenshot/visual parity or FPS improvement is claimed.

The user will prepare a test scene. A useful first setup is a neutral room with four differently colored or patterned projectors aimed at distinguishable surfaces, plus a fifth movable competitor. Include a simple movable opaque occluder and a textured fullbright legacy-bump object; later add a cutout, glass, an animated/rigged caster and fog. At the current two-projector limit, the first tests concern ownership, handoff and correct existing shadows, not four simultaneous shadows.

For the next measurement session: save the camera, apply fixed Midday after each restart, verify captured sky metadata, use matching viewport/settings, warm the scene, and record repeated captures with corresponding screenshots. Exercise camera/light motion, offscreen lights illuminating visible surfaces, no-local-light mode, empty/fog-only views, probes/mirrors and shader/resource reloads. Restore temporary camera/settings changes afterward. Preserve the complete feature/view matrix and physical lower-capability-device/macOS build gates in the plan.

**Verdict:** suitable for scene setup and controlled testing. P0 is not complete; variable capacity, selection improvements and cache reuse remain subsequent work.
