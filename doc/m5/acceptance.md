# M5 functional acceptance

M5's scoped functional work passed on this Windows host on 2026-11-04. Benchmark comparisons are deferred at the user's request; the performance gate remains open. The work is uncommitted.

## Delivered behavior

Both drawing paths support the tested room's terrain, ordinary prims, unrigged meshes and sculpt, legacy/PBR materials and overrides, per-map transforms, color/data mip filtering, alpha masking/blending, fullbright/emission, HDR lighting, local lights and projectors. The original direct path remains the default in `run.bat`. `run-indirect.bat` selects shared object/material tables, bindless resources, conservative GPU visibility and indexed indirect opaque/masked drawing. Transparency retains its stable direct order, and capacity pressure falls back to direct drawing.

The Release executable is `build/release/Release/prism.exe`, SHA-256 `c4873325fed2b5e18ecffa865c60564c1097bdf661522517fc2c0b0db077595d`. The validation executable is `f51cb8bdf3c1c8e680decbf0ac9cef182eb49a098c36a51a3187cd4342204bf3`. The [frozen checkpoint and coordinator evidence](artifacts/2026-11-04-indexed-indirect/manifest.json) preserve source, outputs, logs, images and independent checks.

## Evidence

- Full Release and graphics-validation suites each passed 51/51. After adding the indirect UI fixture, the three affected UI checks passed five concurrent runs per configuration. A discovered test-directory/watcher race and its failed log are retained; sibling directories and separate diagnostic images resolve it.
- Both saved-room validation views match their original direct images byte-for-byte. The delivered Release executable also reproduced the wide validation image exactly, with all expected supported assets present and no dropped draws, queued work or direct capacity fallbacks.
- Independent bounds/frustum checks match GPU readback: 781 opaque candidates, 277 visible in the small view or 300 in the wide view, plus 217 direct transparent faces. Geometry remains indexed; equal-depth ordering, texture generations, stale material handles, pressure fallback and idle/minimized retirement have explicit checks.
- The final replay retains 223 meshes, one sculpt, 20 PBR and 91 legacy materials, 497/501 image identities and 498/502 surface representations. Four previously unavailable images remain explicit. A preceding candidate failed a reused benchmark analyzer's warmup-length requirement despite correct final coverage; that failure is preserved, and no benchmark claim relies on it.
- Using `run-indirect.bat`, the user confirmed the live skybox, Settings UI, camera, logout, reconnect, returned scene and final logout, then closed Prism. This final live pass is user-observed; automated fixtures provide the resource-retirement checks rather than a new instrumented live allocation trace.

## Remaining boundaries

Sky reflections omit the reference probe's cloud/terrain/water contents, and projector ambiance and legacy gloss remain approximations. Shadows and local reflection probes are outside this tested preset. Broader content compatibility, malformed-UV fallback quality and the four unavailable room images remain documented limitations. Avatars and their attachments belong to M6.

The [comparison contract](../performance/2026-11-04-m5-submission.md) remains available for future work. No general speed advantage or matched-performance acceptance is claimed. These deferred comparisons do not block the functional handoff.
