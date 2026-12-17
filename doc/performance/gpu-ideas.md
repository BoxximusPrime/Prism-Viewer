# GPU ideas, after DLSS (2026-12-06)

Not started. Ranked against the Mindful Cove breakdown (2026-12-04, `mindful-cove-stress`, RTX 5090, 3440×1417 at 0.75): GPU frame 15.2 ms, opaque 6.5 (lighting 5.48, geometry 0.22, overdraw 0.89), blended faces 5.4, sun shadow depth 1.0, antialiasing resolve 0.44. Clubs add projector shadow tiles (2.2 to 4.5 ms) and the water's planar reflection (2.2 to 3.4 ms where water shows). Gains below are estimates until a capture shows them.

1. **Quad overshading, then perhaps a visibility buffer.** 2.9 M main-view triangles on 2.74 M pixels is about one a pixel, where forward shading's 2 × 2 quads can waste half or more of the lighting; 2 ns a lit pixel is high for this GPU. Measure first: in `shade` (`scene.hlsl`), count helper lanes against live lanes per wave (`WaveActiveCountBits(IsHelperLane())`) into a capture field. If high: mesh LOD chosen by screen size (cheap, helps shadows too), or a visibility buffer (triangle ids, then lighting once a pixel in compute; a rewrite aimed at the 5.5 ms).
2. **Dynamic resolution.** Once an upscaler is in, the scale follows a target frame time.
3. **Async compute.** No compute queue today. Clouds, fog volume, AO, screen-space GI, water FFT, light grid, haze table and bloom could run beside shadow depth and projector tiles, which leave the shader units idle. Roughly 0.5 to 1.5 ms, more in clubs.
4. **Cached shadow maps, static and dynamic split.** Keep each sun cascade's and projector tile's static casters' depth; each frame copy it and draw only avatars and moving objects. Aimed at clubs (Cuddle Cove's tiles drew 31 to 69 M triangles a frame).
5. **Cheaper planar water reflection.** Half resolution, lower LOD, no blended faces and no small objects in the mirrored view. Already in the review's "Not done".
6. **Lit shader cost.** One Nsight Graphics GPU Trace of the opaque pass to name the limiter (occupancy, texture, ALU). Then half precision (`min16float`, `-enable-16bit-types`) in the lighting math, and specialised permutations of `shade` to cut registers (the lit shaders change speed in steps with small edits to how `sun_cascades` is written, a register-pressure sign).
7. **More VRS once the base lands.** Coarser while the camera moves fast; the opaque rate image fed to the blended pass too.

Ruled out by measurement: a depth prepass (overdraw 0.89 ms), mesh shaders or meshlet culling (geometry 0.22 ms), texture compression (BC7 already), more blended-face tricks (many tried; the 2 × 2 deep-list shading is the one that paid).
