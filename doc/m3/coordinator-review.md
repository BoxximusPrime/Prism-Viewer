# M3 coordinator review

Status: M3's stated acceptance is satisfied locally, with the content and motion coverage below. Work remains uncommitted; M4 and the matched-viewer performance gates are separate.

The Terra worker owns implementation. The coordinator reviews protocol, world lifetime, geometry and renderer boundaries independently. The [pre-M3 checkpoint](artifacts/2026-11-03-pre-m3/manifest.json) preserves M2 plus remembered login: 78 source files, source archive SHA-256 `c883c17dba6f6c240c7756c3cf9d3cf6bbcaa71f76eba8dc2a323b0c33d399d0`, Release executable SHA-256 `6bcde9e23abe51faf201c0038b68d870ab59bd04812e834b49d48a49b211c500`. Its 18 Release tests and independent affected checks passed; the earlier live acceptance has its own archived build identity.

## Acceptance scope

- Decode full, compressed, terse and cached object updates with bounded reads; recover missing descriptions through bounded requests while keeping the circuit responsive.
- Maintain region-local and global object identities, parent relationships, separate description/transform versions, deletion and object lifetimes. Late geometry work or recycled local IDs must not revive deleted objects or attach stale children to a replacement parent.
- Render live terrain and supported procedural prims at correct positions, scales and arbitrary rotations. Count unsupported meshes, sculpts, avatars and parameter combinations explicitly. Placeholder boxes do not establish prim geometry compatibility.
- Apply scene changes incrementally, reuse unchanged geometry, bound CPU work/results/uploads and retire GPU resources safely. The inspection camera remains separate from the server-controlled avatar position.
- Replay saved typed geometry/transform events deterministically, excluding account and session secrets, raw packets, object names and owners. Identity pseudonyms preserve relationships without retaining original UUIDs.
- Test child-before-parent, terse-before-full, duplicate/old updates, deletion with work pending, region/session reset and terrain seams. Verify quaternion conversion and nonuniform-scale normals independently.
- Complete live terrain/prim inspection, moving and linked object checks, replay equivalence and clean logout on the reviewed build. Unit tests and authentication alone do not satisfy this gate.

M4 asset fetching and unrigged mesh geometry, M5 materials/sculpts, later avatars, and matched-viewer performance gates remain separate.

## Reference boundaries

The local behavioral reference is `E:/BoxxyViewer`, HEAD `39d62fbf2e3fed259223b6845e290c8c3e483117`. Source-file hashes identify the inspected working files, independently of whether they match that commit:

| Reference file | SHA-256 |
|---|---|
| `scripts/messages/message_template.msg` | `613f11f28e9ae02a34643dd6c03c9f94b78da3bbea524d34aeb772f5cb4e614d` |
| `indra/newview/llviewerobject.cpp` | `e196eae50d2f2932165a2d4935c53e0843d36aa6c0156019af46f65c64121ff6` |
| `indra/newview/llvovolume.cpp` | `acd9e5495390ccbe869b4b13673da8dcd01ce711d26276ba1956709ef0c39764` |
| `indra/llprimitive/llvolumemessage.cpp` | `01d8fa3b2f5c7e915fac8e94c85df6ac6a088412d5035837d2300ed0a3834e41` |
| `indra/llmath/llvolume.cpp` | `1965be5912ad6d48ec3f3e3cc3f2b2c76696a083692874a071ec2bb1b5dc9d81` |

These files inform wire and content behavior; Prism's production implementation remains independently authored. The [published ObjectUpdate layout](https://wiki.secondlife.com/wiki/ObjectUpdate) is useful supplementary documentation, but current local message and decoding sources take precedence where they differ.

## Initial review notes

The inspected full-update decoder accepts 60/76-byte and newer 124/140-byte motion fields. Compressed rotations carry three float components; terse updates carry four quantized components. Compressed optional blocks have order-dependent layouts, including legacy particles before extra parameters and newer particles after volume, texture entry and texture animation. Skipping unsupported appearance data still requires correct bounded traversal.

A newer terse update can precede an older full description. The description must establish identity and geometry while retaining the newer transform, so one last-sequence field is insufficient. Packet sequence ordering must also handle wraparound and keep deletion tombstones distinct from live objects.

The reference computes a linked child's region position from parent translation and rotation, without multiplying the child's offset by the parent's prim scale. Handedness conversion must preserve that relationship, quaternion orientation, triangle winding and normals.

