# World environment: settings inventory

What Second Life's environment system stores, where it comes from, how the active environment is chosen and timed, and what each value does when rendered. This is preparation for implementing it in Prism; nothing here is implemented yet.

Source: the previous viewer at `E:\BoxxyViewer` (a Linden viewer fork), read as a behaviour reference only. File references are relative to `E:\BoxxyViewer\indra`. Values marked *BoxxyViewer only* are that fork's additions and are not part of the Second Life baseline.

Conventions used below:

- Second Life space is +X east, +Y north, +Z up. Prism's renderer is Y-up: render = (sl.x, sl.z, -sl.y). Every direction in this document is in Second Life space.
- Settings are LLSD maps. Colours are arrays of 3 or 4 reals; only the first three are read unless noted. Quaternions are arrays of 4 reals (x, y, z, w).
- "Clamp" means the loader silently clamps an out-of-range value into range; it does not reject the asset.

## 1. Model

There are three kinds of settings object, all stored as assets of type 56 (`AT_SETTINGS`, inventory type 25). The inventory item's flags carry the subtype: 0 sky, 1 water, 2 day cycle.

| Kind | `type` string | Holds |
|---|---|---|
| Sky | `sky` | Sun, moon, atmosphere, clouds, stars, ambient and exposure-related values for one instant |
| Water | `water` | Fog, waves, Fresnel and textures for one instant |
| Day cycle | `daycycle` | One water track and up to four sky tracks, each a list of keyframes placed on a 0–1 timeline, plus the sky and water objects those keyframes refer to |

An environment in force somewhere (a region, a parcel, or a personal override) is either a day cycle with a length and an offset, or a fixed sky and/or fixed water. The viewer evaluates it every frame to one current sky and one current water, and the renderer reads only those two.

Water height is not part of the settings. It is a region property (default 20 m) and Prism already receives it.

## 2. Fields common to all three kinds

| Key | Type | Notes |
|---|---|---|
| `type` | string | `sky`, `water` or `daycycle`. Filled in from the object's kind if absent |
| `name` | string | Truncated to 63 characters |
| `id` | UUID | Optional |
| `asset_id` | UUID | Optional. Cleared whenever the object is edited |
| `hash` | integer | Optional. Never interpolated |
| `flags` | integer | Bit 0 no-copy, bit 1 no-modify, bit 2 no-transfer, bit 3 no-save. Blending two objects ORs their flags |

Validation runs on load (`llinventory/llsettingsbase.cpp:462`). Each kind lists its known keys with a type, whether the key is required, an optional default, and a range. A missing required key with no default fails validation; a wrong LLSD type fails it; an out-of-range value is clamped. **Any top-level key not on the list is removed.** A "partial" validation mode skips the missing-key checks.

What a failure does depends on where the object came from. A sky or water inside a day cycle that fails is dropped from the day cycle. A standalone sky or water asset that fails is logged and used anyway in the old viewer (`newview/llsettingsvo.cpp:461`, a missing `return`); Prism should decide its own behaviour here rather than inherit that.

## 3. Sky

Keys, ranges and defaults are from `llinventory/llsettingssky.cpp` (`validationList` at line 726, `defaults` at 882, `loadValuesFromLLSD` at 1167).

### 3.1 Sun, moon and stars

| Key | Type | Required | Range (clamped) | Default | Meaning |
|---|---|---|---|---|---|
| `sun_rotation` | quaternion | yes | normalised on load | computed | Sun direction is the +X axis rotated by this quaternion |
| `moon_rotation` | quaternion | yes | normalised on load | computed | Moon direction, same rule. Independent of the sun |
| `sunlight_color` | colour | yes | 0–3 per channel | 0.7342, 0.7815, 0.8999 | Light colour before atmospheric attenuation. The moon uses the same colour |
| `sun_scale` | real | no | 0.25–20 | 1.0 | Sun disc size multiplier |
| `moon_scale` | real | no | 0.25–20 | 1.0 | Moon disc size multiplier |
| `moon_brightness` | real | no | 0–1 | 0.5 | Brightness of the moon disc, and of the glow around the moon at night. The old renderer does not use it to dim moonlight on surfaces |
| `star_brightness` | real | yes | 0–500 | 250 | Star visibility |
| `sun_id` | UUID | no | | null | Sun disc texture. Null means the built-in sun; the "blank" sun texture is `32bfbcea-24b1-fb9d-1ef9-48a28a63730f` and the classic sun image is `cce0f112-878f-4586-a2e2-a8f104bba271` |
| `moon_id` | UUID | no | | `d07f6eed-b96a-47cd-b51d-400ad4a1c428` | Moon disc texture |
| `sun_arc_radians` | real | yes | 0–0.1 | 0.00045 | Angular size of the sun for the advanced atmosphere model |

The default rotations are placeholders derived from a track position and are not meaningful; every real asset supplies its own.

### 3.2 Atmosphere (the haze model in use)

These seven values drive all sky colour, distance haze and the attenuation of sunlight. They are stored inside a nested map, `legacy_haze`, not at the top level; validation removes them from the top level. If a value is absent from `legacy_haze` the default below is used.

| Key (inside `legacy_haze`) | Type | Range (clamped) | Default | Meaning |
|---|---|---|---|---|
| `ambient` | colour | 0–3 | 0.25, 0.25, 0.25 | Ambient light colour |
| `blue_density` | colour | 0–3 | 0.2447, 0.4487, 0.7599 | Rayleigh-like scattering density per channel |
| `blue_horizon` | colour | 0–3 | 0.4954, 0.4954, 0.6399 | Colour of that scattering |
| `haze_density` | real | 0–5 | 0.7 | Mie-like haze density |
| `haze_horizon` | real | 0–5 | 0.19 | Haze brightness at the horizon |
| `density_multiplier` | real | 0.0001–2 | 0.0001 | Scales both densities; overall air thickness |
| `distance_multiplier` | real | 0.0001–1000 | 0.8 | Scales distance for haze on scene geometry |

Other top-level atmosphere keys:

| Key | Type | Required | Range (clamped) | Default | Meaning |
|---|---|---|---|---|---|
| `max_y` | real | yes | 0–10000 | 1605 | Altitude scale used when attenuating sunlight through the atmosphere |
| `gamma` | real | yes | 0–20 | 1.0 | Sky gamma |
| `glow` | colour | yes | x 0.2–40, z −10–10, y unbounded | 5.0, 0.001, −0.4799 | Sun glow: x is size, z is focus. y is unused |
| `dome_offset` | real | no | 0–1 | 0.96 | Stored but ignored; the viewer always uses 0.96 |
| `dome_radius` | real | no | 1000–2000 | 15000 | Stored but ignored; the viewer always uses 15000 |
| `reflection_probe_ambiance` | real | no | 0–10 | absent | Strength of probe-based ambient light. **Its absence marks a pre-PBR sky** that the viewer may "auto-adjust" (section 16) |

### 3.3 Clouds

| Key | Type | Required | Range (clamped) | Default | Meaning |
|---|---|---|---|---|---|
| `cloud_color` | colour | yes | 0–1 | 0.4099, 0.4099, 0.4099 | Cloud colour |
| `cloud_pos_density1` | colour | yes | x, y 0–1; z 0–3 | 1.0, 0.5260, 1.0 | x, y: offset of the main noise layer; z: density |
| `cloud_pos_density2` | colour | yes | 0–1 | 1.0, 0.5260, 1.0 | x, y: offset of the detail layer; z: detail density |
| `cloud_scale` | real | yes | 0.001–3 | 0.4199 | Noise texture scale |
| `cloud_scroll_rate` | 2 reals | yes | −50–50 each | 0.2, 0.01 | Scroll speed in x and y |
| `cloud_shadow` | real | yes | 0–1 | 0.2699 | Cloud coverage. Also dims sunlight and raises ambient |
| `cloud_variance` | real | no | 0–1 | 0.0 | Variation in cloud density |
| `cloud_id` | UUID | no | | `1dc1368f-e8fe-f02d-a08d-9d9f11c1af6b` | Cloud noise texture. Null means no clouds |

### 3.4 Rainbow, halo and bloom

| Key | Type | Required | Range (clamped) | Default | Meaning |
|---|---|---|---|---|---|
| `moisture_level` | real | no | 0–1 | 0 | Rainbow strength |
| `droplet_radius` | real | no | 5–1000 | 800 | Rainbow droplet size |
| `ice_level` | real | no | 0–1 | 0 | Halo strength |
| `rainbow_id` | UUID | no | | `11b4c57c-56b3-04ed-1f82-2004363882e4` | Rainbow lookup texture |
| `halo_id` | UUID | no | | `12149143-f599-91a7-77ac-b52a3c0f59cd` | Halo lookup texture |
| `bloom_id` | UUID | yes | | `3c59f7fe-9dc8-47f9-8aaf-a9dd1fbc3bef` | Despite the name, the old renderer uses this as the star sprite texture |

### 3.5 Advanced atmosphere (stored and required, but not used)

No part of the old renderer reads these or `sun_arc_radians`; they belong to an atmosphere model that was never finished. A reader must accept and may ignore them.

| Key | Type | Required | Range (clamped) | Default |
|---|---|---|---|---|
| `planet_radius` | real | yes | 1000–32768 | 6360 |
| `sky_bottom_radius` | real | yes | 1000–32768 | 6360 |
| `sky_top_radius` | real | yes | 1000–32768 | 6420 |
| `rayleigh_config` | array of layers | yes | | one layer: width 0, exp_term 1, exp_scale −1/8000, linear 0, constant 0 |
| `mie_config` | array of layers | yes | | one layer: width 0, exp_term 1, exp_scale −1/1200, linear 0, constant 0, anisotropy 0.8 |
| `absorption_config` | array of layers | yes | | two layers: (width 25000, linear −1/25000, constant −2/3) and (width 0, linear −1/15000, constant 8/3) |

Each layer is a map:

| Layer key | Range (clamped) |
|---|---|
| `width` | 0–32768 (0 means the whole atmosphere) |
| `exp_term` | 0–2 |
| `exp_scale` | −1–1 |
| `linear_term` | 0–2 |
| `constant_term` | 0–1 |
| `anisotropy` (Mie only) | 0–1 |

### 3.6 Exposure values that are not stored

The sky object also reports HDR minimum 0.5, HDR maximum 2.0, HDR offset 1.0 and tonemap mix 1.0. These are constants in code (`llsettingssky.cpp:1184`), not asset fields. For a pre-PBR sky with auto-adjust off they read as 0, 0, 1.0 and 0.0 instead, which turns tonemapping off.

### 3.7 Values derived from a sky

Computed whenever the sky changes (`llsettingssky.cpp:1335`, `1706`):

- **Sun direction** = +X rotated by `sun_rotation`, normalised. **Moon direction** likewise.
- **Sun up** when sun direction z ≥ 0; **moon up** likewise.
- **Light direction**: the sun's if the sun is up, otherwise the moon's if the moon is up, otherwise straight down (0, 0, −1). There is no blend at the switch.
- **Glow factor**: 1 with the sun up, `moon_brightness` × 0.25 with only the moon up, else 0.
- **Light attenuation over a distance d**: (`blue_density` + 0.25 × `haze_density`) × `density_multiplier` × d.
- **Transmittance over d**: exp(−(`blue_density` + `haze_density`) × `density_multiplier` × d).
- **Sun diffuse**: with L = 1 / |light direction z| (bounded below by a tiny epsilon), `sunlight_color` × exp(−attenuation(`max_y`) × L) × transmittance(`max_y`).
- **Sun ambient**: `ambient` + (1 − `ambient`) × `cloud_shadow` × 0.5.
- **Haze colour**: with S = sun diffuse × (1 − `cloud_shadow`) + sun ambient, (`blue_horizon` × `blue_density` + `haze_horizon` × `haze_density`) × S.
- **Moon diffuse**: `sunlight_color` × exp(−attenuation(`max_y`) × L) × transmittance(`max_y`) × brightness, where brightness is `moon_brightness` with the moon up and 0.001 otherwise.
- **Moon ambient**: (0.66, 0.66, 1.2) × 0.0125.
- **Total ambient**: `ambient`, unchanged.
- "Clamped" sunlight and ambient colours divide by the largest channel when it exceeds 1.

Of these, the old renderer uses only the directions, the up tests, the light direction, the glow factor and total ambient. Sun diffuse, sun ambient, moon diffuse, moon ambient and haze colour are computed but nothing draws with them; the shaders redo the equivalent maths per pixel (section 16.2).

## 4. Water

From `llinventory/llsettingswater.cpp` (`defaults` at line 87, `validationList` at 316). Every key is required.

| Key | Type | Range (clamped) | Default | Meaning |
|---|---|---|---|---|
| `water_fog_color` | colour | 0–1 | 0.0156, 0.1490, 0.2509 | Fog colour seen through and under water |
| `water_fog_density` | real | 0.001–100 | 2.0 | Fog density (stored as an exponent base; see below) |
| `underwater_fog_mod` | real | 0–20 | 0.25 | Modifies fog density when the camera is underwater |
| `fresnel_scale` | real | 0–1 | 0.3999 | Fresnel reflection scale |
| `fresnel_offset` | real | 0–1 | 0.5 | Fresnel reflection offset |
| `scale_above` | real | 0–3 | 0.0299 | Refraction distortion seen from above |
| `scale_below` | real | 0–3 | 0.2 | Refraction distortion seen from below |
| `blur_multiplier` | real | −0.5–0.5 | 0.04 | Reflection blur |
| `normal_scale` | 3 reals | 0–10 each | 2.0, 2.0, 2.0 | Tiling of the three normal-map samples |
| `wave1_direction` | 2 reals | −20–20 each | 1.04999, −0.42 | Scroll direction and speed of the large wave layer |
| `wave2_direction` | 2 reals | −20–20 each | 1.10999, −1.16 | Scroll direction and speed of the small wave layer |
| `normal_map` | UUID | | `822ded49-9a6c-f61c-cb89-6df54f42cdf4` | Wave normal map |
| `transparent_texture` | UUID | | `2bfd3884-7e27-69b9-ba3a-3e673f680004` | Water surface texture. Fetched but never drawn by the old renderer, as is the opaque-water fallback `43c32285-d658-1793-c123-bf86315de055` |

Underwater fog density (`llsettingswater.cpp:378`): when the camera is underwater and `underwater_fog_mod` > 0, density = `water_fog_density` ^ clamp(`underwater_fog_mod`, 0, 10). A negative density with a non-integer modifier is replaced by 1 first.

## 5. Day cycle

From `llinventory/llsettingsdaycycle.cpp`.

```
{ type: "daycycle", name, ...,
  tracks: [ [ {key_keyframe: 0.0, key_name: "A"}, ... ],    // track 0: water
            [ {key_keyframe: 0.0, key_name: "B"}, ... ],    // track 1: ground-level sky
            ..., ... , ... ],                                // tracks 2–4: higher skies, may be empty
  frames: { "A": { type: "water", ... }, "B": { type: "sky", ... } } }
```

| Item | Value |
|---|---|
| Tracks | At most 5. Track 0 is water; tracks 1–4 are sky. Extra tracks are dropped |
| Keyframes per track | At most 56. Extra keyframes are dropped |
| `key_keyframe` | Real, clamped to 0–1. Position within the day. Entries without a real `key_keyframe` are dropped |
| `key_name` | Name of an entry in `frames`. `key_id` is accepted by validation as an alternative but is not resolved on load |
| `frames` | Map of name to a complete sky or water map. A frame of the wrong kind for its track is ignored. Frames that fail validation are skipped |
| Minimum content | At least one water keyframe and at least one sky keyframe, or the day cycle is rejected |
| Day length | 14 400 s (4 h) minimum and default, 604 800 s (7 days) maximum. Stored with the environment, not in the asset |
| Day offset | 0–86 400 s, default 57 600 s (16 h, which is −8 h, Pacific time). Stored with the environment, not in the asset |

