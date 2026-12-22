# Sky and light check, 2026-12-21

A pass over the whole picture before new features: many skies and lights, photographed offline, looked at by inspectors
who saw only the pictures, and every clear fault fixed where that was cheap. Judged by pictures alone. **No frame time
was measured** (the machine was in use); what may cost something is listed below.

Pictures: before on the left, after on the right.

## What was wrong, and is fixed

### Sun, moon and stars

![A sun disc in thick haze, before and after](sky-and-light-check/sun-disc.jpg)

- **The sun drawn darker than the sky.** In thick haze or near the horizon the disc was dimmed by all the air in front of it,
  and then laid over the sky with its own cover, so it took away more light than it brought: a brown or black sun. It
  now never falls below the sky it stands in. The likely "negative sun".
- The moon was a hole in its own glow, its halo was as wide as a sun's, and stars showed in front of it and bloomed.
- Bright clouds near the sun turned grey in a patch before it; under a strongly coloured sun they turned white.
- A low moon seen from high up ended in a straight cut, at a horizon the haze hides.

### Dusk and dawn

![Twilight, before and after](sky-and-light-check/dusk.jpg)

- Twilight was green, brightness jumped as the sun crossed the horizon, and got brighter again as it sank. The physical
  sky now takes separate gains for sun and moon, and both skies change smoothly from 12 degrees below to 4 above.
- Under PBR skies the light on the ground still turned from sun to moon in one step, to a third as the sun set. It fades
  with the sky now.
- A white bar stood on the horizon at sunset, where clouds hid the glow behind them.

### Clouds

![Clouds under Second Life's default settings, before and after](sky-and-light-check/clouds.jpg)

- **Cubes, columns and curtains.** The cover was read straight down through the layer, so each patch of it was a prism.
  The biggest visible gain of the pass.
- Clouds repeated in straight rows toward the horizon, and small hard pale shards hung round their edges.
- Clouds in bright skies stand out from the sky behind them, and are brighter than before toward the sun: Foggy and Blue
  Midday changed most, and a patch of Foggy's around the sun is plain white. A matter of taste; Highlights sets it.

### Haze, fog and exposure

![A modern (PBR) sky that burned out, before and after](sky-and-light-check/white-out.jpg)

- Several skies burned out to white under automatic exposure, and near towers stood out from far ones by a step.
- Thick fog was olive, in steps, and drew the coast as a dotted dark line; trees had a pale outline.
- Under PBR night skies, walls in the shade went nearly black past the reach of the camera's light probe.
- The edge of a hill's shadow in the haze ran in stair steps.
- Rooms under a foggy sky glowed. A sky with no air was grey, not black, and had a bright line at the horizon.
- Smooth skies had no dither: they get half a step of still noise.

### Water

![The surface from under the water, before and after](sky-and-light-check/underwater.jpg)

- The surface could not be seen from below: it now shows its waves and mirrors what stands in it.
- A bright line crossed every pillar at the waterline. Dark specks stood beside pier posts.
- The sun's glint bloomed over the pier, stopped in a cut at the horizon, and shone through an islet. Its edge was a
  checkerboard.
- Particles under the water had the air's haze. Compiled, not seen: the test scenes have no particles.

### Shadows and reflections

![Shadows under a low sun, before and after](sky-and-light-check/low-sun.jpg)

- At sunset a lit strip lay at the foot of every wall, and thin posts lost their shadows.
- A comb of false shadow close to the eye, and a speck of sky in mirror reflections.
- Water and shiny things mirrored a sky without its clouds: a red overcast over a blue sea. Fixed after the check; how, and
  what it costs, is in [environment settings](environment-settings.md), "In reflections".

The reasoning behind each is in the comments beside the code, and in [environment settings](environment-settings.md),
[dynamic shadows](dynamic-shadows.md) and [screen-space lighting](screen-space-lighting.md).

## To measure when the machine is free

Nothing here adds a pass. In order of how likely it is to show:

| Field | What changed | Estimate |
|---|---|---|
| `gpu_opaque_ms`, blended faces | Lit shader: low-sun shadow edges, haze depth, probe edge fade, gloss limit | 64 of about 52,000 instructions, no reads; but this shader changes speed in steps |
| `gpu_cloud_march_ms` | One more noise read per step in clear air, more pixels marched at outlines | +7% reads in the default sky, up to +34% in a nearly clear one, none when overcast |
| Water | Waterline test, far glint asks one more shadow map, trace from below | 2 to 3% more instructions; the trace runs only under the water |
| Sky | Sky read per disc and star pixel; about 80 sky evaluations a frame on the CPU under PBR skies, twice that in twilight | about 15 µs of CPU, 30 in twilight |
| `volumetric_fog` | Shadow samples spread over two tiles | arithmetic only, no reads |
| `gpu_screen_space_reflections_ms` (off by default) | Finds the hit however far behind the ray is | 2% more depth reads, up to 12% in a glossy room full of thin posts |
| Tone map | Dither | one `pow` per pixel |

Try a mostly clear sky as well as an overcast one: clear skies are where the clouds' cost rose most.

## Left open

- PBR skies at dusk leave objects near black against a bright sky, and a low sun lights them weakly.
- Automatic exposure can settle at two brightnesses: facing the sun with a sky gamma of 2.5 or more, and under a PBR
  Foggy sky, by what was on screen before.
- The tone curve works per channel, so an orange glow turns yellow as it brightens.
- Trees and hills wholly hidden by extreme fog still show as flat cut-outs.
- A hill's own shadow has a scalloped edge under a low sun, and a shadow's edge across a box top has small teeth.
- Under PBR skies, rooms get the open sky's light through walls and roof.
- The brighter stars show through thick cloud.
- The glint outshines a sun that cloud or haze hides, and far towers mirror without a ripple.
- A thin pale line is left at the waterline of the farthest pillar, and a trace of the comb beside the thickest posts.

## Looked at and left as it is

- No shadows on land seen from high up: they end at Settings > Shadows > Distance, 192 m.
- The stepped shoreline is the ground's one-metre mesh, about a pixel rougher than before: the land's colour no longer
  bleeds into the water, which also hid specks beside posts; the straight colour line in shallow water is the region's edge.
- Bright ground under a PBR Foggy sky, stars in a day sky that asks for them, and the dark horizon match Second Life or
  were chosen.