The M1 renderer starts with 512 mesh slots and eight pending retirements. Those fixture bounds require review for terrain plus a live prim stream; merely increasing an unbounded queue or forcing frequent GPU drains would undermine the incremental path. Neighbor terrain arrivals must invalidate affected seam heights and normals without rebuilding the whole region each frame.

## Independent CPU review

The coordinator's separate protocol harness builds against Prism's decoder without legacy libraries. It passed two-object full packets for all four supported motion sizes, compressed packets exercising every optional block, terse zero quantization, all outer truncations and 10,000 deterministic byte mutations. Review caught missing compressed animation/new-particle tail traversal and acceptance of trailing bytes; those were corrected before the passing run.

The separate world harness passed child-before-parent resolution through three levels, parent rotation without scale inheritance, parent deletion/replacement, global/local identity conflicts, stale descendants, sequence wraparound, pending/object capacity boundaries, cycles, and neighbor terrain height/normal equality. Extreme finite terrain heights are rejected rather than allowed to overflow normal calculations. These harnesses are under ignored `build/m3-protocol-review` and `build/m3-world-review`; final source identities and reproducible acceptance evidence remain to be frozen.

Review also identified whole-world scans on each update, weak-only geometry caching, late same-generation events reviving an offline scene, and uncaught worker exceptions. The implementation now uses affected descendants, a bounded strong geometry cache, a terminal-generation latch and a reported worker failure. Permanent residency exhaustion now reports an incomplete scene while allowing later removals; minimized windows drain scene changes and GPU work at a reduced rate. Focused GPU regressions pass for both paths. A circuit regression also covers a cached description update arriving behind newer terse movement.

The [independent review archive](artifacts/2026-11-03-independent-review/manifest.json) contains harness sources, outputs and a source checkpoint. In its bounded CPU-only sample, 1,000/10,000 identical independent objects arrived in approximately 5.12/41.74 ms. Seven batches of 500 transforms had median handoff costs of 0.511/0.428 ms respectively, with shared creation geometry and no transform geometry regeneration. Resetting a generation while output was blocked passed. These are synthetic, uncontrolled desktop samples on the i9-13900K, not GPU timings, frame budgets or matched viewer comparisons.

## Pre-live correctness checkpoint

Both final Release and D3D12/NVRHI validation suites pass 26/26 tests. The [validation archive](artifacts/2026-11-03-local-validation/manifest.json) preserves complete test logs, the synthetic replay and its image, build hashes, and a link to the source archive. The coordinator inspected the rendered image: continuous neighboring terrain, sphere, cylinder, and a rotated/nonuniform linked box are visible. The tests additionally check both terrain and prim pixels, the parent quaternion and scale, minimized add/remove bursts, and progress after residency exhaustion.

Release executable SHA-256: `2a435cc2c167405fa0389e7bd713790725c40748983dda40c9a8d7d36d563cdb`. Validation executable: `720acf75e3b7f4c380167a6c8c62ce0141409d96f9a732112ddcef69bb124b95`. No production changes are planned during the live handoff.

The opt-in recorder has bounded typed records, classic-locale numeric serialization, deterministic per-capture identity pseudonyms and a fixed pseudonymous region. It excludes account/session data, names, owners and raw wire. It compares the saved replay with the CPU world, including full descriptions, newer local transforms, resolved hierarchy, pending motions, tombstones and terrain. Overflow or an incomplete capture cannot report success. Actual live capture and visual acceptance remain open.

## Independent procedural geometry comparison

The [reference evidence](artifacts/2026-11-03-prim-reference/manifest.json) preserves the coordinator's test drivers, 42 generated reference fixtures (21 cases at each of two tessellation settings), the tested Prism geometry sources, and comparison outputs. An isolated test executable linked the existing Boxxy `llmath`/`llcommon` binaries; no legacy geometry implementation or binary was added to Prism's production target.

Cases include boxes, cylinders, triangular prisms, spheres, torus/tube/ring, cones, profile/path cuts, mixed hollow profiles, twists, taper/shear, and asymmetric radius/skew/revolution parameters. The first comparison exposed excessive error on twisted boxes. Increasing Prism's path/profile sampling corrected that discrepancy. Against the denser reference, all 21 cases have a maximum sampled surface distance below 0.007 unscaled local units; planar cases agree to approximately 0.0000004. The largest sampled difference is the twisted torus, approximately 0.006995.