Evaluation at position p (0–1): for each track take the keyframe at or before p and the keyframe after p, both wrapping around the ends, and blend from the first to the second. With one keyframe the track is constant. The blend fraction is in section 9 and how tracks are chosen by altitude is in section 10.

Day cycles themselves are never blended; only the skies and waters they produce are.

When editing, keyframes closer than 0.02501 to a neighbour on the same track are nudged apart; a reader does not need this.

## 6. Blending two skies or two waters

Used between day-cycle keyframes, between altitude tracks, and between environments.

**Water** (`llsettingswater.cpp:235`): every numeric field is interpolated linearly. Texture IDs are not interpolated: the current IDs stay, the destination's `normal_map` and `transparent_texture` are recorded as "next" IDs, and the blend fraction is kept so the renderer can cross-fade the textures.

**Sky** (`llsettingssky.cpp:575`):

| Field | Rule |
|---|---|
| `sun_rotation`, `moon_rotation` | Spherical interpolation |
| Colours, scalars, `cloud_scroll_rate`, cloud position/density | Linear |
| Haze values in `legacy_haze` | Linear. If only one side has an explicit value, the other side is taken as the default from section 3.2 |
| `rayleigh_config`, `mie_config`, `absorption_config` | Element by element, linear |
| `cloud_shadow` | Linear, with two special cases. If the source has a cloud texture and the destination has none, coverage fades to 0 and the source texture is kept. If the source has none and the destination has one, coverage fades up from 0 using the destination texture |
| Texture IDs (sun, moon, cloud, bloom, rainbow, halo) | Not interpolated. Current IDs stay; the destination's are recorded as "next" IDs alongside the blend fraction |
| Auto-adjust eligibility | Taken from the destination immediately |
| Flags | OR of both |

In the old viewer `cloud_shadow` is interpolated twice in the ordinary case, so coverage moves as 2t − t² rather than t. This looks unintentional.

For generic LLSD values (`llsettingsbase.cpp:325`): integers interpolate and round, reals interpolate, arrays interpolate per element, UUIDs keep the source, and anything else (booleans, strings) switches at the halfway point.

## 7. Legacy WindLight formats

Pre-2020 presets, still delivered by old regions and bundled with the old viewer under `newview/app_settings/windlight/` (36 skies, 7 waters, 7 days). Conversion is in `llsettingssky.cpp:989` and `llsettingswater.cpp:164`.

**Legacy sky** (LLSD map). Differences from the current format:

| Legacy | Conversion |
|---|---|
| Scalars stored as 4-element arrays (`cloud_scale`, `cloud_shadow`, `density_multiplier`, `distance_multiplier`, `gamma`, `haze_density`, `haze_horizon`, `max_y`) | Take element 0 |
| `ambient`, `blue_density`, `blue_horizon`, `haze_*`, `density_multiplier`, `distance_multiplier` at top level | Moved into `legacy_haze` |
| `cloud_scroll_rate` | Subtract 10 from each component |
| `enable_cloud_scroll` (2 booleans) | A false entry zeroes that scroll component |
| `star_brightness` (0–2) | Multiply by 250 |
| `east_angle`, `sun_angle` (radians) | azimuth = −`east_angle`, altitude = `sun_angle`; sun direction = (cos az · cos alt, sin az · cos alt, sin alt); moon is placed opposite (azimuth + π, −altitude) |
| `lightnorm`, `preset_num` | Ignored |
| Everything absent | Current-format defaults from section 3 |

**Legacy water** (LLSD map): the same values under camel-case names — `blurMultiplier`, `waterFogColor`, `waterFogDensity`, `underWaterFogMod`, `fresnelOffset`, `fresnelScale`, `normalMap`, `normScale`, `scaleAbove`, `scaleBelow`, `wave1Dir`, `wave2Dir`.

**Legacy day** (LLSD array): a list of `[position 0–1, sky preset name]` pairs. It has one sky track and no water track.

A legacy region's environment arrives as one message holding the day list, the named skies and one water (section 12). It converts to a day cycle named "Region (legacy)" with a single water keyframe at 0.0 on track 0, the skies on track 1 under the names `sky:<name>`, the default day length and offset, and no higher tracks.

## 8. Where an environment comes from

The old viewer keeps up to six environments at once, in priority order (`newview/llenvironment.h:97`). The highest-priority one that exists is the one shown.

| Priority | Layer | Set by |
|---|---|---|
| 0 | Edit | An open environment editor. Removed when the editor closes |
| 1 | Local | The user's personal choice: a fixed sky from the World menu, an inventory settings item applied "to myself only", or personal lighting adjustments |
| 2 | Push | A script acting through an experience (section 13) |
| 3 | Parcel | The parcel the avatar stands on, if it has its own environment |
| 4 | Region | The region |
| 5 | Default | Built-in default sky and water, no day cycle. Always present; shown before the region's reply arrives |

Each layer holds: an optional day cycle, a current sky, a current water, the sky track in use, a day length and a day offset, and two flags saying the sky or the water is fixed rather than animated.

Points that matter for a reimplementation:

- Selection is per layer, not per component. A layer that supplies only a sky (for example a fixed sky from the menu) takes its water from the environment currently showing, and that water is then frozen: if the region has a day cycle with changing water, the water stops animating while the personal sky is in force.
- "Use shared environment" removes the Local layer.
- Because Local outranks Push, a personal environment hides anything a script pushes.
- Region and parcel replies replace their layers wholesale. A region reply without a day cycle, or with a day cycle whose water track or ground-level sky track is empty, installs the default day asset in the Region layer and removes the Parcel layer. A parcel reply in the same state just removes the Parcel layer.
- A server reply carries its own day length and offset. Applying a day-cycle asset directly to a layer (a personal choice from inventory, say) keeps that layer's existing length and offset, or the defaults if it had none.

Optional viewer behaviours in this area: `SwitchToSharedEnvAfterTeleport` (default on) drops the Local layer after each teleport; `EnvironmentPersistAcrossLogin` (default off) saves the Local layer at exit and restores it at login.

## 9. Time

The position in the day comes from the viewer machine's own clock. No simulator time is used; the sun fields in `SimulatorViewerTimeMessage`, and the `SunHour` and `UseEstateSun` fields in `RegionInfo`, are ignored.

```
now      = unix time in seconds (UTC) + day_offset
position = fmod(now, day_length) / day_length        clamped to 0–1
```

(`newview/llenvironment.cpp:166`, `290`). A day length of 0 gives position 1.0.

Within a track, with k0 the keyframe at or before `position` and k1 the one after, both wrapping:

```
span  = k1 − k0, plus 1 if k1 ≤ k0     (so a single keyframe has span 1)
p     = position, plus 1 if position < k0
blend = (p − k0) / span
```

The result for that track is k0's settings blended toward k1's by `blend` (section 6). The old viewer runs this as a timer per span, of duration `day_length × span` with a 0.01 s minimum, re-reading the clock at each keyframe; evaluating the formula directly each frame gives the same answer.

When a reply carries a day cycle but no `day_length` or `day_offset`, the old viewer stores −1 for the missing one and the day cycle stops advancing. A reply with no day cycle inherits the region's values. Legacy regions use the defaults (4 h, 16 h).

The displayed time of day is `position × 24 h`, shown as a clock time and a percentage. The region UI allows a day length of 4–168 h and an offset of −11.5 to +12 h in half-hour steps; offsets above 12 h are shown as offset − 24 h.

## 10. Altitude tracks

