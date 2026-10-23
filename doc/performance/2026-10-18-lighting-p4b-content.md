# P4b managed content revisions and fresh-depth oracle - 2026-10-18

Status: expanded diagnostic milestone validated, uncommitted. P4b remains open; P4c reuse remains disabled.

## Implementation

- Each LLVertexBuffer and LLImageGL receives a monotonic atomic revision token. New wrappers cannot inherit an older wrapper's token even if an address or GL name is recycled. Vertex/index allocation, destruction, direct setters through flush_vbo, lazy mapped uploads, Apple replacement uploads and clone layout changes advance it. This is conservative: non-depth attributes and no-op/failed mutation attempts may advance a token.
- LLImageGL main-thread full/subimage/framebuffer updates, storage creation/destruction/scaling, sampling-option edits and texture-name publication advance tokens. Background texture uploads publish through syncTexName on the main queue. Same-name publication also advances. The external-name setter is included; raw GL writes after attaching a texture remain outside the contract.
- Existing bounded prepared snapshots record buffer tokens, base-texture tokens, up to 32 texture-list tokens per batch, and fetched glTF base-color tokens. Overflow remains explicit. No persistent resource pointers are retained. Geometry and texture changes have separate reason counters.
- A shared managed-content epoch detects activity between preparation and completion and after completion. This includes unrelated resources and resource construction; it does not establish dependency-scoped late invalidation or change receiver validity.
- An opt-in full-depth oracle compares consecutive freshly rendered projector maps, using exact U32 pixel equality without hashing. Targets above 1024 per side are refused. References re-prime on owner, resource, projection, origin or observation gaps. Disabled/error/oversized reads discard the reference. At eight maps retained depth is at most 32 MiB, plus one transient map and separate metadata. Non-clear pixel counts verify meaningful map coverage. GL pack/PBO state is restored.

The production path still renders every map. The readback intentionally synchronizes the GPU and is never used for timings or cache admission. It compares consecutive fresh outputs, not a second frozen-state render or reused-depth receiver path.

## Tests and scope audit

[Combined native log](../../output/p4b-content-native.log), [initial Release log](../../output/p4b-content-build.log), [final Release log](../../output/p4b-content-final-build.log).

Native production-header tests cover resource identity, geometry/texture revision changes, activity during capture, exact unchanged/changed pixel comparisons, owner replacement, frame gaps and reference release. Extracted production readback tests use hostile PBO/pack state and injected GL errors. Extracted production upload/name-publication tests cover vertex/index updates, deferred Apple uploads, and same-name texture publication; source assertions retain the mutation-hook inventory. Existing source eligibility, retirement, freshness, time-fade and 0-8 lifecycle tests pass.

Audit reaches media same-name/subimage updates, texture worker handoff, terrain framebuffer painting, mutable geometry uploads, and glTF vertex-buffer setters. Raw glTF joint UBO/hair SSBO writes are deliberately unsupported deformation paths. Pool/direct-glTF actual submitted manifests, material/media binding overrides, drawable lifetime, shader/policy input coverage, external raw GL texture writes and dependency-scoped late invalidation remain open. These unknowns always prohibit reuse. A lack of unexplained pixel differences is not completeness proof.

## Live plan

Saved current platform camera in Brianconnais at about 3000 m, fixed Midday, matching 3440x1369 viewport. Two-slot 512 maps, enabled/off comparison; oversized 2048 rejection; resize to 256; eight slots at 512; one-metre camera replay; legacy/array roundtrip; disable comparison; then ordinary diagnostic cost with readback off at eight slots/1024. No world edits. Restore every modified setting, camera lock state and environment. [MCP plan](../../output/lighting-p3-foundation-2026-10-17/p4b-content-live-plan.json).

Concurrent gaming and streaming preclude attributing small timing differences to the code alone. The user's skybox FPS regression is not measured by this platform test.

## Results

