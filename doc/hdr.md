# HDR output

Settings > Graphics > HDR. When Windows has the window's display in HDR mode, the viewer sends scRGB (linear,
sRGB primaries, 16-bit float, 1.0 = 80 nits) in place of 8-bit sRGB. Light past white, which the standard picture
clips, reaches the display: the sun and its glints, lit and glowing faces, fire, bloom. Up to white the picture is the
standard one, scaled to paper white.

The old viewer has no HDR output (Second Life's viewers write 8-bit sRGB only), so this is Prism's own design.

## Controls

- **HDR**: on by default. It has no effect unless the display is in HDR mode. Prism checks that when the setting is
  turned on, again whenever the window moves, and when Windows' display configuration changes (`IDXGIFactory::IsCurrent`).
  The log says `HDR: on` / `HDR: off` and the peak the display reports.
- **Paper white** (80 to 500 nits, 200): how bright the standard picture's white is, and the interface with it.
- **Peak** (Auto, or 400 to 4000 nits): what the brightest light eases toward. Auto uses the display's reported
  `MaxLuminance`.

## How it works

The frame is drawn exactly as before into one 8-bit **standard picture** (`backbuffers_` under HDR), with the scene,
build handles, the selection outline and the interface. The swap chain's scRGB buffers are made from it at the end.

1. **Tone pass** (`tonemap.hlsl`): unchanged, except that the scene's alpha is 0. Anything drawn over the scene later
   (the interface blends premultiplied, `One, InvSrcAlpha`, on alpha too) then leaves its cover in alpha.
2. **Excess pass** (`ps_excess`, same inputs and bindings as the tone pass): per channel, the tone-mapped value before
   it is held to 1, eased above 1 toward peak / paper white (`1 + r(1 - e^(-(x-1)/r))`, `r = peak/paper - 1`),
   minus the standard value. Below white it is exactly 0. Written to an RGBA16F texture at the window's size.
   Skipped behind photo mode's cut-out avatar.
3. **Output pass** (`hdr_output.hlsl`): `(picture + excess × (1 − alpha)) × paper white / 80` into the swap chain.
   Where nothing covers the scene it is the HDR scene; under the interface it is the interface at paper white.

Classic-sky gamma and photo mode's grade apply to the standard part; the light past white is added after them.

## What stays standard

- Screenshots, photos and offline captures read the standard picture, so they look as before.
- The glass blur behind panels samples the standard picture.
- Textures are 8-bit sRGB: surfaces in ordinary light look as they do in standard range.

## Frame generation

AMD FSR's context is made with `FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE` and an RGBA16F back buffer. For FSR and
DLSS frame generation, the scene without the interface is made by the output pass from the scene as the tone pass left
it, so it matches the back buffer wherever the interface is not.

DLSS frame generation does not support scRGB (NVIDIA's DLSS-G programming guide, "DLSS-G and HDR"): it reports itself
running but presents only the drawn frames. While it is chosen, the swap chain is HDR10 instead (`Renderer::hdr10_`:
R10G10B10A2, `DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020`), and the output pass turns the same scRGB values into
BT.2020 and encodes them with PQ (`pq` in `hdr_output.hlsl`), into the swap chain and the scene without the interface.

Offline checks use the saved HDR setting; `--no-hdr` turns it off for a run.

## Cost

The excess pass and the output pass are each one full-window pass, plus one RGBA8 and one RGBA16F texture at the
window's size. Nothing runs when HDR is off or the display is not in HDR mode.