A region has three altitude boundaries, sent with its environment as `track_altitudes` (three reals, metres). With boundaries a1 < a2 < a3 and the **avatar's** height z above the region's zero (not the camera's):

| z | Sky track |
|---|---|
| z ≤ a1 | 1 |
| a1 < z ≤ a2 | 2 |
| a2 < z ≤ a3 | 3 |
| z > a3 | 4 |

(`newview/llenvironment.cpp:2461`). The UI default boundaries are 1000, 2000 and 3000 m, each adjustable from 100 to 4000 m in 25 m steps and kept at least 100 m apart. The check re-runs whenever the avatar has moved more than 1 m.

- If the chosen track has no keyframes, the next lower non-empty sky track is used, down to track 1.
- The boundaries always come from the region, including when a parcel's day cycle is showing.
- The chosen track applies to the Local, Push, Parcel and Region layers alike.
- Changing track blends over 5 s from the sky currently showing to the new track's sky as it will be 5 s from now, then carries on along the new track.
- A new day cycle always starts on track 1 and then switches, so arriving above the first boundary shows a 5 s blend up from the ground-level sky.
- Legacy regions have only track 1. The old viewer's boundary values for them are written out of bounds and should not be imitated; treat them as "always track 1".

## 11. Transitions and the per-frame update

When the environment to show changes, the old viewer blends from the sky and water currently on screen to the new environment's sky and water over a fixed time (`newview/llenvironment.cpp:823`, `1511`). The destination keeps advancing along its own day cycle during the blend. A change that arrives mid-blend starts a new blend from whatever is on screen.

| Situation | Duration |
|---|---|
| Region or parcel environment received | 5 s; 1 s if a teleport is in progress |
| Altitude track change | 5 s |
| Experience push | The `transition_time` in the message |
| Experience environment removed because the avatar left the region | 5 s |
| Experience no longer allowed on the new parcel, or experience forgotten | 1 s |
| Experience blocked | Instant |
| The region or parcel environment changes underneath an experience push | 5 s |
| Personal environment chosen from the menu or inventory | Instant |
| Environment editor opened or closed | 1 s |
| Saved personal environment restored at login | 5 s |

These are compile-time constants; there is no user setting for them.

Each frame, in order (`newview/llenvironment.cpp:1639`):

1. Advance the showing environment by the frame time: day-cycle position, any transition, any script overrides.
2. Advance cloud scroll: offset += frame time × `cloud_scroll_rate` / 100. The offset belongs to the viewer, not to a sky, so it carries across sky changes. A rate of exactly (0, 0) resets the offset to zero. Scrolling can be paused.
3. Recompute the derived sky values (section 3.7) and hand the current sky and water to the renderer.

The update is skipped while reflection probes are being captured, so a probe sees one consistent environment. Starting a transition pauses probe updates for its duration and then resets them.

## 12. Network protocol

### 12.1 Capabilities

| Capability | Use |
|---|---|
| `ExtEnvironment` | Current protocol. Its presence means the region supports it |
| `EnvironmentSettings` | Legacy WindLight protocol. Used only when `ExtEnvironment` is absent |
| `ViewerAsset` | Fetching settings assets: `<cap>/?settings_id=<uuid>` |
| `ExperienceQuery` | Checking whether experiences are still allowed on a new parcel |
| `UpdateSettingsAgentInventory`, `UpdateSettingsTaskInventory` | Saving settings assets (editing only) |

Prism requests all of these but `ExperienceQuery`. It uses `UpdateSettingsAgentInventory` to save settings items; `UpdateSettingsTaskInventory` is kept but nothing saves into a prim yet. No `SimulatorFeatures` key is involved.

### 12.2 When to ask

| Trigger | Request |
|---|---|
| Entering a region, once its capabilities are known | Region environment |
| Any `RegionInfo` message | Region environment |
| The avatar's parcel changes | That parcel's environment |
| `ParcelProperties` for the avatar's parcel carries a different `ParcelEnvironmentVersion` than last seen | That parcel's environment |

### 12.3 `ExtEnvironment`

`GET <cap>` returns the region's environment. `GET <cap>?parcelid=<local id>` returns a parcel's. The reply is LLSD with one key, `environment`, a map:

| Key | Type | If absent |
|---|---|---|
| `day_cycle` | Day-cycle map (section 5) | The region or parcel has no environment of its own |
| `day_length` | Integer seconds | −1 if `day_cycle` is present |
| `day_offset` | Integer seconds | −1 if `day_cycle` is present |
| `track_altitudes` | Array of 3 reals | Boundaries left unchanged |
| `parcel_id` | Integer | −1, meaning the reply is about the region |
| `region_id` | UUID | Null. If present and not the avatar's region, the reply is discarded |
| `env_version` | Integer | −1 if `is_default`, otherwise −2 |
| `is_default` | Boolean | True. Not consulted when applying; the presence of `day_cycle` decides |
| `day_hash` | Integer | 0 |
| `day_asset` | UUID | None. The asset the day cycle was set from |
| `day_names` | Array of up to 5 strings (one per track) or one string | The day cycle's own name |

A parcel reply is also discarded if the avatar is no longer on the parcel that was asked about. A failed GET leaves everything unchanged.

`PUT` (set) and `DELETE` (reset to inherited) take `?parcelid=N`, `?trackno=T` or both. The PUT body is `{environment: {...}}` with `day_length` and `day_offset` (whole-day updates only), `track_altitudes` (region only), either `day_cycle` or `day_asset` with optional `day_name`, and `flags`. Both reply with `success`, `message` and `environment`. These are needed only for editing a region or parcel.

### 12.4 `EnvironmentSettings` (legacy)

`GET <cap>` with no parameters returns a 4-element array: `[ {regionID}, day list, {sky name: legacy sky}, legacy water ]` (formats in section 7). The reply is discarded if `regionID` is not the avatar's region. If the capability is missing or the request fails, the default day asset is used. Legacy regions have no parcel environments.

### 12.5 UDP fields

| Message | Field | Meaning |
|---|---|---|
| `ParcelProperties` | `ParcelEnvironmentBlock.ParcelEnvironmentVersion` (S32) | Changes when the parcel's environment changes. −1 means the parcel uses the region's. If the block is absent, 0 |
| `ParcelProperties` | `ParcelEnvironmentBlock.RegionAllowEnvironmentOverride` (BOOL) | Whether parcels in this region may have their own environment. If the block is absent, true |
| `RegionHandshake`, `RegionInfo`, `SimStats` | Region flag bit 9 (`1 << 9`) | Allow parcel environment override |
| `RegionHandshake`, `RegionInfo`, `SimStats` | Region flag bit 4 (`1 << 4`) | Sun fixed. Pre-2020; not read by the environment code |
| `RegionInfo` | `UseEstateSun`, `SunHour` | Pre-2020; not read by the environment code |
| `GenericMessage` / `LargeGenericMessage` | Method `PushExpEnvironment` | Experience push (section 13) |

Prism reads the environment block of the agent's parcel's `ParcelProperties` and asks for that parcel's environment when the parcel or its version changes (phase 5, "Status of the parcel layer").

## 13. Script and experience changes

Scripts change the environment two ways.

**Changing the region or parcel** (LSL `llSetEnvironment`, `llReplaceEnvironment`): done on the simulator. The viewer sees an ordinary parcel version change or region update and re-requests (section 12.2). Nothing extra to implement.

**Changing one avatar's view** (LSL `llReplaceAgentEnvironment`, `llSetAgentEnvironment`, through an experience): the simulator sends a `GenericMessage` with method `PushExpEnvironment`. The viewer source never names the LSL functions, so the pairing of function to action below is inferred from behaviour.

| Message part | Content |
|---|---|
| Invoice | Experience ID |
| Parameter 0 | Serialised LLSD (format auto-detected), a map described below |
| Parameter 1 | Object name |
| Parameter 2 | Parcel name |

| Key in the LLSD map | Content |
|---|---|
| `action` | `PushFullEnvironment`, `PushPartialEnvironment` or `ClearEnvironment` |
| `action_data.transition_time` | Seconds |
| `action_data.asset_id` | Settings asset to show (full push). May be a day cycle, a sky or a water |
| `action_data.settings` | `{sky: {key: value, ...}, water: {key: value, ...}}` (partial push). Keys are the setting names from sections 3 and 4 |

Behaviour (`newview/llenvironment.cpp:2474` onward):

- **Full push**: fetch the asset and show it in the Push layer. A day cycle uses the day length and offset of the environment underneath. A sky or a water replaces only that component; the other keeps following the environment underneath.
- **Partial push**: each listed key overrides that one value on top of whatever sky or water is underneath, which keeps animating. With a transition longer than 0.1 s the value blends in over that time; otherwise it applies at once. Texture keys and `cloud_shadow` cross-fade rather than interpolate. An empty push (neither `sky` nor `water`) is a clear.
- **Clear**: blend the overrides back out over the transition time and remove the Push layer when nothing is left. A null experience ID clears every experience's overrides.
- Overrides are tracked per experience. They are also cleared when the avatar changes region, when the user forgets or blocks the experience, and on a parcel change if `ExperienceQuery` (`GET <cap>?parcelid=<id>&experiences=<id>,<id>…`, replying `{experiences: {id: bool}}`) says the experience is not allowed there.
- If the region or parcel environment underneath changes while a push is active, the underlying part blends to the new one over 5 s and the overrides stay.

## 14. Built-in assets

| Asset | UUID |
|---|---|
| Default day cycle | `5646d39e-d3d7-6aff-ed71-30fc87d64a91` |
| Default sky | `651510b8-5f4d-8991-1592-e7eeab2a5a06` |
| Default water | `59d1a851-47e7-0e5f-1ed7-6b715154f41a` |
| Sunrise sky | `01e41537-ff51-2f1f-8ef7-17e4df760bfb` |
| Midday sky | `c46226b4-0e43-5a56-9708-d27ca1df3292` |
| Legacy midday sky | `6c83e853-e7f8-cad7-8ee6-5f31c453721c` |
| Sunset sky | `084e26cd-a900-28e8-08d0-64a9de5c15e2` |
| Midnight sky | `8a01b97a-cb20-c1ea-ac63-f7ea84ad0090` |

The five fixed skies are what the World menu's Sunrise, Midday, Legacy Midday, Sunset and Midnight entries apply to the Local layer. The default day cycle is what a region without its own environment shows.

Before any reply arrives the viewer shows a sky and a water built from the in-code defaults in sections 3 and 4, with no day cycle.

## 15. Settings assets

- Fetch: `GET <ViewerAsset cap>/?settings_id=<uuid>`.
- Body: LLSD in any of the three serialisations, identified by its header: `<? LLSD/Binary ?>`, `<? LLSD/XML ?>` (or a bare `<llsd>`), or `<? llsd/notation ?>`. The viewer uploads notation.
- The top-level `type` key must be `sky`, `water` or `daycycle`.
- After decoding, validate as in section 2, and for a day cycle resolve its tracks as in section 5.
- A fetch failure leaves the affected layer unchanged.

## 16. What the old renderer does with each value

This is the stock Second Life behaviour. The fork's own additions (volumetric clouds, ground and volume fog, a rewritten water surface, eye adaptation, bloom) are left out; where a file was rewritten in the fork the behaviour below is from the last upstream commit in its history, `fe610d92def`. Shader paths are under `newview/app_settings/shaders/`.

In the shaders, directions are permuted into a Y-up frame: (x, y, z) in Second Life space becomes (y, z, x). So `lightnorm.y` below is the light's elevation (sine of its angle above the horizon). The light direction's z is clamped to ≥ −0.1 before use.

### 16.1 Directional light

- One directional light: the sun if it is up, otherwise the moon. A hard switch at the horizon, with no cross-fade. Shadows use the same choice.
- Its colour on surfaces is `sunlight_color` divided by its largest channel if that exceeds 1 (`newview/pipeline.cpp:6438`). The moon uses the same colour; `moon_brightness` is not applied. When neither body is up the light is black and shadows are skipped.
- Surfaces then attenuate it per pixel by the atmosphere term in 16.2, which fades it to nothing as the light reaches the horizon. That fade is what hides the switch.
- Ambient is `ambient` raised by cloud cover (16.2).

### 16.2 Haze on scene geometry

`class1/windlight/atmosphericsFuncs.glsl:51`. For a point P relative to the eye, with L the light direction:

```
sunlight      = sunlight_color                         (the same colour when the moon is the light)
light_atten   = (blue_density + 0.25·haze_density) · density_multiplier · max_y
sunlight     *= exp(−light_atten / max(1e-6, lightnorm.y))

combined      = max(blue_density + haze_density, 1e-6)
blue_weight   = blue_density / combined
haze_weight   = haze_density / combined
atten         = exp(−combined · |P| · density_multiplier · distance_multiplier)

g             = 1 − dot(P̂, lightnorm) · max(0, dot(L, P̂))
glow          = (pow(max(g, 0.001) · glow.x, glow.z) + 0.25) · glow_factor

amb           = ambient + (1 − ambient) · cloud_shadow · 0.5
cs            = sunlight · (1 − cloud_shadow)
additive      = min( (blue_horizon·blue_weight·(cs + amb) + haze_horizon·haze_weight·(cs·glow + amb)) · (1 − atten), 10 )

sunlit        = sunlight
amblit        = pow(amb, 0.9) · 0.57
```

`glow_factor` is from section 3.7. P is first scaled so its vertical component does not exceed `max_y`.

All four outputs are in sRGB space. Surfaces are lit with `sunlit` and `amblit`; then the lit colour is multiplied by `atten` (red channel only) and `srgb_to_linear(2 · additive) · sky_hdr_scale` is added. For opaque geometry that last step is one full-screen pass; blended and water surfaces do it per pixel. Sky pixels are excluded. With the camera underwater, geometry below the water plane gets water fog instead (16.6).

For a PBR-era sky, `sunlit` and `amblit` are converted to linear and `amblit` is reduced to its luminance (grey), so the sky's ambient colour does not tint surfaces; colour comes from reflection probes instead.

### 16.3 Sky dome

`class1/deferred/skyF.glsl:105`. A dome mesh centred on the camera; each pixel evaluates the same model along its view direction V (already in the Y-up frame):

```
P             = V scaled so its height is max_y (above the horizon) or 32000 (below)
sunlight      = sunlight_color, or 0.7 · sunlight_color when the moon is the light
sunlight     *= exp(−light_atten / max(1e-6, max(0, V.y) + lightnorm.y))
through       = exp(−combined · |P| · density_multiplier)             (no distance_multiplier)
glow          = pow(max(1 − dot(V, lightnorm), 0.001) · glow.x, glow.z) + 0.25, times glow_factor;  0 if glow_factor < 1
color         = (blue_horizon·blue_weight·(sunlight + ambient) + haze_horizon·haze_weight·(sunlight·glow + ambient)) · (1 − through)
below_cloud   = the same expression with amb and sunlight·(1 − cloud_shadow)
color        += (below_cloud − color) · (1 − through^¼)
color        += rainbow + halo
color         = clamp(2 · color, 0, 5)
```

The result is sRGB; it is converted to linear and multiplied by `sky_hdr_scale`. Because `glow_factor` is `moon_brightness` × 0.25 at night, the glow term is off whenever only the moon is up.

### 16.4 Clouds, sun, moon, stars, rainbow, halo

| Element | How it is drawn | Settings used |
|---|---|---|
| Clouds | The dome mesh again, alpha-blended, sampling one noise texture four ways (`class1/deferred/cloudsF.glsl`). Coverage threshold is 2 × (`cloud_shadow` − 0.25). Lit by the same haze model with `cloud_color`. Not drawn if `cloud_id` is null | `cloud_id`, `cloud_color`, `cloud_pos_density1`, `cloud_pos_density2`, `cloud_scale`, `cloud_shadow`, `cloud_variance`, the scroll offset (added to `cloud_pos_density1`, x negated), and all haze values |
| Sun disc | A camera-facing quad in the sun direction, drawn only when the sun is up. Shows the texture unmodified. With a null `sun_id` nothing is drawn | `sun_id`, `sun_scale`, `sun_rotation` |
| Moon disc | A quad in the moon direction, drawn only when the moon is up. Texture × `moon_brightness`, faded in over the first degrees above the horizon (alpha = clamp(4·z², 0, 1)) | `moon_id`, `moon_scale`, `moon_brightness`, `moon_rotation` |
| Stars | 1000 additive sprites on the upper hemisphere, slowly rotating. Opacity from `star_brightness` / 500; skipped below 0.001 | `star_brightness`, `bloom_id` (the sprite) |
| Rainbow | Added to the sky opposite the light, from a lookup texture indexed by `droplet_radius`, scaled by `moisture_level`. Off when neither body is up | `moisture_level`, `droplet_radius`, `rainbow_id` |
| Halo | Added to the sky around the light, from a lookup texture, scaled by `ice_level`. Off when neither body is up | `ice_level`, `halo_id` |

Sun and moon quads grow toward the horizon (up to 1.3× wide and 1.2× tall). The disc radius constants are 0.5 for the sun and 0.45 for the moon, at a nominal distance of about 1000 m and a further factor of 0.1, times the scale setting.

Cross-fading during a blend: clouds and the sun disc mix their current and next textures by the blend fraction, and water mixes its two normal maps. The moon, stars, rainbow and halo do not cross-fade; the rainbow and halo textures are fetched once at start-up and never change afterwards, whatever the sky says.

### 16.5 Pre-PBR skies, probe ambiance and exposure

A sky without a `reflection_probe_ambiance` key is treated as pre-PBR ("classic"). What follows from that (`newview/llsettingsvo.cpp:810`):

| | PBR-era sky (ambiance ≠ 0) | Classic sky, auto-adjust off (the default) | Classic sky, auto-adjust on |
|---|---|---|---|
| Probe ambient light | Probe irradiance × ambiance | Not used; ambient is `amblit` | Probe irradiance × `RenderSkyAutoAdjustProbeAmbiance` |
| `sky_hdr_scale` (brightness of sky and haze) | 2 × √`gamma` | 1 | `RenderSkyAutoAdjustHDRScale` |
| Tonemapping | On, mixed by `RenderTonemapMix` | Off; the image is clamped and the old gamma curve applied: 1 − (1 − c)^`gamma` | On |
| Exposure range | 1/(2√`gamma`) to 2√`gamma` when 2√`gamma` exceeds 1, otherwise fixed at 1 | Fixed at 1 | As the PBR-era column |
| Surface lighting | PBR path | Older lighting formulas, with `sunlit` × 1.35 | PBR path |
| Ambient, blue horizon, blue density, sun colour | As stored | As stored | Each multiplied by its own `RenderSkyAutoAdjust…Scale` setting |

So `gamma` means two different things: a tone curve exponent for a classic sky, and a brightness and exposure control for a PBR-era sky.

A sky that explicitly stores `reflection_probe_ambiance` = 0 gets `sky_hdr_scale` 1 and the old gamma curve, but is not eligible for auto-adjust.

When probes are captured, the irradiance pass renders with ambient set to zero and with `blue_horizon` and `blue_density` reduced to grey, so the sky does not tint the world blue; stars are never captured.

### 16.6 Water

Stock behaviour only; Prism already has its own water surface.

| Setting | Use |
|---|---|
| `water_fog_color`, `water_fog_density`, `underwater_fog_mod` | Fog on everything below the water plane, seen from above or below. Transmission over a path of length l in water is 0.98^(l · density); the fog colour's brightness also depends on eye depth and the light's elevation (`class1/environment/waterFogF.glsl`). Density is the modified value from section 4 when the camera is underwater |
| `fresnel_scale`, `fresnel_offset` | Reflection weight: max(0, dot(view, wave normal) · scale + offset), squared |
| `scale_above`, `scale_below` | Strength of the refraction offset, by which side the camera is on |
| `blur_multiplier` | Reflection roughness = max(0, value) × 2 |
| `normal_scale` | Scales the wave normal used to look up reflections |
| `normal_map` | Sampled three times at different scales and speeds. Null falls back to the default |
| `wave1_direction`, `wave2_direction` | Scroll velocity of the large and small normal layers |
| `transparent_texture` | Unused |

The water plane is at the region's water height, flat, and extends past the region edges at the same height. No water is drawn when the camera is above 1024 m.

## 17. Viewer settings that change the result

These are the old viewer's user or debug settings, not part of any environment. They matter because two viewers showing the same sky differ by them, and because comparisons against the old viewer depend on their values.

| Setting | Default | Effect |
|---|---|---|
| `RenderSkyAutoAdjustLegacy` | off | Treat classic skies as in the third column of 16.5 |
| `RenderSkyAutoAdjustProbeAmbiance` | 0.01 | Probe ambiance for auto-adjusted skies |
| `RenderSkyAutoAdjustHDRScale`, `…AmbientScale`, `…BlueHorizonScale`, `…BlueDensityScale`, `…SunColorScale` | 1.0 each | Multipliers for auto-adjusted skies |
| `RenderSkySunlightScale`, `RenderHDRSkySunlightScale` | 1.0 | Multiplies `sunlit` (HDR off / on) |
| `RenderSkyAmbientScale` | 1.0 | Multiplies `amblit` |
| `RenderTonemapMix` | 0.7 | Blend between untonemapped and tonemapped for non-classic skies |
| `RenderTonemapType` | 1 | 0 Khronos Neutral, 1 ACES |
| `RenderExposure` | 1.0 | Exposure multiplier, clamped 0.5–4 |
| `RenderDynamicExposureCoefficient` | 0.5 | Metering luminance scale |
| `RenderDiffuseLuminanceScale` | 0.5 | Weight of non-sky pixels in metering |
| `RenderUseExposureSkySettings` | off | Use the fixed exposure bounds of section 3.6 (0.5 to 3.0) instead of deriving them from `gamma` |
| `RenderDesaturateIrradiance` | on | Grey the sky in probe irradiance captures |
| `RenderDeferredAtmospheric` | on | Run the haze passes |
| `RenderSunDynamicRange` | 1.0 | Scales light strength with sun elevation in some older shaders |
| `RenderTransparentWater` | on | Refractive water rather than opaque |
| Cloud scroll pause | off | A menu toggle, not saved |

Where the shipped settings file and the code's built-in fallback disagree (several of the scales above fall back to 1.5 or 0.75 in code), the settings file wins; the values in the table are the settings file's.

## 18. What Prism has today

| Area | State |
|---|---|
| Sun and sky | One fixed environment, `lighting::midday_environment()` (`src/scene_lighting.cpp`), passed to the renderer every frame from `src/main.cpp`. It holds a sun direction, a sun colour, and three sky radiance values (horizon, zenith, ground) from a single-scattering estimate of one recorded midday sky. Phase 0 lets the user move the light to one of four fixed sun or moon positions; colour and sky do not change, and nothing varies with time or place |
| Water | Region water height is received and used. The water surface is Prism's own model with user settings (`src/water_settings.h`: wave size, clarity, roughness and so on), moved by the region's or parcel's own water (phase 7) |
| Shadows, probes, exposure | Driven by the fixed sun direction and sky. Exposure is automatic with fixed bounds |
| Session | `ViewerAsset`, `ExtEnvironment` and `EnvironmentSettings` are requested and the region environment is fetched (phase 3). `ExperienceQuery` is not. `GenericMessage` `PushExpEnvironment` is not handled |
| Assets | Settings assets decode and validate (`src/environment.cpp`, phase 1) |
| Clouds, rainbow, halo | Clouds: flat and volumetric (section 20, "Status of the clouds"). Rainbow and halo not present |

## 19. Open points

To settle before or during implementation; none of these could be answered from the old viewer's source alone.

- **Live replies.** Partly settled: two real region replies and the default day asset were captured with `--capture-environment <folder>` (it saves each raw reply the viewer receives) and are fixtures in `fixtures/environment/` with region IDs blanked; the default day asset moved to `data/environment/default-day.llsd`, which the viewer ships for the presets. They match the shapes in section 12.3; neither carries `day_names` or `day_asset`, frame keys are numeric hashes, and the asset server sends settings as notation with a trailing NUL byte. Still to capture: a parcel override, a region with no environment of its own, and a legacy grid if one is reachable.
- **Settings in the wild.** In the captured replies every sky keeps its haze in `legacy_haze` and none has `reflection_probe_ambiance`, so both regions use classic (pre-PBR) skies. Worth checking more regions, including ones made with PBR-era skies.
- **Experience pushes.** The mapping from LSL functions to push actions is inferred. Capture a real `PushExpEnvironment` message for each of full, partial and clear.
- **Clock.** The old viewer uses the local machine clock, so two viewers with different clocks see different times of day. Decide whether Prism follows that or corrects against a server-derived time.
- **Frozen water under a personal sky** (section 8) and **doubled cloud-coverage interpolation** (section 6) are old-viewer behaviours that look accidental. Decide per case whether to match them.
- **How much of the old look to reproduce.** The haze model in section 3.2 is an artistic model, not a physical one, and region owners tune their skies against it. Prism's current sky is a physical estimate. Which of the two the renderer should be driven by is the main design decision for the rendering half of this work.

## 20. Recommended order of work

A proposal, not yet agreed. Each phase ends in something that can be checked on its own, and phases 0–3 do not depend on the rendering decision in section 19. Later phases can be reordered; the first five should stay in this order.

### Phase 0: preset lighting (directions only)

**Implemented**, then superseded: since phase 6a each preset shows a keyframe of the default day (see "Status of phase 6a"); the directions below remain only as the fallback when that day does not load. Before this phase Prism always lit the world with one fixed environment, `lighting::midday_environment()`. This phase adds a small fixed set of presets that change only where the light comes from. Nothing is fetched from the server and no settings asset is read.

| Preset | Sun direction, SL space (x east, y north, z up) | Moon direction, SL space | Light used |
|---|---|---|---|
| Sunrise | (0.9945, 0, 0.1045): due east, 6° up | (−0.9945, 0, −0.1045): opposite the sun | Sun |
| Midday | (0.3693, 0.3016, 0.8790): the current direction, unchanged | (−0.3693, −0.3016, −0.8790) | Sun |
| Sunset | (−0.9945, 0, 0.1045): due west, 6° up | (0.9945, 0, −0.1045) | Sun |
| Midnight | (0.6428, 0, −0.7660): east, 50° below the horizon | (−0.6428, 0, 0.7660): west, 50° up | Moon |

These are Prism's own choices, not the real Second Life preset assets (whose UUIDs are in section 14 and whose actual rotations are unknown until settings assets can be fetched). The moon is placed opposite the sun, as legacy WindLight did (section 7). Convert to Prism's Y-up render space as render = (x, z, −y); for example midday becomes (0.36932260, 0.87898405, −0.30164192), the value in the code today.

Scope:

- `lighting::preset_bodies` gives each preset's sun and moon; `lighting::light_direction` chooses between them by the rule in section 3.7 (the sun if its z ≥ 0, otherwise the moon if its z ≥ 0, otherwise straight down); `lighting::preset_environment` returns the midday environment with `sun_direction` set to that choice (`src/scene_lighting.cpp`, presets and names in `src/lighting_preset.h`). The renderer keeps one directional light, so at midnight `sun_direction` holds the moon's direction. Shadows, probe captures and water follow it unchanged; avatar impostors now also re-capture when it changes.
- Sun colour and the three sky radiance values stay at their midday values for every preset. Night will therefore look like daylight arriving from the moon's direction. That is expected for this phase.
- The sun and moon are not drawn.
- World menu > Time of day, with Second Life's shortcuts: Sunrise Ctrl+Shift+O, Midday Ctrl+Shift+Y, Sunset Ctrl+Shift+N, Midnight Ctrl+Shift+Z. The current preset is marked. The choice is saved as `environment.time_of_day` and carried in `GraphicsSettings::time_of_day`; default Midday. `--time-of-day <name>` overrides it for one run. The world smoke test always uses midday.
- The F4 capture manifest records the active preset as `time_of_day`, so captures stay comparable.

Done when:

- Midday renders exactly as before: the existing renderer and lighting tests pass unchanged, and the midday preset is byte-identical to `midday_environment()`.
- A unit test (`tests/lighting_tests.cpp`) checks each preset's sun, moon and light direction against the table and the choice rule, that every direction is unit length, and that names round-trip. The UI self-test checks the menu items and shortcuts apply, mark and save the preset.
- In the viewer, switching presets visibly moves shadows (long east–west shadows at sunrise and sunset, moon shadows at midnight) with no stale shadows or reflections left behind.

Later phases replace these fixed directions with ones evaluated from real settings (phases 2–4), and add colour, sky and night brightness (phase 6). The menu items become the personal environment of phase 8, alongside a "use shared environment" entry (Ctrl+Shift+X in Second Life).

### Phases 1–10

| Phase | Work | Sections | Done when |
|---|---|---|---|
| 1. Settings data | Decode sky, water and day-cycle LLSD into plain structs. Clamp and default as specified, keep `legacy_haze` handling, accept and ignore the unused fields. Convert legacy sky, water and day formats | 2–5, 7 | Unit tests decode the old viewer's bundled legacy presets and at least one real asset of each kind, and reject or repair malformed input as section 2 describes |
| 2. Evaluation | Pure functions: blend two skies or waters; sample a day cycle at a position and track; position from a clock value, day length and offset; the derived sun and moon values | 3.7, 5, 6, 9 | Unit tests with an injected clock cover wrap-around, a single-keyframe track, an empty higher track, and the texture "next ID plus fraction" outputs. No GPU involved |
| 3. Region environment | Request `ExtEnvironment` for the region on arrival and on `RegionInfo`; fetch settings assets through `ViewerAsset`; fall back to the default day asset; fall back to `EnvironmentSettings` on legacy regions. Record replies in world replays. Region layer only | 12, 14, 15 | Entering a region logs the resolved current sky and water, and a replay reproduces them. Capture the live replies listed in section 19 as fixtures here |
| 4. First visible result | Drive the existing `lighting::Environment` from the current sky: sun or moon direction, light colour, and sky radiance. Shadows, probes and water follow the moving light | 3.7, 16.1 | The sun moves with the region's time of day and a fixed midday sky matches the present look within the existing lighting checks. **Needs the section 19 rendering decision first**, at least in a minimal form |
| 5. Layers and transitions | Parcel layer (read the `ParcelProperties` environment block, request by parcel), altitude tracks from the avatar's height, timed blends between environments, the default layer before any reply | 8, 10, 11 | Walking across a parcel boundary and flying through an altitude boundary each blend over the specified time; teleporting uses the short blend |
| 6. Sky and haze rendering | The visible sky and distance haze from the haze values; sun and moon discs; stars; clouds with scroll; rainbow and halo; the pre-PBR sky distinction and its effect on exposure and tonemapping | 16.2–16.5, 17 | Side-by-side captures against the old viewer for sunrise, midday, sunset and midnight skies, with its settings from section 17 recorded. A capture (F4) shows the frame cost |
| 7. Water settings | Map Second Life water values onto Prism's water: fog colour and density first, then waves, Fresnel and normal map as far as they have an equivalent. Decide how they combine with the user's own water sliders | 4, 16.6 | A region with distinctive water (murky, coloured) is recognisably the same in Prism |
| 8. Personal environment | The Local layer: fixed skies from a menu, apply a settings item from inventory, "use shared environment", optional persistence and reset after teleport | 8, 14 | The user can pin midday and return to the region's environment |
| 9. Experience pushes | `PushExpEnvironment` full, partial and clear; per-experience tracking; clearing on region change and on parcels where the experience is not allowed | 13 | Captured push messages replay to the expected sky; a personal environment still hides them |
| 10. Editing | Setting or resetting region and parcel environments, uploading settings assets, editors | 12.3 | Out of scope until the rest is in use |

Phase 0 needs no network work at all. Phases 1 and 2 are CPU-only and can be done without logging in. Phase 3 is the first that needs a live session, and phase 6 is the largest and the one most worth splitting further once the rendering decision is made.

### Status of phases 1–4 (uncommitted)

- **Phase 1, settings data: done.** `src/environment.{h,cpp}` decodes sky, water and day-cycle settings from binary, XML or notation LLSD, with or without the `<? LLSD/... ?>` header, using the rules of section 2: a missing required key or a wrong type rejects the object, ranges clamp, haze comes only from `legacy_haze`. Numbers may be integers or reals where Second Life demands reals. A standalone sky or water that fails validation is rejected; Second Life uses it anyway (section 2). Legacy sky, water, day and region-reply formats convert as in section 7.
- **Phase 2, evaluation: done.** Sky and water blending (section 6), day-cycle sampling with wrap-around and empty-track fallback, day position from Unix time, sky track from altitude, and sun and moon directions. `cloud_shadow` is interpolated once, not twice as in the old viewer. The quaternion convention is checked against the reference capture of Deterministic Midday 2: rotating +X by its `sun_rotation` gives the direction Prism has always used for midday.
- **Phase 3, region environment: done for the region layer.** The capability request now includes `ExtEnvironment` and `EnvironmentSettings`. A session worker (`src/session_environment.cpp`, called from `src/session.cpp`) fetches the region's environment when the primary simulator changes (login, teleport, region crossing) or its capabilities arrive; the newest request wins. A reply with no usable day cycle, a failed request, or a region with neither capability shows the default day asset (section 14), fetched through ViewerAsset's `settings_id=`. Real replies are captured as fixtures (section 19). Not yet: re-requesting on `RegionInfo`, and recording environments in world replays. Replays show midday.
- **Phase 4, first visible result: directions only.** The World menu's new **Region** entry (Ctrl+Shift+X, Second Life's "use shared environment") is the default; each frame Prism samples the ground-level sky track at the current time and moves the light to its sun, or its moon when the sun is down. Colour and sky radiance stay at midday, as with the presets, until the section 19 rendering decision. Altitude tracks (always track 1 for now) and blended transitions between environments are phase 5. The viewer prints the region environment's source, name, day length, offset and position when it arrives; captures record `time_of_day` as `region` with `environment_source`, `environment_day`, `day_length` and `day_offset`.