Release SHA256 `502fc1451dacf04aae2ce1d61090915e79bdb1f930e1451cdfe169b986c3bf5c`, RTX 5090, fixed `Deterministic Midday 2` verified in every capture. Two successful Release passes; final includes all source changes. [Raw artifact links and analysis](../../output/lighting-p3-foundation-2026-10-17/p4b-content-analysis.json), [analysis script](../../output/lighting-p3-foundation-2026-10-17/p4b-content-analyze.py), [resume plan](../../output/lighting-p3-foundation-2026-10-17/p4b-content-resume-plan.json).

Nine functional captures total 1,050 measured frames: seven at 240 warmup/120 measured, oversized rejection at 30/30, replay at 120/180. There are 3,060 compatible full-map comparison pairs, with no readback errors. Every occupied slot remains freshly rendered/sampleable with matching owner/frame/resource, no duplicate owners, and zero receiver-admission misses. Main records survive end-of-views unchanged except the intentionally phase-sensitive global late-content flag. Readback-disabled and oversized cases retain no depth reference.

| Case | Maps | Compared pairs | Pairs with changed depth |
| --- | ---: | ---: | ---: |
| Two-slot 512 | 2 | 240 | 0 |
| Resize 256 | 2 | 240 | 0 |
| Eight-slot 512 (seven occupied) | 7 | 840 | 480 |
| One-metre camera replay | 7 | 1,260 | 720 |
| Legacy 512 | 2 | 240 | 0 |
| Return to array 512 | 2 | 240 | 0 |

Slots 0, 1 and 5 remain pixel-identical across both eight-slot stationary and replay captures; slots 2, 3, 4 and 6 change in every frame. Non-clear coverage at 512 is roughly 193k-212k of 262,144 pixels per map, so stable comparisons are not empty images. Prepared metadata changes for all seven maps. This directly demonstrates why actual submitted-caster records are necessary to recover useful reuse. It does not prove which individual caster caused the changing pixels.

Geometry revision changes and a texture revision change appear in the live counters during scene loading. Managed global activity occurs after capture; it includes unrelated work and must not be used as a production dirty decision. No depth differences without an observed change are reported, but constantly changing prepared metadata makes that a weak negative test, not completeness evidence. Controlled same-ID alpha edits, source insertion/deletion, origin shifts, independent device coverage and frozen-state receiver parity remain open.

The legacy compile continued after MCP's 150-second response timeout. Logs showed successful shader progress; effective legacy settings were queried after completion before resuming, without retrying the mutation. Array return used the available compiled variants successfully.

Visual checks: [comparison off](../../.logs/viewer-mcp/20261018T155441Z-p4b-content-off-7167b5b3.png) and [on](../../.logs/viewer-mcp/20261018T155447Z-p4b-content-on-539b4382.png) retain platform/projector appearance. Avatar texture loading differs; these are smoke checks, not pixel-exact final-receiver parity.

## Separate diagnostic overhead

Eight-slot capacity, seven occupied maps at 1024, 64 MiB allowance, same camera/viewport/Midday. Readback and detailed shadow serialization off. Four captures in off/on/on/off order, each 360 warmup + 600 samples.

| Capture | Frame mean ms | GPU frame mean ms | Observation-copy CPU mean ms |
| --- | ---: | ---: | ---: |
| Off 1 | 8.834 | 7.914 | 0 |
| On 1 | 9.123 | 8.103 | 0.241 |
| On 2 | 9.150 | 8.170 | 0.234 |
| Off 2 | 8.825 | 8.041 | 0 |

Off/on mean frame intervals: 8.829/9.137 ms. Copy scope excludes commit/comparison; full frame includes it. Always-on resource revision hooks are present in both states, so their incremental cost is not isolated here. Concurrent gaming, animation and streaming confound small differences. No cache saving or skybox FPS conclusion is drawn. Inclusive GPU scopes are not summed. Readback captures are excluded from these timings.

All 159 pre-existing graphics values match afterward; new comparison control is false. Original global camera position, FOV, unlocked state and orientation (within 0.00002 per component) restored. Shared Environment/no-local-override restored and water matches; the shared sky advances with region time. Viewer remains running.
