# Material lighting reference

Prism's normal HDR material path follows the non-classic lighting equations in
[Second Life viewer bc0a928](https://github.com/secondlife/viewer/tree/bc0a928cc4e9c3cf971b4a0f320e63fb014e92d4).
The standalone unlit diagnostic fixture path is separate.

## Legacy direct highlights

The lookup uses the stock 1024 by 256 R16F format, exponent `368 * gloss²`,
and normalized Blinn–Phong distribution. Sampling uses nearest minification,
linear magnification and clamp addressing. Direct highlights use SL's Fresnel,
geometric attenuation and `min(6 * N.L, 1)` factors. Gloss zero disables the
highlight; normal-map alpha continues to modulate gloss. Projector specular
contributions are clamped after applying the light radiance.

Material resolution is part of that contract: a legacy material's specular
color, exponent and environment intensity apply only when its specular map ID
is set. Otherwise the face's two-bit Shininess value supplies the fallback
(none/low/medium/high = 0/0.25/0.5/0.75). A normal map or alpha mode alone does
not enable white highlights. This follows the draw-info setup in
[llvovolume.cpp](https://github.com/secondlife/viewer/blob/bc0a928cc4e9c3cf971b4a0f320e63fb014e92d4/indra/newview/llvovolume.cpp).

References: [lookup generation](https://github.com/secondlife/viewer/blob/bc0a928cc4e9c3cf971b4a0f320e63fb014e92d4/indra/newview/pipeline.cpp),
[sun highlights](https://github.com/secondlife/viewer/blob/bc0a928cc4e9c3cf971b4a0f320e63fb014e92d4/indra/newview/app_settings/shaders/class3/deferred/softenLightF.glsl).

## PBR

Direct light uses GGX with Smith geometric attenuation, the `8/255` direct-light
roughness floor, and a grazing reflectance reduced for very dark metals. The
diffuse color is `0.96 * baseColor * (1-metallic)`; direct diffuse also receives
the Fresnel complement. Contributions are capped at 10 before the source light
color and intensity multipliers: 3 for sunlight and blended local surfaces,
3.25 for opaque local surfaces. PBR projector ambiance samples the broadest
projector mip with SL's radial and angular weighting, then uses the same BRDF.

Environment lighting uses a 512 by 512 RG16F split-sum table with 1024 Hammersley
samples and the Schlick-GGX visibility function used by SL's lookup generator.
Rows store roughness rather than gloss; sampling is inverted correspondingly.
Environment diffuse uses the fixed 0.96 factor, rather than subtracting the
view-dependent specular weight. Occlusion multiplies diffuse and specular IBL;
emissive is added separately. Both lookup textures are generated once on the GPU.

References: [BRDF and lighting equations](https://github.com/secondlife/viewer/blob/bc0a928cc4e9c3cf971b4a0f320e63fb014e92d4/indra/newview/app_settings/shaders/class1/deferred/deferredUtil.glsl),
[lookup integration](https://github.com/secondlife/viewer/blob/bc0a928cc4e9c3cf971b4a0f320e63fb014e92d4/indra/newview/app_settings/shaders/class1/deferred/genbrdflutF.glsl),
[point lights](https://github.com/secondlife/viewer/blob/bc0a928cc4e9c3cf971b4a0f320e63fb014e92d4/indra/newview/app_settings/shaders/class3/deferred/pointLightF.glsl),
[projectors](https://github.com/secondlife/viewer/blob/bc0a928cc4e9c3cf971b4a0f320e63fb014e92d4/indra/newview/app_settings/shaders/class3/deferred/spotLightF.glsl).
The integration algorithm's [MIT notice](../third_party/licenses/Sascha-Willems-BRDF.txt) is retained.

## Validation and limits

Local lighting uses a 32³ world-space grid with 8 m cells, centered around the
camera. Each cell stores a conservative 128-bit sphere-intersection mask. Main
and probe pixels visit candidate lights in their original accumulation order;
pixels outside the grid use the full selected list. Light selection and lighting
equations are unchanged. Legacy highlights share the candidate mask across each
2×2 pixel quad to preserve texture derivatives at cell boundaries.
The 512 KiB grid rebuilds only when selected light
positions/ranges/order or its snapped origin change, and is bypassed for four or
fewer lights. `--no-light-culling` disables it for image and timing comparisons.

Reflection probes are captured in two passes, as in SL. The irradiance pass is
lit by direct light only: the sky's ambient light is off (the sky itself still
shows through openings), and local lights are dimmed by `4 / ambiance` when the
probe's ambiance is above 4. The main view multiplies that irradiance by the
ambiance, so an enclosed room with a high-ambiance probe is lit by its own lights,
at most four times over, and not by the sky multiplied by the ambiance. The 4 is
SL's `RenderReflectionProbeMaxLocalLightAmbiance` (4 in the reference viewer, 8
in Linden's). The radiance pass is lit as the main view is, including the new
irradiance, and gives the reflections.

GPU readbacks check every cell against a CPU sphere/AABB reference. Image checks
cover bit boundaries through 128 lights, moved lights/camera and out-of-grid
illumination. Probe shadow tests compare cached/uncached images and check caster,
sun and skin-pose invalidation, including static-probe avatar exclusion.

GPU readbacks compare the legacy table to the normalized distribution and the
PBR table to an independent CPU integration. Rendered reference pixels cover
zero/low/high gloss, angled highlights, rough dielectrics, metals, polished
highlight clamping and dark-metal grazing reflectance. Additional checks cover
environment diffuse at grazing angles and separate projector ambiance mips.
Material and renderer tests also cover black hair with a normal map and no
specular map in opaque, masked and blended modes, plus an authored white
specular-map control that must retain its highlight.
These run in direct, indirect and retained-GPU tests as applicable.

Matching the material response does not make the entire scene pixel-identical:
the fixed sky approximation, probe placement/filtering, projector shadows and
screen-space effects differ from SL. Classic-mode lighting is used only when a region's pre-PBR sky drives the lighting; see [environment settings](environment-settings.md), phase 6a.