Tests: `tests/environment_tests.cpp` (unit) covers decoding the reference sky and water fixtures (`fixtures/environment/`), validation, day sampling, blending, time, tracks, legacy formats, region replies and the fetch fallbacks with fake HTTP, and the captured grid replies: Second Life's classic legacy day (midnight at 0, sunrise in the east at 0.25, the sun overhead at 0.5, sunset in the west at 0.75) and the standard default day "3 hr day / 1 hr night #4", as a region reply and as the default day asset.

### Status of the parcel layer (phase 5, part)

Found 2026-12-02 at a parcel with a monochrome sky over a region with an ordinary blue day: Prism showed the region's day, since it never asked for parcels. Now the session's environment worker (`src/session.cpp`) also asks `ExtEnvironment?parcelid=<local id>` (`fetch_parcel_environment`, `src/session_environment.cpp`) whenever the agent's parcel or its `ParcelEnvironmentVersion` changes, on arriving in a region whose parcel is already known, and again with each region request, as the old viewer does (`llviewerparcelmgr.cpp`, `LLEnvironment::onParcelChange`). A reply with a usable day cycle for that parcel becomes the parcel layer; an environment without one, or about another parcel, removes it; a failed request, or a reply with no environment at all, leaves what is showing (`llenvironment.cpp` applies only a defined one). `Session::region_environment()` returns the parcel's environment (source `parcel`) over the region's, so captures record `environment_source` `parcel` and About Land shows the parcel's day, for the agent's own parcel only (another selected parcel shows the region's; the sky altitudes are always the region's). A new environment of either kind blends in from the sky on screen over 5 s (`src/main.cpp`, `frame_environment`), from what is showing when one arrives mid-blend; after a preset, the World menu's default day or plain midday it starts from what those drew (midday: at once); the teleport's 1 s blend is not separate. Altitudes and track choice are unchanged (track 1). `--capture-environment` saves parcel replies as `ext-environment-parcel-<n>.xml`. `fixtures/environment/parcel-monochrome.xml` is that parcel's sky and water as one keyframe, for `--environment-reply`.

### Status of phase 6a (uncommitted)

The region's sky now drives the sky, the light and the haze, and so do the World menu presets: each shows a keyframe of Second Life's standard default day, "3 hr day / 1 hr night #4", shipped as `data/environment/default-day.llsd` (the asset the grid serves; `lighting::default_day_position` gives sunrise 0.12, midday 0.5, sunset 0.875, midnight 0). Without that file the presets fall back to phase 0's directions. Replays without `--environment-reply` and renderer fixtures keep the old gradient sky and plain lighting: everything below is gated on `lighting::Atmosphere::enabled`, which only `lighting::sky_environment` (`src/sky_lighting.cpp`) sets.

