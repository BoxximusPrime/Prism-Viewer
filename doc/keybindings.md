# Keybindings

Every key the viewer acts on is an action in one `Keymap` (`src/keymap.h`), owned by the window. Settings > General > Keybindings lists them and lets the person rebind them.

## Design

- **Action**: an id that is saved (`camera.mouselook`), a label and category shown in Settings, a default `KeyChord`, a scope, a trigger, and an optional `when` predicate. Features add their actions at startup with a handler: `keymap.add(action, [] {...})` for press/repeat, `keymap.add(action, [](bool down) {...})` for hold. `owner` lets `forget(owner)` drop handlers when their object goes (the `Ui` does this in its destructor).
- **KeyChord**: a Windows virtual-key code plus Ctrl/Shift/Alt. The middle and side mouse buttons are keys too (`Middle mouse`, `Mouse 4`, `Mouse 5`). Text form `Ctrl+Alt+Shift+Key` (`key_text`, `parse_key`); symbol keys use their US-layout character.
- **Dispatch**: `window_proc` hands every key and middle/side-button message to `Keymap::message` before anything else reads keys. When an action takes a key down, its auto-repeats, its release and the `WM_CHAR` that follows are taken too, so nothing downstream sees half a key. Keys no action takes pass on unchanged to the fixed handlers (movement, Escape, Enter, editing keys) and to gestures, so a viewer shortcut beats a gesture on the same key.
- **Scopes**: `global` (always), `world` (nothing in the interface has the keyboard: `!Ui::keyboard_captured()`), `build` and `mouselook` (inside world), and `inventory` (the Inventory window focused or under the mouse, no field typed in). The caller computes the live set (`key_scopes` in `main.cpp`). When two live actions share a chord the more specific scope wins, so a build action can reuse a world key. A global action bound to a *typing key* (printable, editing or navigation keys, Ctrl+A/C/V/X/Z/Y, Ctrl+arrows) acts as world, so a rebind can never steal keys from a focused text field.
- **Triggers**: `press` (once; repeats swallowed), `repeat`, `hold` (handler gets down and up; `down(handle)` polls it). A press matches modifiers exactly. A hold also matches with extra Shift or Alt held, so push-to-talk keeps working while running.
- **Polled keys**: movement reads keys every frame (`polled_key` in `main.cpp`). It skips a key an action took (`taken`) or would take now (`claims`), so Freeze world's F does not also fly, and a shortcut bound to a movement letter does not also walk.
- **Conflicts**: binding a chord takes it from any action in an overlapping scope (same effective scope, or either one global). The page marks the row that lost its key.
- **Persistence**: `UserPrefs` key `keybindings`: `{id: "Ctrl+P"}` only where the key differs from the default, `""` for unbound. Ids not registered in this build are kept.
- **Menus**: `<span class="menu-shortcut" data-action="window.settings">` is refilled from the keymap whenever a binding changes, and so is the `title` of an element with class `key-title` and a `data-action`.
- **Settings page**: one row an action (Action, Binding, Default), grouped by category. Double-click a row to listen. The next key with its modifiers becomes the binding; Escape cancels, Backspace clears, and a click elsewhere cancels. A changed row shows a Reset button while hovered; Reset all restores everything. A note at the top says how to set a key.

Only shortcuts are actions: keys that toggle a feature or open a window. Low-level keys stay hard-coded: movement (WASD, arrows, E/C, PageUp/PageDown, Space, fly on F/Home), Enter to chat, Escape's cancel chain, and editing keys in fields.

## Actions

| Id | Default | Scope | Notes |
|---|---|---|---|
| `movement.always_run` | Ctrl+R | world | pulses `LocomotionInput::toggle_run` |
| `movement.sit` | Alt+Shift+S | world | |
| `camera.mouselook` | M | world | |
| `window.inventory` | I | world | |
| `window.world_map` | Ctrl+M | global | |
| `window.minimap` | Ctrl+Shift+M | global | |
| `window.search` | Ctrl+F | global | not in a script or notecard, where the editor finds |
| `window.settings` | Ctrl+P | global | |
| `window.close` / `window.close_all` | Ctrl+W / Ctrl+Shift+W | global | |
| `view.full_screen` | F11 | global | |
| `view.interface` / `view.huds` | Ctrl+Alt+F1 / F2 | global | |
| `view.show_transparent` | Ctrl+Alt+T | global | |
| `world.home` | Ctrl+Shift+H | global | |
| `environment.region` .. `environment.midnight` | Ctrl+Shift+X/O/Y/N/Z | global | X, Y and Z act as world (typing keys), so Ctrl+Shift+Z is redo again in the editors |
| `photo.mode` | Ctrl+Shift+S | global | enters and leaves photo mode |
| `photo.shutter` / `photo.freeze` / `photo.guides` / `photo.backdrop` / `photo.controls` | Space / F / G / B / Tab | world | only in photo mode: F flies and Space stops otherwise |
| `photo.leave` | Escape | global | only in photo mode |
| `inventory.delete` / `inventory.delete_alternate` | Delete / Shift+D | inventory | the selection in the pane under the mouse; two actions because an action has one key |
| `build.create` | Ctrl+B | world | |
| `build.link` / `build.unlink` | Ctrl+L / Ctrl+Shift+L | build | |
| `build.duplicate` | Ctrl+D | build | |
| `build.delete` | Delete | world | while something can be deleted |
| `build.vertex_snap` | V (hold) | build | |
| `voice.push_to_talk` | Middle mouse (hold) | global | a mouse button is captured until released |
| `debug.frame_rate`, `debug.capture`, `debug.streaming`, `debug.resource_monitor`, `debug.element_picker` | F3, F4, F5, F6, F10 | global | not while an IME composes |

Ctrl+W, Ctrl+F, Ctrl+M, Ctrl+P and the other global shortcuts still work while typing in a field, as before; Ctrl plus one of A/C/V/X/Z/Y or an editing key never does.

## Fixed keys

- Movement: W/A/S/D, arrows, E/C, Page Up/Down, Space, fly on F/Home, Shift to slide, the free camera's keys.
- Escape's cancel chain (menus, dialogs, mouselook, handle drags, build mode, the camera's return).
- Enter to chat, and Enter/Escape/Tab/arrows in chat, DMs, dialogs and fields.
- Window-local keys: the code editor (Ctrl+A/C/X/V/Z/Y, Ctrl+S, Ctrl+F, Tab), the colour picker, inventory and friends type-select, inventory Ctrl+Z/C/X/V, and E/T/Ctrl+Shift+E over Inventory and Outfits.
- Modifier modes: Ctrl and Ctrl+Shift held turn build handles to rotate and stretch; Alt+drag moves the camera; Alt lets clicks through nameplates.
- Gesture keys come from gesture assets.

## Left open

- Escape has more than ten consumers. The one at `dismiss_object_menu` in `window_proc` is ungated and clears the selection even while typing.
- `build.rml` names Ctrl and Ctrl+Shift on the Focus and Move tools' switches, which have no code behind them.
- Symbol keys are saved and shown by their US-layout character, whatever the keyboard layout.
