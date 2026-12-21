# RLVa reference: what it adds to and changes from standard RLV

For whoever implements RLVa support in Prism. It covers commands that exist only in RLVa, and shared commands that RLVa treats differently. Where a command is not mentioned, no difference was found in the sources below.

## Sources and how far to trust them

| Mark | Source | Trust |
|---|---|---|
| NS | reference.nanite-systems.com/RLVa (all 195 command pages) and /cross-RLV (73 comparison pages), fetched 2026-12-21 | Detailed, but its own front page says it was written by an AI reading Firestorm source of 2026-11-18, and **nothing was verified in-world** |
| RFC | Archived Catznip page "RLVa RFC setsphere", version 1.0 | Written for RLVa itself, but an early draft: it says details may change |
| CZ | Archived Catznip command pages (camera, sitting, avatar, names, teleport, chat, IM, clothing, location, differences) | Written for RLVa itself, older than NS, incomplete |
| Wiki | wiki.secondlife.com, User:Rhet0rica_Resident/RLVa_Protocol | A feature table only; it calls itself largely obsolete and points to NS |

Unmarked statements come from NS. "**Unverified**" marks an inference, or something no source settles. NS describes RLVa 2.4.2 in Firestorm. No viewer source was read for this document.

No page failed to load. The gaps are in what the pages say; they are collected in [Open questions](#open-questions).

---

## 1. Rules that apply to every command

### Parsing

- The whole chat message is lower-cased before parsing. Region names, group names, filters and separators all arrive in lower case.
- `=n` and `=add` are the same; `=y` and `=rem` are the same.
- `=force` commands and restrictions with the same name are separate commands. `@sit:<uuid>=n` fails, because the restriction `sit` takes no option.
- RLVa **rejects** bad input where RLV mostly ignores it: an option on a command that takes none, a non-numeric distance, an unknown layer or point name, or a missing folder is an option error.
- Numbers are read from the start of the text, so `5abc` reads as 5. Text that does not start with a number fails (RLV reads it as 0).

### Holding and releasing

- A restriction is stored per object, as typed, with its option. To remove it, send the same name and the same option: `@fartouch:3=n` is removed only by `@fartouch:3=y`. A synonym does not remove the original: `@fartouch=y` does not lift `@touchfar=n`.
- Duplicate adds from one object are stored once.
- Three kinds of option need keeping apart:
  - **Exception** (`@recvchat:<uuid>=add`): does not restrict anything by itself, and does not count as holding the behaviour.
  - **Value** (`@fartouch:3=n`, `@sendim:0;20=n`): is itself a restriction.
  - **Target** (`@sendimto:<uuid>=n`, `@editobj:<uuid>=n`): stored like an exception, but it blocks, and it counts as a restriction.
- Values from several objects: each is kept, and one is effective. The rule per command is in the tables below. Releasing the effective one exposes the next.
- A plain form with a default (`@fartouch=n`, `@sittp=n`, `@tplocal=n`, `@shownametags=n`) adds the **default as a value**, so `@sittp=n` followed by `@sittp:20=n` stays at 1.5 m. CZ warns about this for `sittp` and `fartouch`.

### Exceptions, `_sec` and `@permissive`

- Normally an exception from any object counts, whoever set the restriction.
- `@<name>_sec=n` sets the restriction and makes it strict: an exception then counts only if **every object holding the strict form** also granted it.
- `@permissive=n` does the same for all behaviours that have a `_sec` form, and then **every object holding the option-less restriction** must have granted the exception.
- Behaviours with a `_sec` form: `accepttp`, `accepttprequest`, `recvchat`, `recvchatfrom`, `recvemote`, `recvemotefrom`, `recvim`, `recvimfrom`, `sendchannel`, `sendchannel_except`, `sendim`, `sendimto`, `share`, `shownames`, `shownametags`, `startim`, `startimto`, `tplure`, `tprequest`.
- All other exceptions (`edit`, `touchworld`, `touchhud`, `touchattach`) are always permissive, `@permissive` or not. RLV applies `@permissive` to them.
- Only option-less restrictions put an object in the set that must agree. `@recvim:5;20=n` does not.
- `_sec` has no practical effect on `accepttp`, `accepttprequest`, `recvchatfrom`, `recvemotefrom`, `recvimfrom` and `startimto`. On the block lists `sendimto` and `sendchannel_except` it *narrows* the block: every strict holder must list the target.

### Replies

| Channel | RLVa | RLV |
|---|---|---|
| Positive | Shouted by the avatar, cut at 1023 bytes | Same |
| Negative | Refused: nothing is sent | Sent as a dialog reply, cut at 254 |
| 0 | Only for commands the user types in the RLVa console | Same idea |
| 2147483647 (DEBUG_CHANNEL) | Refused | Accepted |

On a valid channel, a reply command that fails on its option still sends an **empty** reply, so a script is not left waiting. An unknown command sends nothing. Exceptions to the empty reply: `@getenv_` with an unknown legacy component, `preset`, `asset` or `daycycle` sends nothing.

### Experimental commands

RLVa registers these only if the setting `RLVaExperimentalCommands` is on when the viewer starts. It is on by default. With it off they are unknown commands.

`allowidle`, `getcam_avdist`, `getcam_avdistmax`, `getcam_avdistmin`, `getcam_fov`, `getcam_fovmax`, `getcam_fovmin`, `getcam_textures`, `getattachnames`, `getaddattachnames`, `getremattachnames`, `getoutfitnames`, `getaddoutfitnames`, `getremoutfitnames`, `sendchannel_except`, `sendgesture`, `setcam_avdistmax`, `setcam_avdistmin`, `setcam_origindistmax`, `setcam_origindistmin`, `setcam_focus`, `setcam_fov`, `setcam_mode`, `shownearby`, `showself`, `showselfhead`, `tplocal`, `viewtransparent`, `viewwireframe`.

`setsphere`, `setoverlay`, `setcam` and the other `setcam_*` names are **not** experimental. The old names `camdistmax` and `camdistmin` keep working with the setting off.

"Extended" is only a label with no effect: `accepttprequest`, `findfolders`, `getcommand`, `getheightoffset`, `interact`, `sharedwear`, `sharedunwear`, `touchhud`, `tprequest`.

---

## 2. `@setsphere`

A post-process on the rendered 3D scene. Every pixel gets a strength from the distance between the 3D point it shows and the sphere's origin, and an effect is applied with that strength. It is not geometry, not a light, and restricts nothing by itself.

It is computed from scene depth, so from outside the sphere the avatar is still seen clearly in its own unaffected area even if the camera is far away (RFC).

### Life cycle

| Command | Result |
|---|---|
| `@setsphere=n` / `=add` | Creates this object's sphere with default values. An option is an error |
| `@setsphere=y` / `=rem`, `@clear`, or the object going away | Removes it and **forgets all its values** |
| `@setsphere_<modifier>:<value>=force` | Changes this object's own sphere |
| `@setsphere_<modifier>=force` | Resets that value to its default |

- A modifier is only valid while the sender itself holds `@setsphere`. Otherwise it fails.
- There is no `=n`/`=y` form of a modifier in RLVa. (RLV has only that model, see [the differences](#differences-from-rlv).)
- Modifiers do not appear in `@getstatus` or `@getcommand`, and are not reported by `@notify`.
- **A bare `@setsphere=n` is a full blindfold**: everything is black, because both distances are 0, both values 1, and the effect extends outwards.

### Several objects

- Each object has its own independent sphere. Values are never merged.
- They are rendered one after another, each on the result of the one before.
- At most **six**. A seventh `@setsphere=n` fails. (The RFC said there was no limit yet and suggested four. Six is from NS.)
- Order: the RFC only guesses that creation order decides. **Unverified.**

### Modifiers

| Modifier | Type | Default | Tweened | Meaning |
|---|---|---|---|---|
| `mode` | int 0-4 | 0 | no | Effect, below |
| `origin` | int 0-1 | 0 | no | 0 avatar position, 1 camera position |
| `color` | `r/g/b` | 0/0/0 | yes | Blend colour. Same storage as `param`, written as `r/g/b/1` |
| `param` | `a/b/c/d` | 0/0/0/0 | yes | Four floats, meaning depends on the mode |
| `distmin` | float, m | 0 | yes | Distance where strength is `valuemin` |
| `distmax` | float, m | 0 | yes | Distance where strength is `valuemax` |
| `distextend` | int 0-3 | 1 | no | What happens outside the two distances |
| `valuemin` | float | **1** | yes | Strength at `distmin` |
| `valuemax` | float | **1** | yes | Strength at `distmax` |
| `tween` | float, s | 0 | no | Duration of later changes |

- `param` needs exactly four numbers separated by `/`, `color` exactly three. Anything else is an option error. `;` is not accepted (RLV accepts it).
- `color` and `param` overwrite each other. `color` is not in the RFC, which sets the blend colour through `param`.
- An out-of-range `mode` is stored, and nothing is drawn for that sphere (NS asks to confirm in-world).
- The RFC lists 0.0-1.0 for the two values, but its blur modes use larger ones, and it says there is no validation. **Do not clamp to 0-1.** Negative values were deliberately possible in blend mode, to intensify a colour. What a negative value does today is unverified.

### Strength

With `d` the straight-line distance in metres from the origin to the pixel's 3D point:

```
dmax = max(distmax, distmin)

d < distmin          strength = (distextend & 2) ? valuemin : 0
distmin <= d <= dmax strength = lerp(valuemin, valuemax, (d - distmin) / (dmax - distmin))
d > dmax             strength = (distextend & 1) ? valuemax : 0
```

- Linear, no smoothing.
- `distmax` below `distmin` counts as equal to it. This is the normal way to make a hard edge: `@setsphere=n,setsphere_distmin:2.5=force` is clear to 2.5 m and black beyond (RFC example). Guard the division when they are equal. At exactly that distance the result is unspecified; use `valuemax`.
- `valuemin` may be larger than `valuemax`: `setsphere_distmax:20` with `setsphere_valuemax:0` goes from black at the avatar to normal at 20 m (RFC example).
- `distextend`: 0 only the band, 1 band and beyond (default), 2 band and inside, 3 everything.

### Modes

| Mode | `param` | Strength means | Result |
|---|---|---|---|
| 0 blend | colour `r/g/b`, fourth unused | mix amount | `lerp(scene, colour, strength)` |
| 1 fixed blur | unused | sample spacing in pixels | 13 samples; useful range 0 to 4 |
| 2 variable blur | `kernel/0/0/0` | Gaussian sigma | Only where strength > 0 |
| 3 chromatic aberration | `red x/red y/blue x/blue y`, pixels | mix amount | `lerp(scene, shifted, strength)` |
| 4 pixelate | `block width/block height/0/0`, pixels | on or off: any non-zero strength is fully on | Blocks |

Details:

- **Blend.** The fourth component does not act as an alpha; `setsphere_param:0.35/0.35/0.35/0` is a normal grey (RFC example). Opacity is only the strength.
- **Fixed blur.** With strength 1, the three pixels to the left, right, above and below contribute (RFC). With the centre, that makes 13. Above 4 square patterns appear, which is expected. Default strength is 1, so `mode:1` alone gives a slight blur. Sample weights are not documented.
- **Variable blur.** Needs both a kernel size and a value: the RFC uses `param:15/0/0/0` with `valuemax:5`. With the default `param` the kernel is 0, so presumably nothing happens. Whether the size is a full width or a radius is not documented. The RFC warns that large sizes may be clamped; no limit is published, so a cap is Prism's choice.
- **Chromatic aberration.** Green stays. The RFC table's prose calls the last two numbers the green shift, but its own column names, its example and NS all say **blue**. Direction: the RFC describes `8/0/-8/0` as red moved 8 px **left** and blue 8 px **right**, so the offset is added to the sample position: `red(p) = scene(p + (8,0))`. The vertical sign is unverified.
- **Pixelate.** Strength does not scale the blocks. With `valuemin:0` and a gradient, everything where strength is above 0 is fully pixelated. The RFC advises setting only `distmin` in this mode, and lists only 0 and 1 for `distextend`.
- Pixel amounts are screen pixels, so the look depends on resolution. The RFC considered changing this; NS still describes pixels. With DLSS or half resolution, Prism should convert to output pixels. **Unverified** which resolution scripts expect.

### Tween

- `@setsphere_tween:5=force` makes *later* changes take 5 seconds. It does not animate anything by itself.
- A change starts from the current value, so changing it half-way continues from there.
- The duration is taken when a change starts. The RFC's examples set `tween`, then `param`, then clear `tween` in one message, and expect the change to keep animating. **Clearing `tween` must not cut a running animation short.**
- Several changes run at the same time, each with its own duration.
- `mode`, `origin`, `distextend` and `tween` change at once.
- Resetting a value with an empty option: whether that is tweened is not stated. The interpolation curve is not stated either; linear is the natural reading. **Unverified.**

### Where it applies

- After anti-aliasing, before the vignette. The 3D scene only, not the interface and not HUD attachments.
- "Origin 0" is the avatar's render position, not the head and not the feet. RLV uses the head by default.
- Not documented: sky pixels (treat as infinitely far, so `valuemax` with `distextend & 1`), surfaces that write no depth, and whether the blend is in linear or display colour. Being late in the pipeline suggests display colour. **Unverified.**

### Differences from RLV

| | RLVa | RLV |
|---|---|---|
| Setting | `=force` only, sender must hold `@setsphere` first | `=n`/`=y`, `=force` means `=n`; any order |
| New value | Replaces the old one | Added beside it, then merged |
| Several objects | Separate spheres | One merged effect per mode |
| `color` | Yes | Does not exist |
| `param` | Four numbers, `/` | Up to four, `;` or `/` |
| Origin 0 | Avatar render position | Head, configurable |
| Side effects | None on settings | Forces several graphics settings, treats the wearer as vision-restricted |

RLVa has **no** `@camdrawmin`, `@camdrawmax`, `@camdrawalphamin`, `@camdrawalphamax` or `@camdrawcolor`. The RFC explains why they were not mapped onto `setsphere`: their fall-off looks quite different.

---

## 3. `@setoverlay`

A picture stretched over the 3D view.

| Command | Value | Default |
|---|---|---|
| `@setoverlay=n` / `=y` | none; an option is an error | |
| `@setoverlay_texture[:<uuid>]=force` | texture UUID | none: nothing is drawn |
| `@setoverlay_alpha[:<a>]=force` | float, clamped to 0-1 when drawn | 1.0 |
| `@setoverlay_tint[:<r/g/b>]=force` | three floats, 0-1 | 1/1/1 |
| `@setoverlay_tween:[<a>];[<r/g/b>];<seconds>=force` | see below | |
| `@setoverlay_touch=n` / `=y` | none | off |

- `alpha`, `texture` and `tint` work like sphere modifiers: the sender must hold `@setoverlay`, no option resets, and `@setoverlay=y` forgets them.
- `alpha` multiplies the texture's own alpha; `tint` multiplies its colour.
- **A bare `@setoverlay=n` shows nothing**, the opposite of `@setsphere=n`.
- Stretched over the whole world view, ignoring the picture's proportions.
- Drawn over the scene and in-world interface elements, **under HUD attachments**. HUDs stay visible and clickable.

### Which overlay is shown

- **Only one linkset's overlays are shown at a time.** It is the linkset of the overlay that is already showing, otherwise of the first in the list. Another object's overlay is accepted, stays inactive, and appears once the active linkset has released all of its overlays.
- Within that linkset, each prim can hold its own overlay, and they are layered. Lower link numbers have higher priority (256 minus the link number). Presumably higher priority is drawn on top. **Unverified.**
- So an object must be identified both by prim and by linkset root here.

### Tween

- `@setoverlay_tween` is a command of its own, unlike `@setsphere_tween`: it carries the targets and starts the animation. `:0;;3=force` fades out in 3 s; `:1;0/0/0;0.5=force` fades to an opaque black tint.
- Exactly three fields separated by `;`. The first two may be empty, meaning "leave it". The duration is required.
- An unreadable alpha or tint is skipped silently.
- It fails if the sender has no overlay.
- The targets also become the stored alpha and tint.
- `@setoverlay_alpha` and `@setoverlay_tint` always change at once.

### Touch

- With `@setoverlay_touch=n`, a click on the world is blocked **where the overlay's texture is opaque** at the pointer. Transparent holes let clicks through. HUD attachments can always be clicked.
- Decided by the texture's alpha only. `setoverlay_alpha` does not matter: an overlay faded to 0 still blocks.
- Only for the sender's own overlay, only while it is shown and has a texture.
- It can be sent before `@setoverlay=n`.
- The alpha limit that counts as opaque is not documented. **Unverified**; 50% is a guess.
- The Wiki table lists `setoverlay_touch` as a `=force` command and `setoverlay_tween` as both. NS says `touch` is a restriction only and `tween` is force only. NS is newer and more specific; follow it.

RLV has no `@setoverlay`.

---

## 4. Camera

### `@setcam`: exclusive control

`@setcam=n` gives one object the camera.

- Only one holder. A second `@setcam=n` fails, even from the holder itself (harmless, it keeps the lock).
- While it is held:
  - Only the holder's camera values count. Those of others are kept and come back on release.
  - Only the holder's `@setcam_unlock` and `@setcam_mouselook` count.
  - `@setcam_fov=force` and the forced offsets fail for others.
  - The camera uses a private RLVa preset and the user cannot switch preset. The former one returns on release.
- By itself it limits nothing else. It takes no option.
- `@setcam_focus` and `@setcam_mode` ignore the lock according to NS. CZ says all camera commands of others are ignored.
- If the holder sets no value of a kind, others' values still do not count: `@getcam_*` then replies with an empty string.

RLV has no equivalent.

### Limits (`=n`/`=y`)

| Command | Option | Several objects | Effect |
|---|---|---|---|
| `setcam_avdistmin:<m>` | required | **largest** | Camera at least this far from the avatar's **head** |
| `setcam_avdistmax:<m>` | required | **smallest** | Camera at most this far from the head |
| `setcam_origindistmin:<m>` | required | largest | As above, from the camera's default focus point |
| `setcam_origindistmax:<m>` | required | smallest | As above |
| `setcam_fovmin:<rad>` | required | largest | Vertical field of view, at least |
| `setcam_fovmax:<rad>` | required | smallest | Vertical field of view, at most |
| `setcam_avdist:<m>` | required | **largest** (least strict) | Avatars beyond this are silhouettes |
| `setcam_textures[:<uuid>]` | optional | **oldest** | One texture on all world objects |
| `setcam_eyeoffset:<x/y/z>` | required | oldest | Camera offset, avatar's frame, metres |
| `setcam_eyeoffsetscale:<f>` | required | oldest | Multiplies the eye offset |
| `setcam_focusoffset:<x/y/z>` | required | oldest | Look-at offset, avatar's frame, metres |
| `setcam_unlock` | none | any holder | Focus is pulled back to the avatar |
| `setcam_mouselook` | none | any holder | No mouselook |

"Required" means that the option-less form fails. RLV uses 1.5 m there.

- **Distance limits** apply in third-person and follow views only:
  1. If `avdistmin` equals `avdistmax`, the camera is held at exactly that distance from the head. Origin limits are ignored.
  2. Otherwise, if any origin limit is set, only origin limits apply. **Avatar limits are skipped altogether.**
  3. Otherwise the avatar limits apply.
- The camera is clamped to the limits. Focus changes, such as an Alt-zoom, that would pass a limit are refused outright, so that the camera does not jump.
- The origin point is the avatar's centre plus head offset plus the scaled eye offset of the preset.
- **`setcam_avdistmax:0` does not force mouselook.** In RLV it does, and scripts use it for that. RLVa scripts use `@setcam_mode:mouselook=force`.
- A non-zero effective `avdistmin` also forbids mouselook, and leaves it when the value changes.
- **Field of view:** the user's own value is remembered when the first limit arrives and restored when the last one goes. Forced values are never saved to settings. The viewer's own 5 to 175 degree range still applies. No rule is given for a minimum above the maximum.
- **`setcam_avdist`:** measured between avatar positions. The user's own avatar and animesh attached to it are never silhouettes. RLV takes the smallest distance instead.
- **`setcam_textures`:** default texture `d2114404-dd59-4a4d-8e6c-49359e91bbf0`. All attachments keep their textures. PBR base colour is replaced too. **Terrain and water are not affected** (they are in RLV). The face's own colour stays.
- **`setcam_unlock`:** resets the view when it starts. Applies in third-person and follow views only.
- **Offsets as restrictions** switch to the RLVa preset and lock it until the last offset value is gone, unless `@setcam` still holds it.

### One-off commands (`=force`)

| Command | Meaning |
|---|---|
| `setcam_eyeoffset[:<x/y/z>]`, `setcam_eyeoffsetscale[:<f>]`, `setcam_focusoffset[:<x/y/z>]` | Set, or reset with no option |
| `setcam_fov[:<rad>]` | Set the vertical field of view; no option gives 60 degrees (1.0472). Clamped to the limits in force |
| `setcam_focus:<target>[;<distance>[;<direction>]]` | Point the camera at something once |
| `setcam_mode[:<mouselook, thirdperson or reset>]` | Change view once; empty means `reset` |

- **Forced offsets** fail if another object holds `@setcam`, or if *any* object, the sender included, holds one of the three offsets as a restriction. "Reset" means back to what the camera used when the RLVa preset came on.
- Forced offsets outlive the object that sent them. CZ says releasing `@setcam` cleans them up; without `@setcam` a script has to reset them itself.
- **`setcam_focus`**: `target` is an object or avatar UUID, or `x/y/z` in the current region. Avatars are looked at in the head. An unknown UUID fails.
  - `distance`: for a UUID the default is the length of the object's size vector, so it fills the view; for a position it is 0.
  - `direction` points from the target **to the camera**. Default: where the camera is now.
  - Fields may be empty: `<uuid>;;0/1/0`. The user can move the camera afterwards.
- **`setcam_mode`**: `mouselook` does nothing, but still succeeds, if mouselook is forbidden. Any other word fails.

### Queries

| Command | Reply | Nothing set |
|---|---|---|
| `getcam_avdist` | Current distance, camera to avatar position, `%.3f` | always a number |
| `getcam_avdistmin`, `getcam_avdistmax` | Effective limit, `%.3f` metres | **empty** |
| `getcam_fov` | Current zoom setting, `%.3f` radians (normal: `1.047`) | always a number |
| `getcam_fovmin`, `getcam_fovmax` | Effective limit, `%.3f` radians | **empty** |
| `getcam_textures` | UUID in use, or the default's UUID for a plain restriction | **empty** |

- `getcam_avdist` measures the camera. It is not the `setcam_avdist` limit.
- No options; an option gives an empty reply.
- RLV uses six decimals and huge numbers such as `750000.000000` for "no limit".
- RLVa has no `getcam_zoom`, `getcam_zoommin` or `getcam_zoommax`: no reply. There are no queries for origin distances or offsets.

### Old names

| Old name | RLVa treats it as |
|---|---|
| `camdistmin`, `camdistmax` | `setcam_avdistmin`, `setcam_avdistmax` |
| `camavdist` | `setcam_avdist` |
| `camtextures` | `setcam_textures` |
| `camunlock` | `setcam_unlock` |
| `camzoommin:<m>` | minimum field of view of 60 degrees / m |
| `camzoommax:<m>` | maximum field of view of 60 degrees / m |

**`camzoommin` and `camzoommax` work the opposite way round from RLV.** In RLV `camzoommax:1` stops zooming in; in RLVa it stops zooming out. NS infers this from code on both sides, untested in-world. Without an option RLVa uses 1.0 (RLV 1.5). It does not check for 0 or negative values, and it does not restore the user's field of view afterwards. Prism has to choose a side here; see [Open questions](#open-questions).

---

## 5. Discovery, version, status

### `@version` family

| Command | Reply |
|---|---|
| `@version=<ch>` | `RestrainedLife viewer v3.4.3 (RLVa 2.4.2)` |
| `@versionnew=<ch>` | `RestrainedLove viewer v3.4.3 (RLVa 2.4.2)` |
| `@versionnum=<ch>` | `3040300` |
| `@versionnum:impl=<ch>` | `2040213` |

- Format: `<name> viewer v<major>.<minor>.<patch> (RLVa <major>.<minor>.<patch>)`. The first version is the RLV protocol, the second RLVa.
- The number is major, then minor, patch and build with two digits each. `impl` gives RLVa's own version, ending in an implementation id. 13 is what NS found in Firestorm. No public list of ids was found.
- `Life` against `Love` is the only difference between the first two.
- Options on `version` and `versionnew` are ignored. On `versionnum`, any option other than `impl` gives an **empty** reply.
- No `@versionnumbl` (RLV has it).
- Scripts recognise RLVa by `(RLVa` in the reply.
- Firestorm reports protocol 2.9.28 (`2092800`) to worn attachments on a compatibility list, by creator or name. Never to rezzed objects.
- A resident can IM the text `@version`. The answer is the `RestrainedLove` string. Setting `RLVaEnableIMQuery`, on by default.

### `@getcommand[:<filter>[;<type>[;<separator>]]]=<ch>`

RLVa only (another viewer has an incompatible version of its own; Marine's RLV has none).

- `filter`: substring of the name. Empty matches all.
- `type`: `any` or empty, `add` (restrictions), `force`, `reply`. Anything else is an error with an empty reply.
- `separator`: default `;`. It cannot contain `;`. An empty third field joins names with nothing.
- Reply: matching names **joined** by the separator, none at the start.
- A name registered for two types appears twice under `any` (`fly`, `sit`). `<name>_sec` follows its base name if it also matches.
- Not listed: `clear`, the `getenv_`/`setenv_`/`getdebug_`/`setdebug_` families, `setrot`, and the modifiers of `setsphere` and `setoverlay`. Synonyms are listed. Experimental names only when enabled.
- Order is RLVa's registration order; nobody should depend on it.

### `@getstatus`, `@getstatusall`

`@getstatus[:<filter>[;<separator>]]=<ch>`

- Each entry is **preceded** by the separator, default `/`: `/detach/sendchat/recvchat:<uuid>`. This differs from `@getcommand`.
- Entries appear as typed, synonyms and `_sec` included, in the order added. Exceptions, values, `@notify` and `@redirchat` entries are included.
- Nothing held: an empty string, not `/`.
- An empty separator means `/`.
- `getstatusall` covers all objects, grouped by object, without saying which is which. The same restriction from two objects appears twice.

### `@notify:<channel>[;<filter>]=add`

| Event | Line |
|---|---|
| Restriction changed | `/<name>[:<option>]=<param>`, parameter **as sent**: `n`, `add`, `y` or `rem` |
| Clear | `/clear` or `/clear:<filter>`: one line only |
| Attachment | `/attached legally <point>`, `/detached illegally <point>`, `/reattached legally <point>` |
| Clothing | `/worn legally <layer>`, `/unworn legally <layer>` |
| Sitting | `/sat object legally <uuid>`, `/unsat object illegally <uuid>`, `/sat ground legally`, `/unsat ground legally` |
| Give to #RLV | `/accepted_in_rlv inv_offer <path>`, `/accepted_in_inv inv_offer <name>`, `/declined inv_offer <name>` |

- Channel: positive, required. Not 0, not DEBUG_CHANNEL.
- The filter ignores case and is compared with `<name>[:<option>]`, **without** the `=<param>` part. A second `;` is an error.
- Every listener hears about every object.
- The new listener receives its own `/notify:...=add`.
- Failed and duplicate adds **are** reported. `=force` and reply commands never are.
- RLV differs: it normalises to `=n`/`=y`, lists each removal after `/clear`, reports only new adds, and does not tell a listener about itself.

### `@clear[=<filter>]`

- Without a filter: everything the sender holds. With one: every entry of the sender whose text contains it. `@clear=tp` also removes `accepttp` and `sittp`.
- The filter goes after `=`. In `@clear:foo=bar` the filter is `bar`. `@clear:foo` is not recognised.
- Always succeeds. Never touches other objects.

---

## 6. Attachments and clothing

### Name queries (all experimental)

| Command | Lists |
|---|---|
| `getattachnames[:<group>]` | Points with something on them |
| `getaddattachnames[:<group>]` | Points where something could still be attached under the current locks |
| `getremattachnames[:<group>]` | Points with at least one attachment that a force command could remove |
| `getoutfitnames` | Layers with something worn |
| `getaddoutfitnames` | Layers where the locks still allow wearing something |
| `getremoutfitnames` | Clothing layers with something a force command could remove |

- Names joined by commas, nothing in front. Empty if there are none.
- Points use the viewer's own spelling and capitals, `Left Hand`, `HUD Top Right`, in order of point number.
- `group`: `head`, `torso`, `arms`, `legs` or `hud`. An unknown group is **ignored**: everything is listed.
- The outfit queries take no option. Order: shape, skin, hair, eyes, shirt, pants, shoes, socks, jacket, gloves, undershirt, underpants, skirt, alpha, tattoo, physics, universal. Not the order of `getoutfit`.
- `getremattachnames` and `getremoutfitnames` count the asking object's **own** locks too, so its own locked item is not listed. `nostrip` items are not removable. Body parts are never in `getremoutfitnames`.
- Firestorm leaves its own bridge attachment out of the lists.

`@getoutfit` without an option gives 17 digits: gloves, jacket, pants, shirt, shoes, skirt, socks, underpants, undershirt, skin, eyes, hair, shape, alpha, tattoo, physics, universal. An invalid layer gives an empty reply.

### Force wear and remove

| Name | Action | Scope | Option |
|---|---|---|---|
| `attach`, `addoutfit`, `attachoverorreplace` | replace | folder | path |
| `attachall`, `addoutfitall`, `attachalloverorreplace` | replace | with subfolders | path |
| `attachover`, `addoutfitover` | add | folder | path |
| `attachallover`, `addoutfitallover` | add | with subfolders | path |
| `attachthis`, `addoutfitthis`, `attachthisoverorreplace` | replace | folder | worn item |
| `attachallthis`, `addoutfitallthis`, `attachallthisoverorreplace` | replace | with subfolders | worn item |
| `attachthisover`, `addoutfitthisover` | add | folder | worn item |
| `attachallthisover`, `addoutfitallthisover` | add | with subfolders | worn item |
| `detachall` | remove | with subfolders | path |
| `detachthis` | remove | folder | worn item |
| `detachallthis` | remove | with subfolders | worn item |
| `detach`, `remattach` | remove | folder | path, point, group, UUID or nothing |

"Worn item" is: nothing (the sender itself), a point, a layer, or the UUID of one of the user's attachments. There is no `addoutfit...overorreplace`.

- **`...overorreplace` is plain replace**, in RLV too.
- **Option order: layer, point, UUID, folder, then point group.** A top-level folder called `chest` or `shirt` cannot be addressed: `@attach:chest=force` fails.
- **Paths**: each part is an exact match ignoring case, else the first non-hidden folder whose name *contains* it. `//` is tolerated. A leading `#RLV/` and `|` are **not** stripped (RLV does both). An unresolved path is an error.
- `@detach` and `@remattach` with `=force`: a group name removes everything in the group. A layer name is an error. An unknown UUID does nothing and succeeds. No option removes every attachment that is not locked.
- **Timing**: wears are collected and run at the end of the chat message, or earlier if `addoutfit`, `remoutfit`, `addattach`, `remattach` or `detach` in the same message changes a lock. So `@attach:x=force,addoutfit=n` still wears x.
- `...this` from an object that is not attached yet waits up to 30 s for it.
- Hidden subfolders (`.name`) are skipped, except the folded ones: `.(point)` and `.(nostrip)`. When attaching, `.(point)` counts only if it holds exactly one object. Folder links are followed.
- `nostrip` in the item's or its folder's name protects it from forced removal. Body parts are never removed.
- Gestures in the folder are switched on or off with it.
- **Shared wear** (setting `RLVaEnableSharedWear`, on by default): an object with no point in its name or folder is worn on its normal point. RLV always adds such items, even for a replace command.
- **Replace on a point with a locked item** replaces the unlocked ones there (setting `RLVaWearReplaceUnlocked`, on). RLV skips the point.
- With several clothes of one type in a folder, the first replaces and the rest are added.
- Folder name prefix `+` turns replace into add, for that folder and all below it. A second, empty by default, setting does the reverse.
- Environment settings items in the folder are ignored (RLV applies them).
- `@detachme=force` removes the sender at once, not at the end of the message. Locks apply (`@clear,detachme=force`), `nostrip` does not.

### Locks

| Command | RLVa behaviour |
|---|---|
| `detach=n` | Locks the sender's whole linkset. Applied when the object is attached if it is not worn yet. If it comes off anyway it is put back |
| `detach:<point>=n` | Locks the point **both ways**: nothing off, nothing new on. RLV locks removal only |
| `addattach[:<point>]=n` | Nothing new there, or anywhere |
| `remattach[:<point>]=n` | Nothing off there, or anywhere |
| `addoutfit[:<layer>]=n`, `remoutfit[:<layer>]=n` | Clothing types. Without a layer, **body parts are locked too**. An unknown layer is an error |
| `attachthis[:<target>]=n`, `attachallthis` | Nothing may be worn from that folder. Without an option: the sender's own folder (RLV locks nothing then) |
| `detachthis[:<target>]=n`, `detachallthis` | Nothing worn from that folder may come off |
| `..._except:<path>=n` | Exempts a folder, only from the sender's own locks |
| `sharedwear=n` | Nothing in #RLV may be put on |
| `sharedunwear=n` | Nothing from #RLV may be taken off |
| `unsharedwear=n` | Nothing outside #RLV may be put on |
| `unsharedunwear=n` | Nothing from outside #RLV may be taken off |

- Folder lock targets: nothing, layer, point, or path. A UUID is an error. The path must exist when the command arrives.
- The lock remembers its *source*, not a folder. A lock on a point follows what is worn there.
- An exception also lifts locks set by point, layer or own folder. In RLV it lifts only path locks. To decide, walk up from the item's folder: an exception from object X hides X's locks further up, and others' still count.
- The four `shared` commands take no option.
- Items received this session have no exemption (Marine's RLV has one).

### Folder queries

- `getinv`: subfolders of a folder, comma-separated. `.` and folded folders are left out, `~` folders are listed.
- `getinvworn`: `|XY,<child>|XY,...`. X is the folder's own items, Y those below: 0 none, 1 none worn, 2 some worn, 3 all worn.
- `getpath` gives one folder, `getpathnew` all of them, comma-separated and possibly repeated. Option: layer, point, UUID, or nothing for the sender.
- `findfolder:<a>&&<b>` returns the **deepest** match (RLV: the first it finds). `findfolders` returns all, always separated by commas. RLV's `;<separator>` is not supported: the `;` becomes part of the search text.
- Both searches need a term. `.` and `~` folders never match, but ordinary folders inside them can (RLV skips them entirely).

---

## 7. Touch, interact, edit, rez

| Command | Meaning in RLVa | Exceptions |
|---|---|---|
| `touchhud=n` | HUD attachments cannot be clicked | `touchhud:<uuid>=n`, the HUD's root prim |
| `touchall=n` | No world object and no body attachment. **HUDs are exempt** | none; only `touchme` |
| `touchworld=n` | Rezzed objects | `touchworld:<root>=n` |
| `touchattach=n` | Body attachments, own and others' | `touchattach:<root or avatar>=n` |
| `touchattachself=n` | Own attachments; takes no option | those of `touchattach` |
| `touchattachother=n` | Others' attachments | those of `touchattach` |
| `touchattachother:<avatar>=n` | A **block** on that avatar's attachments, not an exception | none |
| `touchthis:<root>=n` | Blocks one object, HUD or not | none; only `touchme` |
| `touchme=n` | Sender's linkset may always be touched | |
| `fartouch[:<m>]=n`, `touchfar` | Reach, 1.5 m by default, **smallest wins** | HUDs |
| `interact=n` | Hands off the world | none |

- Every UUID here is compared with the **root prim** of what was clicked. For `touchme`, any prim of the sender's linkset may send it (RLV: root only).
- `touchme` overrides all touch blocks and `fartouch`, but not `interact`, `edit` or sitting.
- `touchthis=n` and `startimto=n` without an option succeed and block nothing.
- `touchattach` exceptions do not exist in RLV.

**`fartouch`** is measured from the avatar to the *clicked point*. Touch allows up to and including the distance; sitting needs strictly less. It covers touching, sitting by click, selecting, editing, menus and hover on objects, and other avatars' attachments (not in RLV). Not covered: own attachments, HUDs, forced sits. RLV does not limit sitting with it.

**`interact`** (RLVa's behaviour; how RLV's differs is not described in these sources):

- The pointer finds nothing on world objects: no touch, sit, buy, pay, edit, media, hover or tooltip. No rezzing, no dropping items onto objects.
- An existing selection is dropped unless it is a HUD.
- Still allowed: HUDs, giving inventory to avatars, moving the camera with Alt, the menu on one's own avatar.
- Scripted sits (`@sit:<uuid>=force`) are not blocked.
- No option, no `_sec`.

**Edit family.** An object may be edited if *all* of these hold: `edit` is not held, or the root is an `edit` exception; no `editobj` names its root; it is an attachment and `editattach` is not held, or it is rezzed and `editworld` is not held.

- An `edit` exception does not lift the other three.
- `editobj:<root>=n` is a block and needs a UUID. `editattach` and `editworld` take no option.
- The build window stays available unless **both** `edit` and `rez` are held.
- Starting `edit` leaves build mode and turns off transparency highlighting. In RLV exceptions are nearly useless because the window is closed; in RLVa an excepted object can be edited.

**`rez`** blocks rezzing, dropping, dragging onto objects (Ctrl-drop into contents stays allowed), and deleting or returning one's own objects. It does not block Take, linking or editing, which RLV does.

---

## 8. Sitting, movement, teleport

### Sitting

| Command | Behaviour |
|---|---|
| `sit=n` | No sitting anywhere, ground included. Does not make a seated avatar stand |
| `sit:<uuid>=force` | Sit on an object the viewer knows. Unknown, avatar or tree: error |
| `sit=force`, or null UUID | Same as `sitground=force` (RLV: nothing) |
| `sitground=force` | Sit on the ground, standing up first if needed. Options ignored |
| `unsit=n` | A seated avatar cannot stand |
| `unsit=force` | Stand up. **The sender's own `unsit=n` does not stop it** (in RLV it does) |
| `sittp[:<m>]=n` | Only sit on what is near: 1.5 m, smallest wins |
| `standtp=n` | On standing up, teleport back to where the avatar was when it sat down |

- **`sit=n` blocks a forced sit by anyone, its own holder included.** `sitground=force` ignores the sender's own restrictions.
- A forced sit while already seated fails if anyone holds `unsit` **or `standtp`**.
- A forced sit ignores `sittp` and `fartouch`. RLVa sends a zero offset; RLV sends one from the camera.
- Under `unsit`, while seated: no teleport of any kind, offers are declined even from excepted avatars, no sitting elsewhere.
- **`sittp`**: distance from the avatar to the clicked point, strictly less than the limit. It **also limits teleports closer than 256 m**. RLV blocks only double-click teleports, but all of them.
- **`standtp`** records the place only when the avatar sits down *while the restriction is held*. Added to a seated avatar it does nothing (RLV records at once). It is used once per sit, ignores all teleport restrictions, and is lost on relog (RLV keeps it).
- `standtp` also stops sitting on another object: the avatar stands up instead and is sent back.

### Teleport

A destination is **local** if it is less than 256 m away horizontally, across region borders too. Otherwise it is remote. (RLV: local means the same region.)

| Restriction | Local | Remote | Landmark | Home | Offer |
|---|---|---|---|---|---|
| `tplocal[:<m>]` | beyond the distance | - | - | - | - |
| `sittp[:<m>]` | beyond the distance | - | - | - | - |
| `tploc` | **-** | blocked | - | only with `tplm` | - |
| `tplm` | - | - | blocked | only with `tploc` | - |
| `tplure` | - | - | - | - | blocked, except `tplure:<uuid>` |
| `unsit` while seated | blocked | blocked | blocked | blocked | blocked |

- **`tplocal`** (experimental): 1.5 m by default, smallest wins, never more than 256 m. Local or not is decided in 2D, but the limit is measured in **3D** and must be strictly less. CZ gives no default.
- `tploc` alone therefore leaves local teleports open. RLV's `tploc` blocks them.
- **`tpto`**, `=force` only:
  - `X/Y/Z` global, or `region/x/y/z` with local coordinates. Exactly four parts for the second form. Decimals are kept (RLV drops them).
  - Optional `;<angle>` in **radians**, for both forms: the arrival direction, anticlockwise from east. CZ calls it a look-at and says it did not work between regions then.
  - Normal restrictions apply, except those of the **sender itself**, also after the region name has been looked up.
  - It reports success even if the teleport is then refused.
- `accepttp`: offers are accepted without asking and cannot be cancelled. `tplure` and `unsit` win over it.
- `tprequest[:<uuid>]`, `accepttprequest[:<uuid>]`: the same pair for *requests* ("let me come to you"). `tprequest` wins.
- A blocked offer or request is not shown; the other person gets an automatic reply.
- Under `tploc`, or seated under `unsit`, the next login is forced to the last location. Under `tploc`, the teleport permission is also removed from scripts' permission requests.

### Movement

| Command | RLVa |
|---|---|
| `jump=n` | No upward movement while not flying. Flying up is still possible. No option |
| `fly=n` | Lands the avatar |
| `fly[:true or false]=force` | RLVa only. Default `true`. Starting fails if *another* object holds `fly`; landing always works |
| `alwaysrun=n`, `temprun=n` | The run toggle, and temporary running |
| `setrot:<rad>=force` | NS: 0 faces **north**, and angles increase **clockwise** (pi/2 is east). Not the convention of `tpto` |
| `adjustheight` | Below |
| `allowidle=n` | Experimental. Despite its name it forces auto-away after 30 minutes, whatever the user's setting, and the end of the away animation does not clear it |

**`adjustheight`**, `=force` only, sets the avatar's hover height:

- One value: centimetres. `@adjustheight:-5=force` is 5 cm down.
- `<reference>;<scale>[;<offset>]`, in metres. NS: `(reference - the avatar's own pelvis-to-foot distance) * scale + offset`.
- CZ gives `value * factor + distance` with a factor of 0.01 by default, and `0.03;1` as equal to `3`. **The two sources disagree on the multi-value form.** The one-value form is the same in both.
- `offset` is in metres and defaults to 0.
- Limited to the viewer's hover range. The value is **saved** and is not undone when the object goes away. More than three values is an error.

`@getheightoffset=<ch>`: hover height in **centimetres** with two decimals, `-12.50`. No option.

---

## 9. Seeing: names, self, locations, rendering

### `shownames[:<uuid>]=n`

- Names of nearby avatars become stand-in names in tags, chat, hover text and lists. The user's own name stays (RLV hides it).
- **Name tags are still drawn**, with the stand-in name. RLV draws none. (CZ says tags are removed unless a setting is on; NS is newer.)
- An excepted avatar shows its real name everywhere, tag included.
- The stand-in depends only on the name, so it stays the same between sessions. Different people can share one.
- Only avatars nearby are replaced, as whole words, ignoring case, both display name and user name.
- Avatars' own chat text is not filtered; only their name. Text from objects and the system is.
- Turning it on or off refreshes tags and hover text at once.

### `shownametags`

| Form | Meaning |
|---|---|
| `shownametags=n` | No tags. Counts as a distance of 0 |
| `shownametags:<m>=n` | Tags only within this distance, in 3D. Smallest wins. A restriction in itself |
| `shownametags:<uuid>=n` | Exception for one avatar |
| `shownametags_sec=n` | Strict form |

- The user's own tag is never hidden (RLV hides it).
- Only tags: not chat names, lists or hover text. RLV's version also hides the people list.
- A plain `=n` beats every distance, from any object.
- The distance form is only in NS. The RFC had it as planned; CZ does not list it.

### Others

| Command | Meaning |
|---|---|
| `shownearby=n` | Experimental. Radar and nearby list are empty, nearby voice list hidden, and nearby names are **deleted** from hover text, `shownames` exceptions included. Name tags and minimap are not affected |
| `showself=n` | Experimental. The user's own body and body attachments are not drawn on their own screen. HUDs stay |
| `showselfhead=n` | Experimental. Own head, eyes, hair, and everything on a **head-group point** is not drawn. A mesh head worn on another point stays visible. NS says the system head still casts a shadow |
| `viewtransparent=n` | Experimental. Turns off transparency highlighting. In Firestorm the user can turn it on again, which NS calls an apparent bug (only `edit` or `showloc` really block it). The RFC's intent is to forbid it: Prism should |
| `viewwireframe=n` | Experimental. Turns wireframe off and forbids it. A locked HUD attachment also forbids it, without this command |
| `showhovertext:<uuid>=n` | One **prim**, not its linkset. UUID required |
| `showhovertextall`, `showhovertexthud`, `showhovertextworld` | All; HUDs only; everything but HUDs, body attachments included. No exceptions |

None of `shownearby`, `showself`, `showselfhead`, `viewtransparent` or `viewwireframe` takes an option or exceptions. How `showself` treats shadows and reflections is not settled.

### `showloc=n`

- Hides region and parcel names and coordinates in the interface. In object chat, system messages and hover text they become `(Hidden region)` and `(Hidden parcel)`; RLV writes `(Region hidden)` and `(Parcel hidden)`. RLVa covers all regions known to the viewer.
- **The world map stays usable**, without names. RLV closes it.
- About Land and region windows close, but the parcel's or region's owner may open them again.
- Teleport offers can be sent only to `tplure` exceptions and to online friends who gave the user map rights.
- Residents' chat is not filtered.

---

## 10. Chat and IM

| Command | RLVa difference |
|---|---|
| `sendchat` | Emotes with a `?` are replaced too, besides `" ( ) * = ^ _ ~`, ` -`, `- ` and `''`. Only `/me ` and `/me'` are emotes, not `:poses`. `/` lines of up to 7 characters pass |
| `emote` | Lifts only the shortening to 20 characters or the first full stop |
| `recvchat` | **Does not touch emotes.** RLV filters them. `((OOC))` passes if allowed in settings |
| `recvchatfrom`, `recvemotefrom` | Compared with the speaker only. RLV also compares the speaker's owner |
| `redirchat:<ch>` | Always **shouted**. Only chat that `sendchat` would filter is redirected. Positive channel required |
| `rediremote:<ch>` | All emotes, whole, always shouted |
| `sendchannel[:<ch>]` | Positive channels only |
| `sendchannel_except` | Below |
| `sendgesture=n` | Experimental. No gesture can be played |
| `sendim`, `recvim`, `startim` | Below |
| `sendimto`, `recvimfrom`, `startimto` | Blocks for one avatar or group; exceptions of the general command do not lift them |

**Groups are named by UUID.** RLV uses the group's name, or `allgroups`; RLVa knows neither.

**Distances** (RLVa only): `@sendim:<min>[;<max>]=n`, `@recvim:...`, `@startim:...`.

- It is a restriction by itself: IMs are blocked **except** with avatars between the two distances.
- Allowed if `min <= d <= max` and `min < max`. No maximum means unlimited. No negative values.
- So `@recvim:20=n` means "only from 20 m **or more**". NS's page contradicts itself: its caveat says the reverse, its formula says this. **Follow the formula, and test it.** `0;20` is the safe way to say "within 20 m".
- Several objects: largest minimum, smallest maximum.
- Avatars not in sight count as infinitely far. Groups are always outside.
- An option is tried as a UUID first, then as distances.

**`sendchannel_except`** (experimental): the reverse of `sendchannel`. NS says that it takes **two** commands: `@sendchannel_except=n` switches the list on and `@sendchannel_except:5=add` puts channel 5 on it; `@sendchannel_except:5=n` alone blocks nothing. In RLV that single command does block. CZ documents only the form with a channel, which suggests that it was meant to work alone.

**IM details**

- A blocked outgoing IM is still sent, as `*** IM blocked by sender's viewer`.
- A conference counts as allowed for sending only if every other member is.
- Offline IMs and IMs from Linden staff are never blocked (RLV hides offline ones).
- An open session does not count as "starting" one.
- A resident can IM `@stopim`: if the user may not start an IM with them, the session is closed and they get an automatic reply.

---

## 11. Giving, paying, groups

| Command | RLVa |
|---|---|
| `share[:<uuid>]=n`, `share_sec` | No giving items or folders to avatars, except those excepted. Dropping into object contents is not covered |
| `pay=n` | No paying **avatars** |
| `buy=n` | No buying objects or contents, **and no paying objects**. Land is not covered |
| `setgroup=n` | The active group cannot be changed. Joining is allowed, and the former group is made active again |
| `getgroup=<ch>` | Name of the active group, or `none` |

`pay` and `buy` take no option and have no exceptions. To block all spending a script needs both.

**`@setgroup:<name, uuid or none>[;<role>]=force`**

- Name: exact match first, otherwise a name that *starts* with it, ignoring case. The last such group in the list wins. `none` or the null UUID: no group.
- `role` sets the title, matched the same way. An unknown role is ignored; the group still changes.
- Fails if *another* object holds `setgroup`. The holder may use it (RLV: not even the holder).
- At most one forced change per **60 seconds**; more fail. An object that is the only holder of `setgroup` gets one extra.
- Unknown group: error.

---

## 12. Environment and debug settings

### `setenv`

- **Only one object can hold it.** A second `@setenv=n` fails, even from the holder.
- While held, environment windows are closed, and only the holder can use `@setenv_...=force`.
- Its changes go to a private copy. **On release that copy is dropped and the user's own environment returns.** In RLV they stay.
- Without `setenv`, forced changes go to the user's own personal lighting and stay.
- The setting `RestrainedLoveNoSetEnv` blocks only the restriction, not the force commands (NS: confirm in-world).

### `setenv_<name>:<value>=force`, `getenv_<name>=<ch>`

| Names | Value | Scale |
|---|---|---|
| `ambient`, `sunlightcolor` (old: `sunmooncolor`) | colour | stored value / 3 |
| `bluedensity`, `bluehorizon` | colour | stored value / 2 |
| `cloudcolor`, `clouddensity` (old: `cloud`), `clouddetail` | colour | as stored |
| `densitymultiplier` | float | stored value / 0.001 |
| `distancemultiplier`, `dropletradius`, `hazedensity`, `hazehorizon`, `icelevel`, `maxaltitude`, `moisturelevel`, `scenegamma`, `cloudcoverage`, `cloudscale`, `cloudvariance`, `moonbrightness`, `moonscale`, `sunscale`, `starbrightness` | float | as stored |
| `sunglowsize` | float | 2 - glow red / 20 |
| `sunglowfocus` | float | glow blue / -5 |
| `cloudscroll` | `x/y` | as stored |
| `cloudtexture`, `moontexture`, `suntexture` | UUID | |
| `sunazimuth`, `moonazimuth` | radians | 0 to 2 pi, anticlockwise from east |
| `sunelevation`, `moonelevation` | radians | -pi/2 to pi/2 |
| `eastangle`, `sunmoonposition` | fraction of a full turn | old; the moon goes opposite |
| `daytime` | 0-1, or -1 | below |
| `asset` | UUID | set only; sky, water or day cycle |
| `preset`, `daycycle` | name or UUID | set only, deprecated |

"Scale" is how the script's value is derived from the stored one; setting reverses it.

- Vectors use `/` in both directions. RLV replies with `;`.
- Replies have six decimals: `0.250000`, `0.100000/0.100000/0.300000`.
- **Old single letters**: a name that is not found is read again without its last letter. `r`/`x`, `g`/`y`, `b`/`d` are the three parts; `i` is the largest of them, and setting it scales all three. Bases: `ambient`, `bluedensity`, `bluehorizon`, `cloudcolor`, `cloud`, `clouddetail`, `sunmooncolor`, and `cloudscroll` (first two only).
- The first change freezes a moving sky into a fixed copy.
- `daytime:0..1` picks that moment from the nearest day cycle (RLV only freezes). `-1` returns to the shared environment. Anything else fails. There is no `reset`.
- `getenv_daytime` replies `-1.000000` if the sky is not fixed, else `2.000000`, a value that changes nothing if sent back.
- An unknown name fails. For `getenv_`, NS says in one place that this gives an empty reply and in another implies none.

### `setdebug`

`@setdebug=n` has a single holder too. `@setdebug_<name>:<value>=force` fails if another object holds it.

| Name | Read | Write | Note |
|---|---|---|---|
| `avatarsex` | yes | yes | Only remembered text, changes nothing. If never set: 1 for a male shape, else 0 |
| `aspectratio` | yes | no | Width / height of the view, three decimals. RLVa only |
| `renderresolutiondivisor` | yes | yes | Whole number; above 1 the scene is drawn at 1/n, as large pixels |
| `restrainedloveforbidgivetorlv`, `restrainedlovenosetenv` | yes | no | 0 or 1 |
| `windlightuseatmosshaders` | yes | no | Always 1 |

Names ignore case. Unknown names give an empty reply when read and an error when written. A value forced this way is not saved between sessions.

---

## 13. `acceptpermission`

RLVa answers yes only to *take controls* (from any object) and *attach* (from the user's own object that is not worn). Any other permission in the same request, animation included, shows the normal question. RLV also grants animation while seated. Experience requests are never granted this way.

---

## Open questions

Conflicts between sources:

1. **`camzoommin`/`camzoommax`**: RLVa works the opposite way round from RLV, by reading of code only. Following RLVa keeps its behaviour, following RLV keeps the meaning of the name.
2. **`adjustheight` with several values**: NS subtracts the avatar's own measurement, CZ does not.
3. **IM distance with only a minimum**: the NS formula and its own explanation say opposite things.
4. **`sendchannel_except:<ch>=n` alone**: blocks nothing (NS), or is the normal form (CZ, and RLV).
5. **`setoverlay_touch`**: restriction (NS) or force command (Wiki).
6. **Name tags under `shownames`**: drawn with a stand-in name (NS), or hidden unless a setting is on (CZ).
7. **Number of spheres**: six (NS); the RFC had no limit and planned four.

Not documented anywhere that was read:

- `setsphere`: drawing order; blur weights; whether the kernel size is a width or a radius, and its limit; colour space; sky and transparent surfaces; negative strength; tween curve; whether a reset is tweened; vertical sign of the aberration; which resolution "pixels" means.
- `setoverlay`: alpha limit for touch; drawing order inside a linkset; filtering; what `setoverlay_tween` does with a duration of 0 or less.
- `versionnum:impl`: the list of implementation ids.
- `showself`: shadows, reflections, mirrors.
- `setcam_fovmin` above `setcam_fovmax`, and the same for origin distances.

Check in-world before relying on it: everything in this list, and the parts of NS that its authors mark as inferred from code (`_except` locks, `setenv` with `RestrainedLoveNoSetEnv`, a `mode` out of range, the effect of `_sec` on block lists).