- **Light.** Direction from the sky's sun, or its moon while the sun is down (section 3.7). Colour as Second Life's surfaces get it: `sunlight_color` divided by its largest channel when that exceeds 1, attenuated along the light's path through the haze, then converted to linear (`pipeline.cpp`'s `mSunDiffuse` and `atmosphericsFuncs.glsl`'s `sunlit`). The moon shares the colour, so nights are as dim and blue as the night keyframes make them. No direct light when neither body is up.
- **Sky.** `scene.hlsl`'s `atmosphere_sky` is section 16.3's dome formula, including the dome geometry and the 0.7 moonlight factor, times `sky_hdr_scale`. It is drawn by the water pass's sky, as before, and reflected through `sky_radiance`. Rainbow and halo are not added. `sky_lighting.cpp` has a CPU copy used for a rotationally averaged gradient (probe captures, the gradient fallback) and by the tests.
- **Ambient.** For a classic sky, Second Life's `amblit` only (the stored ambient raised by cloud cover, shaded slightly by `ambientLighting`). For a PBR-era sky, as Second Life's probes do: a probe's irradiance times the larger of the sky's probe ambiance and the probe's own, which an automatic probe has none of (`ReflectionProbes::constants`; `llreflectionmapmanager.cpp`, refParams), mixed with the grey `amblit` below an ambiance of 1 (`probe_lighting`: the grey `amblit` itself, not the stand-in below, which already holds that mix; mixed twice, it let the open sky's light into closed rooms). Under a classic sky no probe's irradiance is used, as in Second Life. Where no capture reaches (terrain, water, particles, probes off), the sky as the irradiance pass sees it stands in: Second Life's sky with no ambient light and its blues grey, fitted by the three-band gradient (`Environment::irradiance_sky`, `diffuse_sky`) so that it gives a surface facing up, level and down exactly the light that sky gives it, integrated over 80 directions round its glow. Until 2026-12-21 the gradient's overhead band was the sky straight up alone, which a sun near the zenith put in its glow's cap: Midday 3 and Foggy, given a probe ambiance, read 109 and 86 there against 0.4 at the horizon, and everything past the reach of a probe went white. The automatic probe's light also ended at a hard edge 128 m off; it now fades into the stand-in over the last quarter of that. Until 2026-12-02 the automatic probe had an ambiance of 0, so its capture went unused, and the stand-in was the sky as shown, ambient light and all: under Mindful Cove's sky (ambiance 4.71 and a large stored ambient) surfaces got 13 to 17 times Second Life's ambient light, about 4 EV. Rough reflections with no probe blur toward the sky as shown (`blurred_sky`), as Second Life's radiance captures hold it, no longer toward that ambient light.
- **Classic skies** (no `reflection_probe_ambiance`, which is every sky captured so far): Second Life's classic recombination in sRGB for legacy materials (`softenLightF.glsl`) and PBR materials (`deferredUtil.glsl`'s `pbrBaseLight`), the 1.35 sun boost and the final 1.1, which the sky, the clouds, the sun, the moon and the stars get too (`softenLightF.glsl`'s `final_scale` on `GBUFFER_FLAG_SKIP_ATMOS` pixels; `atmosphere_sky_second_life`, `cloud_linear`, `sky_bodies.hlsl`, `sky_radiance`); haze is not brightened; no ambient from probes; exposure fixed at 1 and no tone curve (`tonemap.hlsl` reads the mix from the exposure buffer). With a probe ambiance of 0, stored or missing, the tone curve is off and the final picture's sRGB values become 1 − (1 − c)^`gamma` (`postDeferredTonemap.glsl`'s `legacyGamma`; `tonemap.hlsl`, `skyGamma`), before photo mode's look; the Shadows parcel's sky has 0.86. While a sky blends toward a pre-PBR one, Second Life lerps the ambiance toward that sky's 0, so the curve starts only when the blend ends (`Sky::fading_probe_ambiance`); the tone curve is off from the start.
- **PBR-era skies:** Prism's existing non-classic equations with the sky's light; exposure bounded by 1/(2√γ) and 2√γ and metered as Second Life's shipped settings meter (`exposure.hlsl`: coefficient 0.5, not the code's fallback 0.175; surfaces at half their light, the sky and clouds in full; Second Life counts its forward-drawn surfaces, water and fullbright, as what lies behind them, so the meter reads the depth from before the water surface (water over the void or seen from below counts in full, over the sea floor at half), and a fullbright face with only sky behind it, in full there, is at half here; the glow buffer Second Life adds is left out); Hill ACES at 70%.
- **Haze** (section 16.2): `atmosphere_haze` on every lit surface, opaque or blended, and on the water surface seen from above, with Second Life's red-channel dimming and the normalised light colour its haze pass gets. Impostors bake it at capture, which uses the main camera's position. The sky is untouched.

Known differences: local lights under a classic sky also get the final 1.1 (Second Life adds them in separate passes, PBR ones at 0.9); the classic sun share uses Prism's shadow visibility where Second Life uses its shadow map term; the clamp of the light's elevation at −0.1 is kept, the eye-space quirks of section 16.2 are not (both use world space).

Skin diffusion under a classic sky: the light handed to the skin pass (`SkinSurface::irradiance`) is the classic mix the colour was built from, per unit of diffuse colour and with the final 1.1, so the pass only moves light between skin pixels. Before this, it got Prism's linear light while the colour used the sRGB mix, and its subtract-and-add pulled colour out of skin in blotches.

Checking it offline: `--environment-reply <file>` lights a replay with a captured `ExtEnvironment` reply instead of the region's, and `--day-position <0-1>` pins the time of day (both with `--time-of-day region`). The sky is drawn by the water pass, so use a replay recorded with water (version 12). Tests: `tests/environment_tests.cpp` checks the light, exposure bounds, sky and ambient values for the reference PBR sky and the captured classic day, including midnight moonlight and a sky with neither body up.

Not yet: clouds, rainbow and halo.

### Status of the sun, moon, stars and the sky in reflections (uncommitted)

- **The sky in reflections.** Reflection probe captures draw the sky with the same formula as the main view (`atmosphere_sky`, now in `shaders/atmosphere.hlsli` and used by `probe_filter.hlsl`), so shiny surfaces and probe ambient light see the glow around the sun and the darker sky opposite it, instead of a gradient averaged around the horizon. As in Second Life, the irradiance pass sees the sky with no ambient light and with `blue_horizon` and `blue_density` turned grey (their HSL lightness, (max + min) / 2, as Second Life's `max_vec`), and under the physical sky it draws Second Life's own sky, not the tables, which are fitted to the sky as shown, ambient light and all; the radiance pass sees the sky as shown. The captured surfaces see the same grey blues, in their sunlight's attenuation and their haze, and Second Life's haze rather than the physical one under the physical sky, as Second Life greys its blues for every shader in that pass (`Environment::irradiance_sunlit`). Surfaces in the irradiance pass get the `amblit` of no ambient, as Second Life's probes stand at ambiance 0 there: the share cloud cover adds, grey. The averaged gradient of the irradiance pass's sky remains for the no-probe fallback (Ambient, above). Discs and stars are not captured.
- **Sun, moon and stars** (`shaders/sky_bodies.hlsl`, drawn right after the sky under a region's sky; section 16.4). One draw of camera-facing quads: 1000 stars, then the sun, then the moon, so the moon covers the stars behind it. Second Life's sizes (disc radius 0.5 for the sun and 0.45 for the moon, times 0.1 and the scale setting, widened toward the horizon by up to 1.3 across and 1.2 up); the moon is its texture times `moon_brightness`, discarded where the texture's alpha is under 2/255 and faded in by 4·y² above the horizon (under the physical sky, over the first 3°, and each part of the disc over the first 1.7° of its own height, or a low moon ended in a straight cut at a horizon the haze hides), with the light of the air in front of it added, so it is never darker than the sky it stands in; the sun is its texture, never darker than the sky at its place, only when the sky names one (a null `sun_id`, as in the default day, draws no disc: the bright spot is the haze's glow). Each is drawn only while above the horizon. The plain disc the water pass drew at the light's direction is gone under a region's sky; fixtures keep it.
- **Stars** follow Second Life's field (x and y even in −0.5 to 0.5, z in 0 to 0.5, normalised; colours with red and blue 0.75 to 1; sprites 16 to 36 m on a 15000 m dome; turning 0.01° a second about the vertical; alpha = sprite alpha × smoothstep(0, 0.9, `star_brightness` / 500) × 32 × twinkle). The positions come from a hash, so they are the same every run. Twinkle differs on purpose (section 21): Second Life's flickers each star at random every frame; Prism's varies each star smoothly with two waves, more near the horizon, with the same mean of one half.
- **Textures.** `sun_id`, `moon_id` and `bloom_id` (the star sprite) are fetched as ordinary textures (`src/sky_textures.cpp`) while the sky names them. Until they arrive, or without an asset source (offline replays without a bundle), the moon is a plain grey disc and the stars soft dots of about the same strength; the sun is not drawn.
- **Brightness.** All three are raised as the sky is (1.1 under a classic sky, `sky_hdr_scale` under a PBR-era one), and a star is at most white, so bloom does not make lamps of them. Second Life draws the sun's texture over whatever the sky holds; near a low or hazy sun Prism's sky is brighter than the texture dimmed by the air, and the sun came out as a brown, grey or black disc in its own glow (2026-12-21).
- **Fog.** Volumetric fog's mist lies in front of all three as it does in front of the sky.

Checked offline with the captured default day: stars at night and dusk, the plain moon disc at moonrise. The real textures, their orientation and their brightness against Second Life are not checked; that needs a look in-world.

### Status of phase 6b (uncommitted)

Settings → Graphics → Volumetric fog: a checkbox (off by default), **Shadowing** (0 to 1, default 1), **Mist density** (0 to 1, default 0.2), **Mist starts at** (0 to 16 m, default 4) and **Ambient light in mist** (0 to 1, default 0.4). It only does anything under a region's sky (or a preset, which shows one); `--volumetric-fog <mist density>` turns it on for a run.

- **The volume.** `shaders/fog_volume.hlsl`, one compute pass after the sun's shadow maps are drawn and before probe captures and the main view (GPU stage `volumetric_fog`). One column per 8 × 8 pixel tile, 64 slices out to 64 m (the sun's shadow reach) at the square of their index, two shadow samples per slice, staggered by interleaved gradient noise that changes per frame only under temporal antialiasing, and spread across the column over two tiles (2026-12-21): all on the ray through its middle, they drew the edge of a hill's shadow in the haze in steps a tile high. Eight bytes per cell (an RG16F and an R11G11B10 volume): about 7 MB at 1280 × 720 and 30 MB at 2560 × 1440.
- **Second Life's haze, shadowed.** Per slice it keeps the share of the haze up to there that is lit by sunlight lying in shadow, weighting each step by what it adds to Second Life's (1 − atten) (its extinction times what lies in front of it). `atmosphere_haze` takes that share of the haze's sunlight (the `cs` and glow terms) away, keeps the ambient part, and composites in 6a's space. Past 64 m the share shrinks as the haze grows, since nothing further is shadowed. The share uses the green channel's extinction; over 64 m the three channels give nearly the same share. Shadowing scales the sun's share only: by moonlight all of the share in shadow is taken away, as a moon halo half kept showed on a wall in front of the moon (`fog_shadowing`). With nothing in shadow, or Shadowing at 0 by sunlight, the result is 6a's exactly: the haze formula itself now lives in `shaders/atmosphere.hlsli`, shared by both.
- **Extra mist.** Second Life's haze is thin up close: for ordinary skies 2 to 8 % of the image at 64 m, so shadowing it alone barely shows (as section 20 predicted). Mist density adds a uniform mist near the camera, 0.02 per metre at density 1, fading out over 32 to 64 m so it has no edge, then constant beyond. It is lit as the ground is, by the sky's sunlight and ambient light in the same units surfaces get them (a classic sky's 1.35 × 0.7 sun and amblit, with its final 1.1), scatters 80 % of what it meets, and scatters forward (Henyey-Greenstein, g = 0.5), so it is brightest looking toward the sun. A first version took the colour Second Life's haze reaches when thick; with Second Life's doubling in sRGB that is near white at midday, brighter than the lit ground, so midday came out far hazier than sunset at the same density. There is no mist within the start distance; it thickens to full density by twice that, so it has no edge, and since a shaft is a long column of lit air most of each stays in view. Without it, the mist covered things right in front of the camera, and toward the sun even a thin layer glows. It scatters only part of the ambient light (the ambient share): only the sunlit part makes shafts, the ambient part is the same veil in every direction. In shadow it loses the sunlight and half its ambient light (the shadow maps cannot tell an open shadow from a room, and shadowed air is usually also partly out of the sky's light). It lies over every hazed surface, the water and the sky, so shafts show against the sky too. It belongs to the region's air: under a sky whose own air scatters next to nothing (a space sky: densities, horizon colours or `max_y` 0) it fades out, whole from a fiftieth of what the default midday's air scatters straight up.
- **Where it applies.** Everything that calls `atmosphere_haze` (opaque and blended faces, the water surface from above) and the sky. Legacy terrain (the `materialFlags.x == 3` path) returned before the haze and the classic lighting; it now gets both, so it hazes and fogs like everything on it. Probe captures leave it off; impostor captures see it as the main view does, from the main camera. Underwater views are untouched.

Checked offline (`build/fog-check/`): fog on with density 0 matches fog off in the same frame; the air in an island's shadow darkens the mist over the water; the mist takes the sunset's colours. A debug render of the shadowed share confirmed the volume reads the shadow maps in the right place. Cost, from offline captures of the version-12 materials replay at 2560 × 1440, VSync off, fixed tick, default day at 0.8, RTX 5090 (medians of 1200 frames, `build/fog-check/perf-off` and `perf-on`): `gpu_volumetric_fog_ms` 0.18; `gpu_water_surface_ms` 0.184 off and 0.186 on, `gpu_transparent_ms` 0.212 and 0.215, so the lookup in shading is within noise there. That replay has little geometry; the opaque pass's share of the lookup is not measured, and nothing has been measured in-world or on a slower GPU. Not yet looked at in-world.

Not yet: shadow data beyond 64 m for long shafts; light from local lights in the fog; ground fog (height falloff); temporal reprojection of the volume, which would allow fewer samples or a finer volume for the same cost.

### Status of the physical sky (experimental, uncommitted)

Settings → Graphics → **Physical sky**: the **Physical sky (experimental)** checkbox, off by default, and the look's settings below it (`src/physical_sky_settings.h`), all live and saved, with Reset restoring the tuned look; `--physical-sky` turns it on for a run and `--physical-sky-absolute` turns it on with a fixed gain (below). Captures record `physical_sky`, `physical_sky_mode` (`off`, `matched` or `absolute`) and each of the look's settings as `physical_sky_<name>`. It only does anything under a region's sky or a preset. Off, every image is Second Life's as before: the shaders branch on a flag (`atmosphereGlow.z`) that is zero, and the CPU path is unchanged. This is the hybrid of section 21: a physical atmosphere whose inputs come from each sky's own haze values.

- **The model.** Hillaire's lookup tables (2020), built on the GPU each frame the sky is on (`shaders/physical_sky.hlsl`, GPU stage `physical_sky`), before the volumetric fog, probe captures, impostor captures and the main view: transmittance (256 × 64), multiple scattering (32 × 32), its heights at the cube of their index so that thick fog's lowest few hundred metres have rows of their own, a sky-view table for the camera's height (256 × 128, six slices: for each body its Rayleigh single scattering, its haze single scattering without the phase, which is taken at lookup, and its light scattered more than once), a one-group summary, and from those a haze table for the same height (256 × 128, five slices; Haze on surfaces, below). The first two depend only on the haze values and are rebuilt only when those change (every frame during a day cycle). Single-precision tables where the device filters them, half floats otherwise. An Earth-sized planet (radius 6360 km, atmosphere 100 km) with Earth's Rayleigh (8000 m) and Mie (1200 m) scale heights and ozone layer. The camera's height above the water sets the table's height, so the sky darkens and the haze thins as the camera rises; the planet's curvature lowers the horizon. Both bodies light the sky, the sun also from below the horizon (twilight); the moon at 0.7 × 2.5e-6 of the same colour, so that it shows only once the sun's light has gone.
- **Mapping** (`src/sky_lighting.cpp`, `physical_atmosphere`; metres). Second Life's slab, `max_y` thick at `density_multiplier` times each density, keeps its vertical optical depth over each layer's scale height. In the tables nothing absorbs except ozone: the Rayleigh layer's extinction, all of which scatters, is `blue_density` × `density_multiplier` × `max_y` / 8000 per channel times `blue_horizon`'s hue (divided by its largest channel, then made linear); the haze's is `haze_density` × `density_multiplier` × `max_y` / 1200 × min(1, `haze_horizon` / 0.5), scattering 95 % of it. Ozone is Earth's layer times the air's blueness, so grey or tinted air has no lavender cast: the Rayleigh layer's blue over its red (1 for grey air, about 5.5 for the default sky) mapped from 1 and 5.5 to 0 and 1 and held there; the tables take it times the **Ozone** setting (0–2), the light on surfaces as it is. `glow` sets the haze's forward scattering: the Henyey-Greenstein g whose ratio between 5 and 60 degrees from the sun matches the glow's, shifted so the default glow gives Earth's 0.8. `sunlight_color` is the light above the atmosphere: the colour surfaces get, at the brightness Second Life's sky uses. For the default day's midday the Rayleigh optical depths are about 0.040/0.073/0.220 (Earth's 0.046/0.108/0.265).
- **Light on surfaces.** The same colour as before, through the physical atmosphere from the camera's height instead of Second Life's flat formula, with Second Life's own optical depths (untinted, a quarter of the haze, which mostly scatters forward and still lands near the beam) plus ozone at the air's blueness's share (above). Straight up this is Second Life's attenuation plus ozone; at the default day's midday surfaces are within a few percent of Second Life's; toward the horizon the round planet lets more through, and below it nothing. The switch from sun to moon is Second Life's.
- **Brightness and colour: two gains** (`shaders/physical_sky.hlsl`, `summary`). Classic skies keep a fixed exposure and no tone curve, and a physical sky is a few to thirty times darker than Second Life's against sunlit ground, falling by orders of magnitude through twilight. The summary pass therefore fits the tables to Second Life's own sky. The sky's gain is per channel: over directions more than 45 degrees from the sun and away from the moon, the mean of Second Life's sky in each channel over the physical sky's, bounded to between a quarter and four times the luminance ratio and moved `colourMatch` (1) of the way from the luminance ratio, so the sky away from the sun takes Second Life's colour as well as its brightness (`blue_horizon` as a scattering hue does not reproduce the hue Second Life's formula ends with, which multiplies it by reddened sunlight in sRGB). It applies to the sun's Rayleigh and multiple scattering, the moon, the haze and the gradient. Near a low sun a physical sky is many times brighter than far from it, so one far gain made a white ball 25 to 30 degrees across at sunset (seen in-world). A logarithmic highlight curve on the physical sky's luminance, in units of the display's white, handles that (`physical_highlight`, `shaders/physical_sky.hlsli`): unchanged up to a start (0.47 of white), above it start + k × ln(1 + (L − start) / k) with k = strength × start and strength 0.25, so white is reached only near 24 times the start and brightness keeps falling away from the sun across the whole bright area instead of forming a plateau; and as it compresses, the colour goes toward white of the same luminance by whitening × (1 − √compression), whitening 1.4, as an overexposed source does. The curve leaves the start with slope 1 and the compression with slope 0, so neither the brightness nor the whitening has a break in its gradient there; an earlier form, start × (1 + strength × ln(L / start)), dropped from slope 1 to the strength at the start, and the eye picked the break out as a pink arc 25 to 30 degrees from a low sun and as vertical edges below the horizon. An earlier version fitted compression factors in zones around the sun; Second Life's own near zone is a white ball, so it never engaged by day and only darkened a dome around the set sun at dusk, and was removed. The glow's gain, for the sun's single haze scattering, is one number, so the glow keeps its physical colour: on a ring 2 to 15 degrees from the sun, above the horizon, a ten-step bisection between 0 and the sky's largest channel gain makes the mean shown luminance (after the curve, clamped to white) match Second Life's clamped the same way, so Second Life's glow far above white does not drive it; then times the glow setting. White is the level that reaches white after the exposure in force and the tone curve: 1 / exposure under a classic sky (exposure fixed at 1, so 1), about 1.3 / exposure with Second Life's tone curve blended at 70 % under a PBR-era sky; the summary pass reads the last frame's exposure and passes white on (`physical_white`). The curve and the gains apply wherever the sky is used: the view, reflections, haze, the fog's sunlit share and the gradient. Shape, twilight and altitude are physical; brightness and the sky's colour are the creator's. `--physical-sky-absolute` uses a fixed gain of 32 for both (the default day's midday), so the physical fall in brightness shows: twilight goes black under a classic sky's fixed exposure.
- **Through twilight.** Sun and moon have gains of their own, handed over by `dusk`, the square of a smoothstep from 12° below the horizon to level: the sun's share is fitted to Second Life's sky as lit by a sun just under the horizon times `dusk`, the moon's to its moonlit sky times the rest (`physical_sky_light`; the sun's share of the gain is in the summary's `.w`). One gain for both followed Second Life's switch from sun to moon at the horizon: the sky lost half its brightness in one step at sunset, then brightened again from 8° to 12° down as the ever fainter twilight was scaled up to the moonlit sky. The colour match falls to 0.4 of its setting below the horizon, where matched channel by channel it made dusk green. The moon's haze lobe is scaled by `moon_brightness` (`physical_halo`), as its glow is in Second Life's sky. The sun's share is held to a few times the moonlit sky (twice at 2° down, any amount at the horizon): in thick haze Second Life's sky falls ten times and more at sunset, and stock Gelatto, made with the sun 1.8° down, came out as a bright dawn. The ambient light fades alike: the probes' irradiance pass and the light where no capture reaches still turned from sun to moon at the horizon, and the ground dropped to a third at once (`twilight_sun`, `twilight_moon` in `src/sky_lighting.cpp`).
- **The sun's spot.** The haze's phase at lookup has two lobes: the glow's (g from `glow`) and a narrow core (g 0.98) with 0.2 of it (`physical_glow_phase`, `shaders/physical_sky.hlsli`; both are settings). The table stores the haze's single scattering without its phase, so the core costs nothing and stays sharp to the table's resolution in elevation and azimuth (256 × 128).
- **Fallback.** Where the raw physical sky's mean is below 1e-5 of the moon's brightness as a source (no body can light it, or `max_y` is 0), the sky and its haze blend to Second Life's, so nothing is amplified out of nothing.
- **Everything that shows the sky** reads the same tables: the main view's sky and water, reflections and probe radiance captures, and the gradient a rough reflection with no probe blurs toward (`blurred_sky`). Probe irradiance captures and the ambient light where no capture reaches (with ground three tenths white below it, lit by that sky and by the sun or moon, since 2026-12-21: Second Life's sky goes on below as haze, and under a night sky walls in the shade turned five times darker past the camera's probe) use Second Life's sky as its irradiance pass sees it: the tables are fitted to the sky as shown, ambient light and all, and greyed they lit surfaces about as brightly as that, many times Second Life's ambient light under a sky with much ambient. Below the horizon the sky is the horizon's, as Second Life's nearly is.
- **Haze on surfaces** (`scene.hlsl`, `physical_haze`). Over `distance_multiplier` times the distance, the two exponential layers from the camera's height on a flat ground, thickened to the region's fog, dim the surface in all three channels, and the sky is added in proportion to how much of the sky's whole ray that stretch makes up, (1 − T(d)) / (1 − T(whole ray)). Below the eye's level that is the sky in that direction (the horizon's, below the horizon). Up to 15° above it, it is the sky level with the eye in that compass direction, with the sun's glow and the moon's haze lobe still toward the surface (`physical_haze_sky`, `physical_sky_parts_from`: both bodies' haze phases are taken at lookup). The moon's slice once held everything the moon gives with its lobe toward the texel, and rescaled by the lobe toward the surface over toward the level ray, its Rayleigh and multiply scattered light went up with the lobe: about 16 times for a moon 30° up, its glow on a wall in front of it 3 to 4 times too bright. The air near the eye is lit alike whichever way the eye looks, while the sky's rise and fall just above the horizon comes from air kilometres off; taking the sky in the surface's own direction laid that gradient over fogged hills as a band along the horizon (Shadows parcel, 2026-12-02: a mountain 300–400 m off went from 110 at +3° to 95 below the eye's level in sRGB; now an even 97 to 95, the sky unchanged). Fogged hills above the eye so end at the level sky's colour against a sky that keeps its band. From 15° to 45° up the level sky gives way to the sky in the surface's direction (overhead every compass direction meets, and a level read there would fan out from the zenith), and it gives way too as the surface's own stretch of air, at its real distance, makes up more of the whole ray toward it (the green channel's optical depths), which within the draw distance is a few hundredths. With volumetric fog on, the fog volume measures the shadowed share with the physical air at the camera's height, and the shadowed share loses the light the air scattered once from the body casting the shadows: the sun while it is up, the moon after it sets (`physical_sky_surface_lit`, as `light_direction` picks). Taking only the sun's away left the moon's glow over a wall in front of it, as though seen through the wall (2026-12-02): the air between the eye and the wall lies in the wall's shadow. Light scattered more than once stays. The mist is unchanged. The thickening (`fog_scale`, `src/sky_lighting.cpp`; `physicalMoonSource.w`) makes the haze at the ground as thick as Second Life's own, by luminance: (`blue_density` + `haze_density`) × `density_multiplier` (`atmosphere_extinction`; the distance multiplier stretches both alike) over the layers' sea-level extinction, times the **Region's fog** setting's share (1 by default, at most 64 times); the haze keeps the physical colour and still thins with height. Without it the physical haze was 2 to 3 times thinner than Second Life's (2.9 under the Shadows parcel's sky). The share is taken of the whole ray thickened alike, so a surface above the camera does not take more of the sky than its part of the ray. The fog volume's air is thickened alike; clouds keep their own haze. In-world at the Shadows parcel (spot `shadows-monochrome`, 2026-12-02), sRGB means against the old viewer, Region's fog 0 / 1 / old: the nearby wall 55 / 65 / 74, near ground 31 / 37 / 41.5, far mountains 80 / 98 / 123, the sky above them 98 / 97.5 / 99. The rest of the gap is the old viewer's own eye adaptation on classic skies (`RenderEyeAdaptationEnabled`, on in that fork, not in stock SL) and the physical horizon's darker colour, which the haze converges to. Under a classic sky the sky this haze meets carries the 1.1 (the summary fits the sky as shown), so the physical haze is that much brighter than Second Life's, which is never brightened; the clouds' ambient light from the gradient leaves it out. Impostor captures bake this haze as they baked Second Life's, from the main camera; probe captures haze their geometry once, from the probe, with the main camera's height for the air. **The haze table** (2026-12-04; `physical_sky.hlsl`, `haze`; `scene.hlsl`, `physical_haze_light`): all of the above that depends only on the direction from the camera is worked out once a frame for every direction instead of at every pixel: the sky toward the surface and the sky level with the eye in that compass direction, each without the sun's core and with the lobes toward the surface; the part of each that shadows take away; and what the whole rays toward both take out. Its columns are the sky-view table's azimuths; its rows run from straight down to straight up as v = √(1 − √(1 − |sin elevation|)) either side of level, so they are densest at the horizon and finding a row takes no inverse trigonometry (`physical_haze_uv`, `physical_sky.hlsli`). A pixel reads it two to five times; before, it read the sky tables up to 32 times, with the angles that find the place in them and the phase functions' powers. The distance still enters at the pixel (the stretch's own optical depth, the fog volume's shadowed share), so nothing about the haze's model changes; in the offline replay pictures with the table and without differ by one step of 255 on 0.02 % of the ground's pixels, and in-world by no more than two pictures of the same setting. At Mindful Cove it took about 0.65 ms off a 15.5 ms frame (`doc/performance/2026-11-10-rendering-review.md`). The agent switch `debug.haze_table` false puts the per-pixel reads back (`physical_haze_light_untabled`) for a comparison.
- **Sun, moon and stars** are dimmed by the air toward them as against overhead (`sky_bodies.hlsl`).