The comparison samples every vertex and triangle centroid in both directions against the other triangle surface. It is not a continuous Hausdorff bound, an exhaustive parameter sweep, live compatibility acceptance, or a performance advantage claim. Differences against the coarser reference alone can reflect its tessellation error. Unsupported shapes remain explicitly counted rather than represented as boxes.

## First live check

The user confirmed a visible scene and a saved recording on the pre-live build above. The coordinator inspected the live view and saw continuous terrain. The [first live archive](artifacts/2026-11-03-live-terrain/manifest.json) preserves 323 typed records and a successful exact replay comparison. The session received all 256 terrain patches and 45 object envelopes, with zero malformed packets, retransmissions or dropped world events. The user logged out; the server's logout reply and Offline state are recorded.

Inspection of the typed data showed that all 23 prims descend from the single avatar. This location supplied no standalone world prims, so it does not establish M3's live prim-position gate. It also exposed missing attachment semantics: avatar children require attachment-joint transforms, which belong to M6. The worker is suppressing and counting those attachments explicitly rather than positioning them with generic parent transforms. The user has been asked to prepare a location containing ordinary prim objects for the next check. M3 remains in progress.

The [attachment-fix checkpoint](artifacts/2026-11-03-attachment-fix/manifest.json) now suppresses those descendants and counts them separately. Tests cover late avatar ancestry and reparenting back into ordinary world geometry. A separate coordinator replay of the real capture produces 256 terrain patches, one avatar and 23 unsupported attachments, with no misplaced prim geometry and no worker failure. Logout also stops a saved-recording title from obscuring Offline state. Each configuration passed 19 non-graphics and eight graphics checks; the detailed graphics logs and the provenance of the non-graphics results are recorded in the manifest.

Updated Release executable SHA-256: `9e60794ce33616188f2fd322bf3ebf90d534d7e4ebbab5aae3148c622af07431`; validation executable: `0ac1ff95615d712e12da7850b7b03c9ada9b254ec2c42d9b92f59987943202ea`. The user has relocated the test account and is preparing the second live check.

## Final acceptance

The [second live record](artifacts/2026-11-03-live-prims/manifest.json) contains 352 typed events. The user confirmed ordinary prim positions and scales; the coordinator inspected the connected scene. Independent replay produced 42 visible prims, 256 terrain patches, one avatar, 24 excluded attachments and one explicitly unsupported object. The recorded scene contains 26 linked children. The saved replay's final CPU state matches the recording snapshot exactly.

The user completed logout to the offline scene, a second login with the prim scene restored, and final logout/close. Both sessions received 256 terrain patches and validated logout replies, with zero malformed packets, retransmissions or dropped world events. The live capture is a static-world sample. For movement coverage, the coordinator applied an explicit translation and quarter-turn to a root from that captured scene: all 27 visible link members emitted the expected new positions and quaternions, with unchanged scales, no new geometry and no changes to unrelated objects. This is deterministic motion evidence, not an observation of live scripted motion.

The user then reported a right-drag defect. The full-window RmlUi background intercepted mouse input, and an active drag could be blocked when crossing a panel. The final fix makes the background pointer-transparent, retains interactive controls and preserves captured camera movement across panel hover. Focused UI tests pass, and the user confirmed physical right-drag, release and focus behavior.

The [final input-fix archive](artifacts/2026-11-03-input-fix/manifest.json) freezes source and build identities, affected test logs and a hidden render of the real replay. The prior build passed 19 non-graphics plus eight graphics checks in each configuration; after this narrow input/hidden-replay change, `ui` and `world_hidden` passed in both configurations. The full suite was not rerun. The 240-frame real replay finished with 298 draws (42 prims plus 256 terrain patches); the final 60 frames had stable draw counts and zero additional uploads. Its entry-camera image faces terrain, so it is not a matched screenshot of the user's later live-camera view or a performance comparison.

Final Release executable SHA-256: `67117e0c0973342fdb4d75edc9d543e576e67cfc81b9644b4dd681162c8619bd`; validation: `50c5f5a11be633ead3624f3c46d6140454642b63d55caf4012c622e8fd1003c2`. Mesh assets, sculpted prims, avatar/bone attachments and materials remain outside M3. Computer Use was stopped with Escape after the user confirmed the camera check; no further desktop interaction was performed.
