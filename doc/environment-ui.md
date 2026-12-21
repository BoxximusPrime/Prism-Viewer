# Environment window, editor and settings items

How Prism lets the person choose, adjust, edit and share environment settings (skies, water and day cycles).
`environment-settings.md` is the data model and protocol; this document is the UI and the code that serves it.
The previous viewer (`E:\BoxxyViewer`) is the reference for behaviour: everything its Environment menu, Personal
Lighting, My Environments, fixed sky and water editors, day cycle editor and region/parcel environment panels can
do, Prism can do, in fewer windows.

## Layers

What is drawn comes from the first of these that is set:

1. **Edit**: the editor's live preview, while the editor is open on something.
2. **Local**: the person's own choice: a settings item applied to "me", Midday (Legacy), or Personal Lighting
   adjustments. Kept until "Use shared environment", a time-of-day preset, or (with the option on, the default)
   arriving from a teleport (`Session::teleport_arrivals`); one that fails changes nothing.
3. **Preset**: Sunrise, Midday, Sunset, Midnight (a keyframe of the default day, as before; `Ui::time_of_day_`).
4. **Shared**: the parcel's environment, else the region's, else the default day.

A layer holds a day cycle, or a fixed sky and water. A sky alone keeps the water shown when it was applied, and
water alone the sky (the old viewer does the same). A local day keeps the shared day's length and offset, else
those of the personal day before it, else 4 h and 16 h. The time slider (`graphics.day_position`) moves whichever day is drawn; with a fixed sky it has
nothing to move and is disabled.

Transitions: a layer change made by the person is instant, the editor closing blends over 1 s, a switch back to
shared after a teleport over 5 s, shared changes over 5 s (as before).

Local and preset exclude each other: setting one clears the other. Photo mode's presets and Region are for its
pictures only: they set the local layer aside (`Control::set_local_suppressed`), and leaving brings it back. Its Sky,
Water and Day arrows are the Now tab's quick picks (`EnvironmentWindow::step_pick`): they apply to me while the mode is
open, and leaving puts back the local layer, or the preset, as it was. A click on a name opens this window over the
picture, at its list of that kind (`Ui::open_photo_environment`); what is chosen there is for the pictures too, and the
window closes with the mode. It also has Pause clouds.

With Keep my environment after relog, the local layer is kept per account (`environment.local`): the asset and item
it came from, with the sky or water that was drawn beside it, or the settings themselves. `--environment-local`
shows a layer without touching the preferences.

An asset for "me" that can't be loaded or read is told (`Control::apply_failure`): in the window's status line when
it was chosen there, else in the inventory's.

`environment::Control` (`src/environment_control.h`) holds the edit and local layers, the cloud pause, fetched
settings assets, the settings item list, and talks to the session for applying, saving and making items.
`main.cpp`'s `frame_environment` reads the layers each frame and reports what it drew (`Control::set_shown`).
The Control lives on the UI thread; `Ui::environment()` gives it to `main.cpp`.

## Saving and permissions

As the old viewer, except where noted:

- **Save** uploads the settings and renames the item when the name changed. When the settings can't be given away it
  first takes transfer from the item (its base and owner masks, `Inventory::restrict_item`) and waits for the server
  to have done it (`Inventory::rights_taken`; the old viewer doesn't wait). If transfer can't be taken, nothing is
  saved. Save as does the same with the item it makes.
- A day takes the no-transfer mark when a key or track that can't be given away goes into it, not when one is only
  looked at.
- **Save as** makes a new item beside the one it came from, with its next-owner permissions. An item that can't be
  modified is copied by the server instead (`Control::copy`), so it stays its creator's with their permissions.
  From the Library, the Marketplace listings or the Trash the new item goes to the Settings folder.
- Everyone may copy a settings item made here (unless it can't be given away).
- A Library item's rights are everyone's, and it can always be copied.
- A change to the land carries the no-modify and no-transfer flags of what it was made from, sent by reference or
  by value. An unchanged item goes by reference; anything else as a day.
- A change is for the land it was asked for on: it fails when the agent has left that parcel or region before it is
  sent (`EnvironmentLand`, and `Session::change_environment` for the region).
- A sky made here, or imported from WindLight, is saved with `reflection_probe_ambiance` 0, so other viewers don't
  adjust it as a pre-PBR sky. One read without it stays without it.
- A save, create or land change still running when the login ends is answered as failed.

## Environment window (`ui/environment.rml`, `src/ui_environment.cpp`)

Replaces the Time of Day window. World > Environment... opens it on Now, My Environments... on Inventory, Personal
Lighting... on Adjust. Four tabs.

**Now**
- The source: what is drawn and where it comes from (Region, Parcel, Personal, Preset, Default) and its name, with
  **Use shared** while a personal choice or preset is on.
- Presets: Sunrise, Midday, Sunset, Midnight, Legacy midday (a chip each; the active one selected).
- Time: the two time sliders (`day-time`, `day-time-fine`, handled by `Ui` as before) and a button back to the
  real time.
- Quick picks: Sky, Water and Day, each `‹ name ›`: the arrows step through settings items of that kind (inventory
  then library) and apply each to me; the name opens the Inventory tab filtered to that kind.
- Pause clouds; Use shared after teleport (default on); Keep my environment after relog (default off).

**Inventory** (the old My Environments)
- Kind chips (All, Days, Skies, Water), a search field, a Library chip (library items shown or not).
- The list, grouped by folder; groups fold, at most ~150 rows are laid out (RmlUi lays out the whole HUD on every
  change: search narrows, never a 400-row list).
- The selected item's actions: **Apply** (to me), **Edit**, **Parcel**, **Region** (shown when allowed), and a
  menu with Copy UUID and Delete (to trash, after a confirmation). **New** makes a Sky, Water or Day.

**Adjust** (Personal Lighting)
- The fields marked `personal` in `environment_fields.h`, in Sky, Sun & Moon, Clouds and Water groups.
- The first change copies the sky drawn now into a local fixed sky; later changes edit that sky. **Reset** (after
  a confirmation) goes back to what was drawn before the first change. Cancelling the colour picker puts the exact
  colour back; when that colour was the only change, the local sky goes too.
- Off while the editor is open (what is drawn is its preview) and for the second that blends away.

**Land** (the old region and parcel environment panels)
- Parcel | Region switch. Each shows the day in use, its length (4–168 h, 0.5 h steps) and offset (−11.5–12 h),
  and per-track slots (Water, Ground, Sky 2–4). Region adds the three track altitudes (100–4000 m, 25 m steps,
  at least 100 m apart). Choose a day (or a sky or water for one track) from the inventory, **Customize** (the
  editor on the shared day, its Apply commits to the land), **Use region's** / **Use default**, **Apply**.
- Without the right to change it, everything shows and nothing can be changed.
- What is staged belongs to the land it was staged on: leaving it drops the changes. A target's controls are off
  while its change is being sent (the day first, then each track).
- A sky or water put on the land from the Inventory tab or the inventory's menu becomes the whole environment; only
  the Land tab's track slots name a track.

## Environment editor (`ui/environment-editor.rml`, `src/ui_environment_editor.cpp`)

One window for a sky, water or day cycle.

- Top: the kind, the name field, **Load** (a settings item of this kind), **Import** (a legacy WindLight `.xml`).
- Sky: tabs Atmosphere, Light (sun, moon, stars, glow), Clouds. Water: one page. All rows come from
  `environment_fields.h`.
- Day: track buttons (Water, Ground, Sky 2, Sky 3, Sky 4), a timeline with the keyframes (click to select, drag to
  move, at most 20 per track, at least 2.6% apart), a scrubber with the time, Play / Pause and step, add, delete,
  and load a keyframe from inventory, clone and clear a track; under it the selected keyframe's sky or water page.
  Shift-drag copies a keyframe; with the timeline focused, Left and Right step the time 1% (Shift 4%).
- Image fields offer None and the usual textures (Default; Blank too for the water's normal map).
- Bottom: **Save** (when the item can be modified), **Save as** (a new item), **Apply** to Me, Parcel or Region,
  **Close**. Closing with changes asks first.
- While open, what it edits is the edit layer: every change shows at once in the world.
- An item the person cannot modify, or a library item, opens read-only for saving, but can still be previewed,
  applied and saved as a copy (when copyable).
- With no item (World > Environment > New... or Customize with nothing to start from) it starts from what is
  drawn now. A new day starts from the land's day, or from the default day when the land's may not be copied or
  changed. Customize keeps the land's day's own restrictions.

## Inventory

Settings items open in the editor (double-click, Open). The context menu adds Apply to Me, Apply to Parcel,
Apply to Region, but not for items in the Trash. The New menus add New Sky, New Water, New Day
(`Inventory::NewItem::sky/water/day`).

## Code map

| File | What |
| --- | --- |
| `src/environment.h/.cpp` | Data model; adds writers (`write_sky`, `write_water`, `write_day`, `format_asset`), defaults, az/el. |
| `src/llsd_format.cpp` | `llsd::format_notation`, `llsd::format_xml`. |
| `src/environment_fields.h/.cpp` | The editable fields table: labels, ranges, display transforms. |
| `src/environment_control.h/.cpp` | Layers, assets, item list, apply/save/create/copy through the session. |
| `src/session.cpp` | `save_settings`, `change_environment`, region rights, settings capabilities. |
| `src/inventory.cpp` | `NewItem::sky/water/day`, `create_named_item`, `copy_named_item`, `restrict_item`, `rights_taken`, `set_everyone_mask`. |
| `src/ui_environment.cpp`, `ui/environment.rml/.rcss` | The Environment window. |
| `src/ui_environment_editor.cpp`, `src/ui_day_timeline.cpp`, `ui/environment-editor.rml/.rcss` | The editor and its timeline element. |
| `src/main.cpp` | `frame_environment` draws the layers; `frame_clouds` honours the pause. |

## Status (2026-12-18)

Written: data layer (writers, fields table, az/el), session (settings saves, ExtEnvironment changes, region rights,
New Sky/Water/Day), `environment::Control` and `frame_environment` layers, the Environment window (four tabs), the
editor with `<prism-day-timeline>`, Ui wiring (World menu, Ctrl+Shift+T, inventory Open/Use/Apply/New, texture
picker target `environment`), `--environment-local` and `--environment-edit`. The review's 44 findings, and three more
from the review of the fixes, are fixed and built.

Seen working online, in the build before those fixes: Now (Sunset, Midday (Legacy), Use shared, time slider, Real
time, Sky arrows), Inventory (filters, search, Use, Edit), Adjust (a slider, Reset), Land read-only on land without
rights, the editor's pages, keys, playback and unsaved prompt, and Use from the inventory window's menu.

Seen working offline, in the build with them (`--test-scene shadows` with `--environment-edit`): a WindLight sky and a
day open; Save, Save as and Apply are disabled without a login; Use for me; the time sliders are disabled for a fixed
sky; photo mode's Sunset and Region leave the personal sky as it was; cancelling an untouched colour on Adjust makes
no personal layer; the day editor's step, Add key, playback (rows follow, edits locked) and water track.

Seen working online in that build (Shark Bait, no rights on the land): Pause clouds (sky pictures 10 s apart differ by
a mean of about 4 of 255 running, 0.2 paused); Inventory search, Use and double-click (a Library PBR sky); the editor on
an own day and a Library sky (Save only after a change, never for the Library; Apply disabled); Adjust locked while the
editor is open; Shift-drag copies a key; a cancelled colour comes back exactly; the texture picker's Default button, and
it closes when another key is selected; Discard; Land read-only. The agent pipe refuses the list's folder rows
(`env-group-<n>`: "group" is on its deny list), so it reaches items only through search or open folders.

Not tried yet, all online: Save (with a new name too), Save as (from a Library item and one that can't be modified),
New Sky/Water/Day, saving a day with a no-transfer key (if the server never takes transfer, every such save fails with
"The item could not be made no transfer"; `inventory-errors.log` has its answer), Apply to Parcel/Region and the Land
tab with rights, a teleport that arrives and one that is refused, Keep my environment after relog, double-click in the
Inventory window.

Known gaps: the altitude tracks are edited and sent but the ground track is always the one drawn; Parcel Owners May
Override Environment (an estate setting) is not offered; no drag and drop onto Land's track slots; sun and moon have
sliders and a pad, no beacons; a day offset of 0 is now sent, untested on the server; in a test scene with its own sun
the Now tab's clock does not follow the sky.