Checking it offline: the same replay and settings as phase 6b, with `--physical-sky`:

```
build\release\Release\prism.exe --hidden --world-replay build\materials-20261112-085358-1728.events --asset-bundle build\materials-20261112-085358-1728-assets --fixed-tick --no-vsync --frames 600 --view-size 1280 720 --time-of-day region --environment-reply fixtures\environment\region-default-day.xml --day-position 0.875 --camera-local 128 128 60 -1 0 .15 --physical-sky --capture build\physical-sky\sunset.bmp
```

A bounded run prints the summary pass's gains and fallback (`Physical sky: ...`). Side-by-side sheets are in `build/physical-sky/`. Tests: `tests/environment_tests.cpp` checks the mapping, the light on surfaces against Second Life's, and that the sky is unchanged with the setting off.

Cost, offline, the version-12 materials replay at 2560 × 1440, VSync off, fixed tick, default day at 0.8, the camera over the island looking west, RTX 5090 (medians of 3500 frames, `build/physical-sky/perf-off` and `perf-on`): `gpu_physical_sky_ms` 0.025 with the haze values fixed (only the sky-view table and the summary are rebuilt); `gpu_scene_ms` 0.62 off and 0.67 on; `gpu_opaque_ms` 0.055 and 0.061, `gpu_transparent_ms` 0.098 and 0.102, `gpu_water_surface_ms` 0.069 and 0.072. Not measured: the transmittance and multiple-scattering rebuild during a moving day cycle, a built-up region, slower GPUs.

Constants: `physical_colour_reference`, `physical_mie_albedo`, `physical_surface_mie_share`, `physical_moon_source` and `physical_absolute_gain` in `src/scene_lighting.h`; `glowInner`, `glowOuter`, `bisections` and `summaryFloor` in `shaders/physical_sky.hlsl`. The look's settings (colour match, brightness match, the highlight curve's start, strength and whitening, the sun core's share and width, the glow's strength, the haze and air amounts, the altitude effect, the region's fog and ozone) are in `src/physical_sky_settings.h` with their ranges; the haze and air amounts scale the tables' layers on the CPU (so the tables are rebuilt), as ozone's share does (`physicalMie.y`), the altitude effect scales the camera's height for the tables and the light on surfaces, and the rest reach the shaders through the summary pass's constants and its output (`physicalSummary[6]` and `[7]`).

Known differences and not yet: at midday the horizon's blue is still above 1 under a classic sky's fixed exposure, since the colour is matched on the mean away from the sun, not on the horizon; below the horizon the sky repeats its lowest row, which at dusk is dark (the grazing ray crosses air in the Earth's shadow), so far water under an orange horizon is slate; the moon's light on surfaces still switches at the horizon as in Second Life; a coloured sky's tint drives scattering only, so purple air passes green light to surfaces through Second Life's own optical depths; the ground is not modelled below the horizon; clouds, rainbow and halo are not drawn in either sky.

### Status of the clouds (uncommitted)

Settings → Graphics → **Clouds**: Clouds (Off, **Flat (Second Life)** by default, Volumetric), Quality (Low, **Medium**, High), and sliders that leave a region's own look alone at their defaults. `--clouds off|flat|volumetric` and `--cloud-quality low|medium|high` set them for a run, and every slider takes its id as a flag (`--cloud-altitude 1000`). Captures record `clouds`, `cloud_quality` and each slider as `cloud_<name>`. Everything takes effect at once. Clouds only show under a region's sky (or a preset), never under the water; fixtures and the world smoke test draw none.

| Slider (flag) | Range | Default | What it does |
|---|---|---|---|
| Cloud base height (`--cloud-altitude`) | 500–8000 m | 4200 | Bottom of the volumetric layer, above the region's zero. The default is above the 4096 m build ceiling, so no skybox sits in cloud |
| Layer thickness (`--cloud-thickness`) | 300–3000 m | 1500 | Depth of the volumetric layer |
| Extra cover (`--cloud-coverage`) | −0.5–0.5 | 0 | Added to `cloud_shadow` (both modes, and to the ambient and sky terms the clouds use) |
| Thickness inside (`--cloud-density`) | 0.25–4 | 1 | Volumetric: times the extinction. Flat: opacity as 1 − (1 − alpha)^value |
| Cloud size (`--cloud-size`) | 0.25–4 | 1 | Times `cloud_scale` (both modes) |
| Wispy edges (`--cloud-detail`) | 0–3 | 1 | Volumetric: how far the finer noise wears the edges |
| Sunlight (`--cloud-sunlight`) | 0–3 | 1 | Times the sun or moon light on the clouds |
| Sky light (`--cloud-ambient`) | 0–3 | 1 | Times the ambient light on the clouds |
| Silver lining (`--cloud-silver`) | 0–3 | 1 | Times the part of Second Life's glow that rises toward the light |
| Self-shadowing (`--cloud-shadow`) | 0–3 | 1 | Volumetric: times the shading toward the light. Flat: times Second Life's self-shadow (alpha2) |
| Drift speed (`--cloud-drift`) | 0–5 | 1 | Times `cloud_scroll_rate` |
| Distance haze (`--cloud-haze`) | 0–3 | 1 | Times the haze path in front of the clouds |
| Highlights (`--cloud-highlights`) | 0–2 | 1 | Volumetric: luminance above 1 − 0.3 × value of the display's white (1 under a classic sky, about 1.3 / exposure under a PBR-era one: `cloud_white`; it was 1 under both, which greyed lit clouds under PBR-era skies) grows only as start + k ln(1 + (L − start)/k), k = 0.1 × start, so lit tops and clouds near the sun keep their shape. 0 clips as Second Life does |
| Moonlight (`--cloud-moonlight`) | 0–10 | 4 | Volumetric: moonlight at `moon_brightness` × 0.7 × value; Second Life's clouds get none (0) |
| Reflections, Shiny surfaces (`--cloud-reflections`) | 0–1 | 1 | How much of the clouds shiny surfaces reflect. The water has its own switch: Water → Reflections → Cloud reflections (`graphics.water.cloud_reflections`), on by default. With both off no picture of the clouds is drawn for either |

Brightness at the defaults never exceeds Second Life's own flat cloud: its colour is clamped to 0–1 and doubled in its sRGB units, as `cloudsF.glsl` does; the clamp rises only when Sunlight or Sky light is set above 1. Volumetric clouds then pass through the Highlights curve. `--camera-turn <degrees a second>` turns the camera during a run, for checking offline that nothing smears.

- **Inputs** (`src/cloud_field.cpp`). The sky's cloud values after blending. The scroll offset is the viewer's (section 11): each frame it moves by the frame time × `cloud_scroll_rate` / 100 × Drift, a rate of exactly (0, 0) resets it, and it is added to `cloud_pos_density1` with x negated (`llsettingsvo.cpp`). A sky draws no clouds when it names no cloud texture (current or next), its `cloud_pos_density1` z is 0, or no part of the noise can rise over the threshold: 0.5 + 0.5 × `cloud_pos_density2` z + 2 (cover − 0.25) ≤ 0, with variance able to raise a negative threshold to 0. As in Second Life, a `cloud_shadow` of 0 alone does not hide every cloud. A sky with no texture of its own shows the one it blends toward. Cloud textures are fetched through `SkyTextures` (two more slots, mips made in linear values) only while clouds are on; until one arrives, and offline where the replay bundle holds none, a generated stand-in (smooth tiling noise, mean 0.5, deviation 0.22) is used. The real texture's look is not yet checked.
- **Flat** (`shaders/clouds.hlsl`, `flat_cloud`). Second Life's dome layer per sky pixel: the dome's texture coordinates (`llvowlsky.cpp`, `cloudsV.glsl`), its four samples, variance, threshold, the x10 ramp and smoothing, the self-shadow sample offset toward the light, the colour from sunlight through half the air × glow plus the cloudy ambient × `cloud_color`, the haze in front through the square root of the dome's transmittance, clamp and ×2, alpha faded by `altitude_blend_factor`. Departure: Second Life blends it into its sky in sRGB (inferred from its targets); Prism blends in linear light, which makes thin edges a little lighter. Highlights do not apply to it.
- **Volumetric**. A flat-earth layer `altitude` to `altitude + thickness` above the region's zero. Its billows are fixed to the world (the grid position comes from the scene origin's region handle, so neighbouring regions continue the pattern); its cover is centred on the eye, as Second Life's dome is (`cloud_cover_uv`), so the patch of the sky's texture overhead is the one its creator saw. Fixed to the grid too, the cover over a region was whatever patch its place picked: over Mindful Cove, clear sky where Second Life shows its deck (2026-12-02), and over the Shadows parcel (spot `shadows-monochrome`) clouds off to within 0.2 in sRGB, where its coverage of 0.92 at density 0.16 is a full overcast in Second Life, darker than the sky below about 20° (its `cloud_color` is 0.055): with the deck back, the sky above the mountains there went from 98 to 85 in both flat and volumetric clouds, the surfaces unchanged. The cover's patterns are tens of kilometres across, so the eye moving through them shows nothing. The sky's cloud texture is laid over it at the angular size Second Life's dome gives it overhead, seen from the water to the middle of the layer: one repeat every 50 × `cloud_scale` × height metres (about 100 km at the default 0.42, so it drifts at Second Life's angular speed, about 190 m/s). Second Life's opacity formula on that texture is the cover; 3D noise (64³, tiling, Perlin-Worley with three Worley octaves for erosion, with mips) shapes billows inside it, tall where cover is full and low and flat where it is thin (the noise also moves the place the cover is read at, up to about 0.7 of a billow, or each patch of the flat cover stands up as a column: cubes and curtains wherever `cloud_pos_density2` z is 1), eight billows to a noise tile of a whole number of tiles per sixteen repeats, the noise's cube turned 30° from level so the layer cuts it aslant (level, every tile of the layer was the same, about 6 km apart at the defaults, and a deck ran to the horizon in straight rows). `cloud_pos_density1` z is in the cover (Second Life's x10 ramp) and not again in the extinction: taken twice, Mindful Cove's 0.09 made its layer eleven times thinner than its flat clouds (2026-12-02). Soft cover, from a gentle ramp, is in Second Life a translucent veil over the whole sky as opaque as the cover, which the billows left nearly empty (Mindful Cove: cover 0.2 to 0.35 over most of its sky, a few puffs instead of its salmon deck). A thin veil, 0.09 × cover × the billows' height profile, takes over wherever it is denser than they are (`cloud_veil`): through the default layer it lets through about what the flat cloud does, half at cover one half at the same density setting. The view's march thins it by the ray's slant (no less than 0.05), so its opacity is the same at every height in the sky, as Second Life's veil is; as a slab it was near solid low in the sky wherever the cover was partial. It is lit as the flat cloud is, without the billows' powder or darker base. The coverage table below was measured before it. Lighting is Second Life's flat-cloud lighting in its own units: the half-air sunlight × its glow (the phase), shaded toward the light by a short march (counted at a fifth of the view's extinction, with two weaker octaves for light scattered more than once, normalised so an unshaded edge gets exactly the glow), plus the cloudy ambient shaded from above and darker low in the layer, × `cloud_color`; then the haze in front as the flat layer has it, over the haze path to the cloud; far off it takes the sky's colour (from 30 to 180 km) and ends at 300 km, so a full deck meets the horizon. A cloud is as opaque as the march finds it. (It was once capped at Second Life's cover at its thickest point along the ray, and at the opacity Second Life's dome gives its clouds, `altitude_blend_factor`, about 0.35 to 0.7. The first left see-through patches wherever the cover dips inside a cloud, the second let stars and the moon's glow show through thick cloud, so both were dropped; thin cover already makes thin cloud in the density.) The air in front of a cloud is shaded by the layer: the sun's haze glow and the moon's light are taken away (before the highlight curve) as much as the layer's cover, at a coarse 3 km footprint, blocks the light's rays to that air, fading out as the light sinks below about 17 degrees (a low sun lights the air under a deck from the side) (`cloud_air_lit`, four samples crowded toward the eye), so no glow of a hidden sun or moon is laid over the cloud. The volumetric fog's mist is shaded the same way, by the cover over the eye, which the clouds write to a 1x1 target for the next frame's fog volume (`cloud_eye_light_ps`).
- **Bright clouds.** With Highlights on, a cloud's light is held against the display's white by a logarithmic curve (`cloud_highlights`) and goes toward white as it is held, the less the more strongly the light is coloured, so a cloud in front of a white sun is white and a sunset's keeps its orange. Toward the horizon, over 60 to 240 km, the layer's shade on the sun's glow goes too; kept to its end, the whole glow came back in a white bar under the last clouds (2026-12-21). Under the physical sky the curve does not start below 1.2 times the sky's own mean as shown: where automatic exposure brings a bright sky to 0.6 of white, clouds held to 0.65 vanished in it.
- **Night.** Second Life's flat clouds at night: the light is the moon, the glow factor is `moon_brightness` / 4, below 1, so `cloudsF.glsl` sets the glow to 0 and the clouds get no direct light at all; what remains is the ambient light raised by cover, × `cloud_color`, seen through the haze. The flat layer is that exactly: on the default day at midnight it is about three times the sky's brightness (sRGB 16–18 against 5), dark but visible. Volumetric clouds get the same ambient light plus the moon (a departure, the Moonlight setting): moonlight is `sunlight_color` through half the air × `moon_brightness` × 0.7 × Moonlight, with the glow's shape toward the moon (held below 4); at the default 4 they are as bright as the flat layer looking away from the moon and brighter toward it. The moon's light is divided by its largest channel past 1, as surfaces get it, and under the physical sky it comes in from 2.4° to 12° of the sun's depth: a dusk sky still has the sunset's `sunlight_color`, and its clouds lit up brighter than the sunset's, in one frame.
- **Physical sky.** Under the physical sky, both modes take their light from its tables: the sun as a source for the sky through the transmittance table from the clouds' height (the middle of the layer; 2 km above the eye for the flat layer), over the same table overhead from the ground, so clouds keep the sun after the ground has lost it and until the planet's shadow reaches them (at 4.2–5.7 km about 2.2° below the ground's horizon); the glow's shape toward the sun as the phase; the ambient light from the summary's gradient (between horizon and zenith) raised by cover; the moon as under Second Life's sky; and the physical haze in front (`physical_haze`'s form: the air from the eye dims the cloud and the sky toward it takes its share of the whole ray), over the haze path times the default sky's 0.8 rather than the sky's own `distance_multiplier`, which is for surfaces: Second Life's clouds never use it, and the Shadows parcel's 20 buried every cloud under the whole sky. Clouds stay behind objects past the draw distance there (the mountains 300–400 m off change by at most 3 of 255 with clouds on, the sky above them by 26).
- **Over time.** The volumetric target (half the window's size; Low a quarter) is filled by two passes. The march (`cloud_march_ps`) marches one pixel of each 2 × 2 square a frame, in turn (High too since 2026-12-03, where it marched every pixel; the agent switch `debug.cloud_high_quarter` set to false brings that back), with noise that changes each frame; it writes light and transmittance and the cloud's distance. The resolve (`cloud_resolve_ps`) takes the marched pixel at a quarter weight and every other pixel from the last frame's target, carried to where it now is: this frame's ray to the cloud's distance, moved by the eye's step and back by the clouds' drift (the change in `cloud_pos_density1` times the pattern's size), through last frame's projection; the carried value is held within what this frame's marched pixels around it span, so a change shows at once and nothing smears. History is dropped when the quality, the pattern size or the grid origin changes, the eye jumps more than 500 m, or clouds were off.
- **Pass order** (`src/renderer_clouds.cpp`). The march and resolve (GPU stage `cloud_march`) after the opaque pass and its screen passes, before the blended faces: 64 steps (Low 32, High 96), up to twice that on long paths, 5 toward the light (4, 6), stopped at the farthest opaque surface under each pixel and the marched pixels next to it (without those, roofs and trees against a cloud had a rim of clear sky). The composite (`cloud_composite`, nested in `transparent`) right after the water surface, before the near-side blended faces: scene × transmittance + light, with volumetric fog's mist kept in front; pixels whose surface is nearer than the layer keep their own colour. The water surface writes 0.9999999 where it lies past the 1024 m far clip; that depth counts as sky. The capture manifest's `cloud_texture` says what the clouds were drawn with when the capture started: `asset`, `stand-in` or `none`.

Checked offline (`build/clouds/`, `make_sheets.py`; the version-12 materials replay with `region-default-day.xml` at 1280 × 720): flat against none and volumetric against flat at five times of day; looking up; cover, scale, density, variance and detail variants; a tinted `cloud_color` and a null `cloud_id` (no clouds); below, inside, near the top of and above a layer lowered to 1000–2500 m. The flat layer and the volumetric layer put the same clouds in the same places overhead. Round 3 (`sheet3-*.png`): the times of day again; layer views with an overcast deck and the afternoon with Highlights at 0; the physical sky at sun +3°, 0°, −1°, −2° and −4° (and −4° with the layer at 8 km), against Second Life's sky; midnight, brightened four times for viewing.

Coverage and colour against the flat layer, same frames (`build/clouds/coverage.py`; pixels of each band of elevation, "covered" = opacity above one half, luminance and chromaticity of covered pixels, linear):

| View | Band | Covered flat / vol | Mean opacity flat / vol | Luminance flat / vol |
|---|---|---|---|---|
| Midday, west | 5–20° | 0.22 / 0.32 | 0.16 / 0.22 | 0.85 / 0.65 |
| Midday, west | 20–45° | 0.83 / 0.89 | 0.60 / 0.63 | 0.75 / 0.52 |
| Midday, up | 20–45° | 1.00 / 1.00 | 0.71 / 0.71 | 0.62 / 0.51 |
| Midday, up | 45–90° | 1.00 / 0.97 | 0.72 / 0.70 | 0.62 / 0.60 |
| Sunset, west | 5–20° | 0.24 / 0.34 | 0.23 / 0.33 | 0.73 / 0.62 |
| Sunset, west | 20–45° | 0.85 / 0.89 | 0.85 / 0.88 | 0.50 / 0.53 |
| Sunset, up | 20–45° | 1.00 / 1.00 | 1.00 / 1.00 | 0.25 / 0.29 |
| Sunset, up | 45–90° | 1.00 / 0.98 | 1.00 / 0.96 | 0.20 / 0.26 |

Opacity now follows Second Life's (round 3: the dome's opacity cap). Volumetric clouds still cover a little more toward the horizon (side views fill the gaps). Brightness of covered pixels is −31 % to +29 % of Second Life's: darker at midday seen from the side (the undersides), brighter and redder overhead at sunset (chromaticity x 0.48 against 0.37); six of the eight bands are within a quarter.

Cost, offline, the same replay at 2560 × 1440, VSync off, fixed tick, default day at 0.8, camera over the island looking west, RTX 5090, medians of 2400 frames after 600 of warm-up (`build/clouds/perf-*`): after round 3: `gpu_cloud_march_ms` (march and resolve) 0.134 Low, 0.324 Medium, 0.815 High; `gpu_cloud_composite_ms` 0.024 flat, 0.012 volumetric; `gpu_scene_ms` 0.625 off, 0.652 flat, 0.778 Low, 0.984 Medium, 1.621 High. The scene's rise over off is the cloud stages plus 0.000 (flat), 0.001 (Low), 0.012 (Medium) and 0.142 ms (High) outside every stage timer; before the march was split over frames Medium's was 0.073. That part grows with the march's own cost (about a sixth of it at High) and was not traced further. Not measured: in-world scenes, other views and times, other GPUs.

**In reflections** (since 2026-12-21; before it, water and shiny things mirrored the sky without its clouds: a red overcast over a blue sea). Every path that reflects the sky drew only the bare sky: the water's planar picture, the far water, the reflection probes and the fallback where there is no probe. The clouds are laid over the screen afterwards, so no reflection saw them. Now:

- **The picture** (`shaders/cloud_panorama.hlsl`, `cloud_panorama_ps` in `clouds.hlsl`, `Renderer::prepare_cloud_panorama`). The sky's upper half, folded into a 512 × 512 square whose border is the horizon, with finer rows there: light, and how much sky comes through. It uses the same march (48 steps, 4 toward the light, whatever the Quality) or the same flat layer as the main view. One tile of 64 × 64 is drawn a frame, so a picture takes 64 frames; there are three, the one being drawn and the last two, and the shaders fade from the older to the newer, both carried along by the clouds' drift since they were drawn. A cloud or light that jumps (a teleport, a changed setting) draws the whole picture in that frame, and reflections show it from the next. With volumetric clouds the tile is drawn beside the main march, with no barrier between them: a march is a long chain of texture reads, so a tile alone held the GPU for 0.17 ms with most of it idle. The mips are made once, when a picture is whole.
- **The water from high up** (`shaders/water.hlsl`, 2026-12-23). Past twice the draw distance the water was drawn as the sky, clouds and all, sharp and at full strength, which from a few hundred metres up was all of it: a perfect mirror at any height. Now:
  - The sky takes over only toward the horizon (from 8 degrees below level, whole at 1). Steeper, the water stays water at any distance, sun glitter and all, out to 50 km.
  - What it mirrors is blurred by the waves a pixel no longer shows (`water_blur`), which only the sun's glint took into account. It goes by the eye's height more than by distance: seen low over the water the reflections are as before at any distance; the blur starts some 50 m up and is whole at a few hundred. The planar reflection, which cannot blur, gives way to it.
  - The clouds are reflected as water reflects (Fresnel), about 2 % straight down.
  - They have the size they have from the eye's mirror image under the water (`cloudRise`, worked out in `prepare_cloud_panorama` and passed as `cloudReflection.y`), not from the eye: from 3000 m they were about four times too large. The flat layer has no height, so it is left alone.
  - The haze over it is what lies between the eye's height and the sea (`haze_path`), eased in from 200 to 1000 m up. The physical sky counted it from sea level down into the ground unless `altitude_effect` said otherwise, and Second Life's is as thick at every height: from 3 km the sea was hidden.
  - Cost at 1280 × 720 on an RTX 5090, ocean test scene: `gpu_water_surface_ms` unchanged 3 m up (0.12), 0.04 to 0.18 from 1000 m, where the water used to be skipped and now has its sun glitter too.
- **Where it is read** (`scene.hlsl`, `reflect_clouds`). Two reads per reflecting pixel, one of each picture, at the mip as wide as the surface's roughness, over whatever share of the reflection is open sky. The probes keep that share in their alpha and hold no clouds themselves: they are refreshed too seldom, and the clouds in them would stand still and then jump. Nothing is marched per reflected pixel.
- **The eye** is the camera's, held at least 1 km under the layer, so from above the clouds a mirror still shows their underside.
- **Cost** (2026-12-21, RTX 5090, 2560 × 1440, ocean scene from the shore under Fluffy Big Clouds, hidden window, VSync off, fixed tick; both settings switched off and on in one running viewer, medians of three or four rounds of 1.6 s). Flat clouds: `gpu_renderer_ms` 2.724 off, 2.740 on (+0.016 to +0.019 in each round), of which the tile is 0.007 and the rest the extra reads in the lit passes (opaque +0.006, water surface +0.003, planar picture +0.004). Volumetric: 3.949 off, 3.930 on, with rounds from -0.15 to +0.08, so whatever the tile adds is under the frame's own noise; the reads cost the same as with flat clouds. A whole picture at once is 0.6 to 1.1 ms, in one frame. With both off nothing is drawn or read, and pictures match the build before within what two runs of one build differ by. Not measured: in world, with many blended faces, other GPUs.
- **Checked offline** (ocean and lighting scenes): Sheer Surreality (overcast), Fluffy Big Clouds and the default (broken), and no clouds; volumetric and flat; planar reflections on and off; from the shore, at the horizon and from the air. No seam at the horizon. As the clouds move, the mirror ball changes from picture to picture as evenly as the sky does. The D3D12 debug layer reports nothing, volumetric, flat or off.
- Not in it: the ambient light on rough surfaces and the sun's glint, which do not know about clouds in front of the sun; and the stars are reflected as before.

Not yet: clouds under the water; cloud shadows on the world; the real cloud texture checked against Second Life in-world.

### Status of phase 7, water settings (uncommitted)

Each frame `frame_environment` (`src/main.cpp`) samples the day cycle's water track beside its sky, blends a new environment's water in over the same 5 s as its sky, and passes it to the renderer (`FrameLighting::region_water`). Presets and the default day pass none: Prism's own water. The viewer prints the water's fog colour and density when an environment arrives.

The rule (`water_look`, `src/water_settings.h`): **Prism's own water stands for Second Life's default water** (section 4's defaults), so the default changes nothing, and a creator's water moves Prism's by as much as it differs from that default. The user's sliders then act on the result as they always did (clarity divides the absorption, roughness adds, and so on). Settings → Water → **Region water** (0–1, default 1, `graphics.water.region`; captures record `water_region`) scales every effect below; 0 shows Prism's own water everywhere.

| Second Life value | What Prism's water takes from it |
|---|---|
| `water_fog_color` | Replaces Prism's teal, as far as it lies from the default colour in sRGB (none within 0.02, all of it from 0.15, smoothly between). Taken as linear light × 3 (`region_water_colour_scale`, so deep water is about as bright as a matte surface of that colour) × Second Life's deep-water factor (kd / (kd + 0.35))^(1/1.7). It is `water_colour()` in `scene.hlsl` (water seen from above, under the water, the god rays) |
| `water_fog_density` | Absorption × (kd / 2)^0.7: Second Life's veil grows about that fast (its 1/1.7 power). Where the creator's colour replaces Prism's, the absorption turns grey (0.08 per metre at the default density) as Second Life's is, rather than Prism's red-first water |
| `underwater_fog_mod` | Underwater absorption × the ratio of Second Life's underwater density change (kd^mod / kd, none at 0) to the default water's, before the user's underwater clarity |
| `fresnel_scale`, `fresnel_offset` | Prism's Fresnel + (Second Life's weight with the region's values − with the default's), Second Life's weight being min(1, 3 · max(0, offset − scale · cos)²) as in `waterF.glsl` |
| `blur_multiplier` | Roughness + 2 × (blur − 0.04) (Second Life's reflection roughness is twice blur), up to 1. Past 0.5 the planar and nearby reflections, which cannot blur, fade out by 0.8, and from 0.8 the planar picture is not drawn |
| `scale_above`, `scale_below` | Refraction × the value over its default, by the side the eye is on (up to the slider's 2) |
| `normal_scale` | Tilts the reflected ray only, as in Second Life: its slopes × x/z and y/z (a uniform scale changes nothing) |
| `wave1_direction`, `wave2_direction` | Wave and caustic speed × the mean of their lengths over the defaults' (still water at zero); the waves turn by the angle between −`wave1` (the way Second Life's large layer travels) and the default's |
| `normal_map`, `transparent_texture` | No equivalent: Prism's waves are simulated, and Second Life never draws the transparent texture |

Not done: the normal map's cross-fade (`texture_blend`), the view-angle and sun-angle terms of Second Life's fog (folded into the fixed factor above), the eye-depth darkening of its underwater fog, and water from a personal or pushed environment (phases 8 and 9).

Checked: offline, `--world-replay fixtures\m3.events --water-height 22 --time-of-day region --environment-reply fixtures\environment\parcel-monochrome.xml --day-position 0.5` shows grey, matte, still water (sRGB about 86, 95, 95 a few metres out, where Second Life's formulas give about 85, 93, 94 for the same values); Region water at 0 brings back Prism's teal. The captured legacy-day region (default colour, density 10) looks as before. A turned `wave1` renders without seams. In-world at the spot `shadows-monochrome` (parcel "DVtest2 (new)", the same water) the shore's teal band is gone; at a pool nearby, the same pose in both viewers gave Prism sRGB 78, 85, 86 against the old viewer's 94, 95, 94, each a little under its own sky. The old viewer is a fork with its own water: it shows this water with sharp reflections and more of the bottom, which stock Second Life's roughness of 1 would not, and its far water is brighter than Prism's, mostly from Prism's thicker haze at the time. Not measured: frame cost (one more lookup of constants per water pixel and one 2×2 turn of the wave lookup).

**The surface (`water.hlsl`), as changed 2026-12-21** ([the check](sky-and-light-check.md)):

- *Glint.* Second Life limits it to ten times the light; Prism's eases toward that, since smooth water's lobe reached hundreds and its bloom washed over what stood in front. It fades out over the last degree before the water becomes the sky, and the moon's takes the share its glow has in the haze. Far water also asks the widest shadow ring, whose casters reach twice as far toward the light. Its noise moves on each frame, as the shadows' does; it was the same in every frame, so temporal antialiasing had nothing to average and the glint's edge was a checkerboard.
- *Reflection at the waterline.* The mirrored view is cut at the middles of its pixels, so it is read one of its pixels into the image; a wave that sends the lookup past the waterline of something standing in the water falls back to the point's own place.
- *Coast.* Ground within 3.6e-7 of depth above the surface counts as the water's edge and is at least as light as the air before it: the two depths come through different matrices, and in fog the difference drew a dotted line around every coast.
- *From below.* Past the critical angle the surface mirrors the water, darker the steeper a wave sends the look down, and what stands in it (`local_reflection` with `side` -1, read at pixel centres: the scene's copy holds bare sky beside a post).
- *Horizon.* Under a sky with next to no air, far water takes the sky at level. Second Life's sky turns to full haze just under the horizon whatever its air, which drew a bright line on the sea.

### Status of phases 8 and 10, personal environment and editing (uncommitted)

Built; the design, the rules and what is still to check are in [environment-ui.md](environment-ui.md). World > Environment opens a window (Now, Inventory, Adjust, Land) over the personal layer, and the editor makes and saves sky, water and day items and sends them to a parcel or region. Phase 9 (experience pushes) is not started.

### Phase 6 detail: haze, then volumetric haze

Agreed direction: start from Second Life's haze exactly, then add a volumetric version that reproduces it wherever light is not blocked. Region skies are tuned against the stock look, so every departure must either follow from the sky's own values or be something the user turns on.

**6a. Second Life haze, exact.** The per-pixel model of section 16.2 on scene geometry and section 16.3 for the sky. This is the reference image for everything after it, and the low-settings path.

**6b. Volumetric haze from the same values** (agreed 2026-11-12: a user toggle, off at first; per-pixel 6a stays for probes, impostors, the sky and lower-end machines; turn the toggle on by default only after F4 captures and a look at dense, low-sun skies). For a uniform medium, Second Life's scattered colour equals colour × (1 − transmittance), which is exactly what integrating colour × extinction × transmittance along a view ray gives. So a froxel pass (a coarse grid aligned to the camera view, filled and integrated on the GPU, sampled by every shaded pixel) can use the sky's own coefficients as its medium:

- Extinction per metre is (`blue_density` + `haze_density`) × `density_multiplier` × `distance_multiplier`, per channel, with the same `max_y` limit on height.
- The scattered colour per step is section 16.2's `additive` before its (1 − atten) factor. The `glow` term depends only on the view direction, so it is constant along a ray.
- Where a step is in sun shadow, drop only the sunlit part (the `cs` terms) and keep the ambient part. This gives light shafts under trees, through windows and behind ridges.
- Composite in the same space as 6a (the final `srgb_to_linear(2 × additive) × sky_hdr_scale`), so partial sums stay consistent.
- The sky is untouched.

Done when: with sun shadowing disabled, 6b matches 6a within a small tolerance on the reference skies; with it enabled, open areas are unchanged and only shadowed air darkens. Measure the frame cost with F4 and keep a per-pixel fallback.

How visible it is depends on the sky. For Deterministic Midday 2, haze is about 4/5/8 % (red/green/blue) of the image at 64 m and about 17/20/28 % at 256 m. Sun shadows reach 64 m today, so for ordinary skies shadowed haze changes the image by a few percent at most and shafts are faint. Dense, low-sun "moody" skies show clear shafts. Long shafts, such as a mountain's shadow across a valley, need shadow data beyond 64 m; that is a separate cost decision. If some skies come out too strong, add an intensity control for the shadowing, but default it to on.

**6c. Additions Second Life has no equivalent for.** Opt-in, each with a strength setting, kept apart from the region's tuning:

- Scattering from local lights. This changes the look of lit interiors and clubs, so it must not be on by default.
- Height or ground fog. Second Life's data has nothing for it. Make sure it does not double the stock haze: the previous viewer's ground fog turned off stock distance haze for surfaces to avoid exactly that.

## 21. Future graphics ideas

Not scheduled. Each would sit on top of phase 6 and must keep a stock-looking mode.

### Volumetric clouds

The previous viewer had ray-marched volumetric clouds that looked good, and they are worth bringing back in Prism's own form (behaviour reference only; do not copy its code). What it did, from the renderer review behind section 16:

- It replaced the flat cloud layer in the main view; reflection probes kept the flat clouds.
- It was driven entirely by the sky's existing cloud values, so region skies still controlled it: cloud scale (× 6000 m) for the size of features, `cloud_pos_density1` and `cloud_pos_density2` for density and detail, the scroll offset, `cloud_shadow` as coverage, `cloud_variance`, `cloud_color` (× 2) as tint, and the sky's blend fraction to cross-fade between cloud textures. The 2D cloud noise texture and its next texture were combined with a generated 3D noise.
- It added viewer settings for altitude, thickness, density, quality, sunlight, ambient, light penetration, internal light and edge glow.

Now built: section 20, "Status of the clouds". Points that were open when it was scheduled: how close the coverage and colour must stay to the flat clouds for the same sky; whether clouds cast shadows on the world (`cloud_shadow` already dims sunlight in the stock model); interaction with volumetric haze (6b); and cost, with the flat layer as the fallback.

### Stars

Second Life's stars (section 16.4) are 1000 random additive sprites on the upper hemisphere, rotating slowly, with opacity from `star_brightness` / 500. The shader's "twinkle" is a screen-position flicker, and the per-star brightness variation it computes is never used. Options being considered, undecided:

- Twinkling that looks like atmospheric scintillation: per-star, smooth in time, stronger near the horizon, and fading out under haze and moonlight.
- More realistic stars: a real star catalogue (magnitudes and colours) instead of random points, or a better random distribution with a believable magnitude spread and colour temperatures; a Milky Way band.
- Rotation about a fixed celestial pole instead of the stock spin.

Whatever is chosen, `star_brightness` should stay the master control, so a creator's dark or star-filled night keeps its intended strength.

### Physical sky (experimental mode)

An optional sky computed from a physical atmosphere, as engines such as Unity and Unreal do, offered alongside the faithful sky of phase 6 and never replacing it by default.

Second Life's sky is an artistic model (section 16.3): two colours weighted by two densities, brightened toward the light by `glow`, with no multiple scattering; twilight colours exist only where a creator keyframed them. Every sky nevertheless stores a physical atmosphere (section 3.5): `planet_radius`, `sky_bottom_radius`, `sky_top_radius`, `sun_arc_radians`, and Rayleigh, Mie and absorption (ozone) density profiles whose layers (`width`, `exp_term`, `exp_scale`, `linear_term`, `constant_term`, Mie `anisotropy`) follow the layout of the standard precomputed atmospheric scattering model. No viewer has used them, and almost every sky leaves them at Earth defaults.

Approach: a lookup-table atmosphere (transmittance, multiple scattering and sky-view tables, recomputed when the sky changes, then cheap per pixel) driven by those stored parameters, with sun and moon from the sky's rotations. It gives correct behaviour with sun elevation, a real twilight, and the sky darkening with altitude.

The main problem is fidelity. Because the stored parameters are nearly always the defaults, a purely physical sky would give every region much the same Earth sky and ignore the creator's colours. Options, to compare on real skies:

- **Pure physical.** Stored parameters only. Simplest, and the most likely to stray from the creator's intent.
- **Hybrid.** Physical shape (horizon glow, twilight gradient, altitude) tinted or calibrated toward the sky's `blue_horizon`, `haze_horizon`, `sunlight_color` and `ambient`. Closest to "better but still theirs"; hardest to tune.
- **Physical only for default skies.** Use it where the sky is a known default (section 14) and keep the faithful sky elsewhere.

Whatever is chosen:

- It stays a user setting, off by default, and is recorded in capture manifests.
- Lighting must stay consistent with the visible sky: sun colour at the ground, ambient and reflection-probe sky radiance should come from the same model when it is on, or the sky and the lighting will disagree.
- It must work with the haze of phase 6. In-scattering from the physical model and Second Life's haze would otherwise be counted twice.
- Validation is side-by-side captures against the faithful sky for sunrise, midday, sunset and midnight on several real region skies, judged by how far each strays from the creator's look, plus an F4 capture for cost.
