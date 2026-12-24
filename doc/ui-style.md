# Prism UI foundation

The floating-dock concept in [the concept archive](ui-concepts/2026-11-04/01-floating-dock.png) is the material reference. The implementation keeps its charcoal glass, restrained green accent, fine edges and compact typography. Local-chat text has no panel behind it.

## Authoring

The UI document contains a centered login page and an in-world HUD page. Authentication, connection progress and verification challenges stay on the login page; an online session shows the HUD, with logout in Settings. Failure or logout returns to login. Offline style samples and replay previews show the HUD without opening a session. Hidden pages suppress focus and pointer input, and the active page follows session state through hot reload.

Load `ui/theme.rcss` before a screen's layout stylesheet. Keep shared colors and controls in the theme; keep positions, screen dimensions and application logic in the screen. RML, RCSS and supported image edits hot-reload with the existing validation and rollback behavior.

The default density is intended for desktop use: 14dp body text, 14dp window padding, 24dp title bars, 30dp text fields and 5dp × 10dp button padding. Shared spacing is 12dp. These dimensions live in the theme, so screens inherit the same compact controls.

```xml
<link type="text/rcss" href="theme.rcss" />
<link type="text/rcss" href="my-screen.rcss" />

<prism-window id="my-window" title="Window">
    <label for="name">Name</label>
    <input id="name" type="text" />
    <button class="button-accent">Continue</button>
</prism-window>
<div class="floating-text">Maya: This light is lovely.</div>
```

| Primitive | Use |
| --- | --- |
| `<prism-window title="…">` | Floating window with generated title bar, close button, dragging, resize grip and scrollable contents |
| `<prism-frame-graph>` | Frame-rate readouts and native graph geometry, fed by `Ui::record_frame` |
| `.glass` | A top-level floating panel, popup or dock; rounded material, edge and shadow |
| `.glass-bottom-edge` and `.glass-bottom-rule` | A glass surface without its usual outline, plus a bottom-only divider child |
| `.elevated` | Add to `.glass` for a deeper, softer window shadow; compact toolbars use the base shadow |
| `.surface` | An opaque nested section inside a window |
| `.toolbar` | A compact horizontal group; combine with `.glass` |
| `.heading`, `.divider`, `.option` | Window heading, subtle separator, label/control row |
| `.close` | A fixed square button with its glyph centered in both axes |
| `button`, `.button-accent` (or `.primary`), `.flat`, `.selected` | Default, green accent, quiet and selected actions; shared hover, pressed, focus and disabled states |
| `input`, `label` | Text/password fields and checkboxes with consistent dimensions and keyboard focus |
| `.floating-text`, `.accent` | Unboxed text with a small glyph shadow; optional green emphasis |
| `.hidden`, `.gone` | Hide with opacity while suppressing input/focus, or remove from layout |
| `.clip` | Explicit rectangular clipping, including material shadows and positioned children |

Theme variables are declared on `body`: `--accent`, `--text`, `--muted`, `--surface`, `--control`, `--control-hover`, `--edge`, `--glass-tint`, `--glass-edge`, `--radius`, `--control-radius`, and `--space`. Override them on a narrower element when needed. Use `dp` for lengths so the layout and material follow the display's DPI.

Each `.glass` surface also defines `--glass-shadow-opacity`, `--glass-shadow-softness`, `--glass-shadow-x`, and `--glass-shadow-y`. Defaults are `0.22 6dp 0dp 2dp`; `.elevated` uses `0.32 10dp 0dp 5dp`. Override these on the surface, including in hover/focus styles. Nested glass starts with its own base shadow.

The body lets empty-world pointer input pass through. Surfaces and controls opt into input; hidden subtrees and floating text pass it through. Reduce motion removes material fades. Reduce transparency makes every glass surface opaque and skips blur dispatches.

## Reusable windows

Use `prism-window` for floating windows. It already receives the glass material and elevated shadow; its authored children become the content area. Place it under the document body, and give it a stable ID to preserve its state across hot reloads. Settings, Login and the style sample use this same element.

```xml
<prism-window id="places" title="Places">
    <label for="place-name">Name</label>
    <input id="place-name" type="text" />
    <button id="visit-place" class="primary">Teleport</button>
</prism-window>
```

```css
#places {
    left: 24dp;
    top: 80dp;
    width: 420dp;
    min-width: 300dp;
    min-height: 180dp;
    max-width: 720dp;
    max-height: 80vh;
}
```

The title bar moves the window. The bottom-right grip resizes it, honoring RCSS minimum/maximum dimensions and the viewport edge. Windows come forward when clicked or focused. After moving a window, viewport and DPI changes keep it reachable. Height initially follows the contents; after resizing, excess contents scroll inside the window while the title bar and grip stay fixed. The scrollbar styling is shared with the component.

The close button works with the mouse, Enter and Space. Closing hides the window and clears focus from its descendants; it retains its contents and emits a bubbling `windowclose` event on the window element. Application listeners can update their toggle state or return focus to the control that opened it. Use `prism::UiWindow::SetOpen(true)` to reopen, `IsOpen()` to query visibility, and `Content()` to append content from C++. `SetInnerRML()` and `GetInnerRML()` operate on authored contents without duplicating the generated chrome. Updating the `title` attribute changes the caption as plain text. Optional `icon` and `action-icon` attributes add a title icon and a placeholder title-bar action.

For initial hiding, use `class="hidden"`. Shared styles address `.window-titlebar`, `.window-move`, `.window-close`, `.window-content` and `.window-resize`. Content has an internal wrapper, so prefer descendant selectors such as `#places input` instead of `#places > input`. IDs ending in `-move`, `-close`, `-minimize`, `-content` and `-resize` are generated from the window ID; reserve these for the component.

Hot reload preserves open/closed and minimized state, stacking order, content scroll and user-adjusted position/size for windows with stable IDs. Untouched windows continue to follow edited RCSS layout. This state lasts for the running viewer session; it is not written to disk. Resizing currently uses the bottom-right grip; docking is outside this component.

The minimize button beside the close button takes the window off the screen and puts a small button with its title and icon under the top bar (`src/ui_window_tray.cpp`); clicking that brings the window back where it was. A minimized window is still open: `IsOpen()` stays true, `IsShown()` says it is on screen, and no `windowclose` is sent. `SetOpen(true)`, `Activate()` and focusing it bring it back. Code that toggles a window calls `restore_window(id)` first, so a dock button or key brings a minimized window back rather than closing it. Add the class `no-minimize` to a window that should not have the button: dialogs that wait for an answer, pickers, windows that close themselves, and direct messages, which have their own.

## Settings navigation

Buttons and text and checkbox controls use a 0.1-second border highlight on hover and a 0.5-second return on mouse-out. Settings and inventory open with a short width-then-height expansion, a passing glare, and a quick content reveal. Reduce motion disables these effects.

The settings window keeps its category tree expanded. The tree and the page area are separate `content-pane` columns, each scrolling on its own (the shared `.content-pane` class in `theme.rcss` gives the darker panel background). Its pages are General → Camera, Storage and Account, Graphics → Quality and Performance, and Interface → Accessibility. Quality contains draw distance, object/avatar detail, sun shadows, reflection probes, automatic exposure and VSync. Changes take effect immediately and persist in user preferences; the active page and graphics choices survive UI hot reload. At narrow widths, quality dropdowns sit below their labels.

To add a page, give its `.settings-group` heading a `data-group`; place `.settings-link` buttons with matching `data-group` and unique `data-page` values in a `.settings-children` container; then add a `.settings-page` with the matching `data-page`. The existing navigation handler switches pages and selection styles without a page-specific C++ handler. Page-specific controls still need their own application behavior.

## Inventory experiment

Press **I** while the world has keyboard control to toggle the inventory floater. It uses the shared window component and shows folders and items loaded by the inventory service; inventory actions such as Upload remain placeholders. The search field captures keyboard input and retains its draft across UI hot reload. Toolbar icons use Lucide assets; item icons are copied from the original Prism viewer. See the notices in `ui/inventory-icons/`.

## Location bar

The HUD's top bar displays the current simulator name. Focusing the location field selects a SLURL built from the simulator name and current region-local avatar position; Escape or a left-click outside returns to the name. Pressing Enter submits a Second Life SLURL for teleporting. Failures open a modal with the reason and an OK button; Enter, Escape, and the close button dismiss it. The HUD remains visible during teleporting. Home still shows an unavailable notice, and the star and search icons are decorative. Saved world replays do not contain simulator names, so they show “Location unavailable”.

For edge-aligned glass, combine `.glass` with `.glass-bottom-edge` and add a `<div class="glass-bottom-rule"></div>` child. The material outline is transparent and the child draws only the lower divider, leaving glass, blur and shadow intact. Position the surface normally; the rule follows its bottom edge.

## Nearby chat

Enter focuses the bottom-left chat field when the world has focus. While it is focused, movement keys are suppressed; Escape or a left-click outside the field removes focus without clearing the draft. Enter sends normal chat on channel 0, clears the field, and keeps it focused; Enter on an empty field returns focus to the world. A failed send keeps the draft and displays an error. Incoming simulator messages appear as unboxed text above the bar, with up to 20 recent messages retained in a height-limited area. Each remains fully visible for ten seconds, fades over the next second and is then removed. UI hot reload preserves the remaining lifetime. The chat bubble and microphone icons are decorative; voice is not implemented. Draft and visible history are not saved to disk. Chat is not included in session evidence logs.

The Chat History window has the people nearby in a column at its left (`.people-list`, `src/ui_people_list.cpp`), the list group chats use. Voice marks change by opacity and colour only, so they cost no layout.

The simulator exchange is covered by packet fixtures and a loopback circuit test, including reliable packet deduplication. Live chat has not been verified in a connected session. Other channels, chat commands and voice are not implemented.

## Frame rate HUD

Press **F3**, use **Settings → Graphics → Performance → Frame rate**, or launch with `--fps-hud`. The HUD sits at the lower right and lets pointer input pass through to the world. Its three readouts and matching traces are FPS (green), 1% low (blue-white) and 0.1% low (amber). The upper graph shows 30 seconds; the lower graph shows individual frame rates over one second, so short stalls are visible. Both have automatically scaled FPS axes. `--fps-hud` also enables UI for an offline replay; it cannot be combined with `--no-ui`.

Four rendering counters appear below the graphs: **Draw calls**, **Occlusion saved**, **Occluded objects**, and **Triangles**. They describe the main camera's world geometry, excluding UI, probe and full-screen passes. Occlusion saved counts rejected potential draws; Occluded objects counts instances removed by occlusion after frustum culling. Disabled occlusion shows **Off**. The indirect renderer labels its work **Draw candidates** and **Triangle candidates**, since additional GPU rejection is not read back for the HUD.

Counts refresh at most four times per second from the latest submitted frame. Collection runs while the HUD is enabled, using CPU counters without enabling diagnostic timers, resource scans or GPU readbacks. Hiding and reopening the HUD or resetting frame statistics clears stale counts; hot reload retains them. On short viewports, the plots shrink to keep the readouts visible.

Loaded UI images use linear filtering and mipmaps for smoother scaling. Use images at their native pixel size when possible; font atlases retain their existing single-level sampling. Mip levels count against the UI texture and per-frame upload budgets.

```xml
<prism-frame-graph id="fps-hud" class="glass gone" />
```

`FrameStats` samples the same real loop interval passed to the renderer's frame metrics, including presentation waits. It retains the most recent 30 seconds, capped at 16,384 frame intervals, and refreshes statistics and the long-term history at most four times per second. The one-second plot updates per frame and uses `1000 / frame interval` for each point; values above its ceiling are clipped. FPS is `1000 × frame count / total milliseconds` over the latest 500 ms of whole frame intervals (or all available frames during startup). Each low uses the retained 30-second window and is `1000 / mean duration` of the slowest 1% or 0.1% of frames, rounding the number of tail samples upward with a minimum of one. Early low readings therefore use a small sample, until more frames accumulate.

The first interval, minimized time and intervals following screenshot capture are excluded. Real stalls are retained. Hiding the HUD stops collection; showing it starts a fresh window. Hot reload preserves the visible HUD's samples. No timing files or GPU readbacks are needed for this HUD.

`UiFrameGraph` draws the graph using the existing RmlUi geometry renderer. Readout styles also supply the trace colors (`.fps-average`, `.fps-low1`, `.fps-low01`). The frame-statistics model is independent of UI and has CPU tests for averages, tail calculations, stutters, expiry, invalid samples and bounded storage.

## Asset streaming

Press **F5** to open or close the Asset streaming window. It shows pending, ready and failed CPU asset representations by type, fetch and decode queue/worker counts, and the IDs and reasons of failed assets. Retryable failures are marked. The window refreshes up to four times per second while open, and its position, size and visibility survive UI hot reload. The close button also hides it.

These are current interested requests, shared by consumers, rather than a fixed total for the whole scene. Ready means the CPU result is available; GPU uploads may still be pending. The pipeline rows cover the shared fetch/decode pools, while legacy materials use a separate worker. Failure details are limited to 64 per asset type; the counts and the number omitted still cover all current failures. Requests rejected before admission are not included.

## Rendering extension

`UiGlassInstancer` registers `prism-glass` using RmlUi's [decorator API](https://mikke89.github.io/RmlUiDoc/pages/cpp_manual/decorators.html). Its material data is rendered through RmlUi's compiled-shader interface, in normal element paint order:

```css
.glass {
    background-color: transparent;
    border: 1dp transparent;
    border-radius: 12dp;
    decorator: prism-glass(rgba(24, 27, 25, 242) rgba(204, 216, 207, 38) 0.32 10dp 0dp 5dp) border-box;
}
```

Arguments are **tint**, **edge color**, **shadow opacity** (0–1), **shadow softness**, **horizontal offset**, and **vertical offset**. The last three are optional lengths, defaulting to `6dp 0dp 2dp`, so existing three-argument materials still work. Softness is the Gaussian standard deviation, must be nonnegative, and zero gives a hard shadow with an antialiased edge. Offsets may be negative; zero opacity removes the shadow. RmlUi's RGBA syntax uses 0–255 alpha. The decorator paints the border box; the transparent CSS border reserves space. Colors are converted to linear light before compositing with the world. Rounded coverage is antialiased, and `dp` lengths follow DPI. Element opacity controls the entire material.

Shadows follow the rounded panel outline and composite in the same material draw, without another blur texture or pass. The draw bounds include the offset and four standard deviations of falloff before applying the ancestor clip. These are outer black shadows on the glass material, not general CSS `box-shadow` support.

The renderer lazily downsamples and blurs the world once per frame when visible glass requires it. All surfaces reuse those two half-resolution textures; adding a panel adds a material draw, not another scene blur. Fully hidden or clipped-out surfaces do not draw. The GPU blur timer covers the shared blur, and material draws are included in UI draw counts.

`UiButton` supplies the native `<button>` element using RmlUi's form-control base. Disabled buttons receive the disabled pseudo-state and cannot take keyboard focus or normal user clicks. Application handlers still own the actions.

Files:
- `src/ui_elements.h/.cpp`: button/window behavior, the window content parser and frame-rate graph rendering.
- `src/frame_stats.h/.cpp`: rolling frame-rate statistics used by the HUD element.
- `src/ui_renderer.h/.cpp`: glass decorator and GPU integration.
- `shaders/glass.hlsl`: blur, rounded material, edge and shadow.
- `ui/theme.rcss`: shared tokens and primitives.
- `ui/app.rml`: composition root, using native RmlUi templates.
- `ui/login.rml/.rcss`: login page and authentication states.
- `ui/hud.rml/.rcss`: top/location bar, favorites, dock, local chat, chiclets, nameplates, and the small landmark dialog.
- `ui/settings`, `inventory`, `friends`, `direct-message`, `ao`, and `streaming` RML/RCSS pairs: major floaters.

`app.rml` lists the paired stylesheets in cascade order: shared theme first, then pages and floaters. (RmlUi otherwise loads template styles before document styles.) Shared controls and window chrome remain in `theme.rcss`; no per-control files are needed. Templates compose into one document so focus, stacking, input handling, and page visibility retain their behavior. Hot reload clears RmlUi's template cache, validates the assembled document, and keeps the last working document if an included file fails.
- `ui/style-sample.rml`: sample fragment using those same primitives.

## Sample and checks

Launch `prism.exe --ui-style-sample` to see the material sample with the normal offline world. This mode creates no login session and reads no saved credentials. The sample buttons demonstrate rendering and focus states; they do not implement viewer workflows. Changes to the sample and theme hot-reload together.

The same flag can be added to a saved offline world replay, including a bounded `--hidden --frames N --capture path.bmp` run. Normal replays retain their UI-free behavior.

The UI smoke test renders the sample to `ui-tests/direct/ui-style-sample.bmp` (and the indirect counterpart). It checks multiple independent glass surfaces, hidden-surface removal, unboxed text, transparency reduction, disabled focus, parent clipping, linear color, rounded corners, reload rollback, keyboard behavior, DPI layout and resize. Shadow pixel checks cover zero opacity, extended soft falloff, zero softness and positive/negative offsets.

The separate `build/ui-style` Release build enables D3D12/NVRHI validation and is used for this change while the main executable is in use.

Verified on 2026-11-04: `ui_platform`, `renderer`, `ui`, `ui_indirect`, `frame_metrics`, and `ui_indirect_metrics` passed (6/6) in that validation-enabled build. The two UI tests include the material/sample checks above. A 3,000-frame offline room replay also completed with the sample visible and no dropped draws or pending work. This is functional validation, not a performance comparison.

[Native room preview](ui-artifacts/2026-11-04/shadows/world-sample.png) · [Offline sample](ui-artifacts/2026-11-04/shadows/offline-sample.png) · [Validation record](ui-artifacts/2026-11-04/shadows/validation.json)

The shadow follow-up passed the same six checks, then repeated both UI modes and indirect metrics after the final close-button alignment adjustment. Native captures confirmed the close glyph is centered in both axes at 100% scale, with a 3,000-frame room replay for the updated materials.

The reusable-window follow-up passed all six checks with D3D12/NVRHI validation enabled. The UI tests exercise title dragging, control interaction without dragging, minimum/maximum resizing, wheel scrolling with a fixed title bar, hot-reloaded geometry/scroll, keyboard close and focus return, native mouse capture cancellation, viewport/DPI constraints, plain-text captions, standalone windows and stacking after the front window closes. The resized state is also rendered to `ui-window-resized.bmp`.

[Window preview](ui-artifacts/2026-11-04/windows/world-sample.png) · [Resized window](ui-artifacts/2026-11-04/windows/resized-window.png) · [Window validation](ui-artifacts/2026-11-04/windows/validation.json)

The compact-theme and frame-rate HUD follow-up passed seven checks: `ui_platform`, `frame_stats`, `renderer`, `ui`, `ui_indirect`, `frame_metrics` and `ui_indirect_metrics`. Both UI render paths verify three colored graph traces, pointer pass-through, F3/repeat handling, hidden sampling, reset and hot-reload preservation, alongside the window checks. A 3,000-frame room replay completed with no dropped draws or pending work. The final HUD readouts matched independent calculations from its frame CSV. The saved room still has four previously known missing texture representations.

[Compact room preview](ui-artifacts/2026-11-04/hud/world-sample.png) · [Compact offline sample](ui-artifacts/2026-11-04/hud/offline-sample.png) · [Synthetic graph check](ui-artifacts/2026-11-04/hud/graph-test.png) · [HUD validation](ui-artifacts/2026-11-04/hud/validation.json)

To launch the separately verified build:

```powershell
.\build\ui-style\Release\prism.exe --ui-style-sample --fps-hud
```

## Current boundary

Glass samples the world backdrop. Use `.surface` for nested UI sections. This material is for axis-aligned desktop overlays with rectangular ancestor clipping; it does not add general CSS filter/layer compositing, transformed UI, or rounded ancestor clip masks. Keep scrolling content inset from rounded panel corners. The fixed blur kernel is shared across the theme.

### Avatar nameplates

`ui/nameplates.rcss` controls the live-reloaded nameplate styling: group, display name, optional distinct username, grey divider, and light-blue friend names. The `prism-fade(color)` decorator feathers the backing to transparent at every edge using a cached mesh, without a blur pass. Friend membership refreshes while the friends window is closed, without fetching profile pictures.

Dock labels live in `ui/hud.rml` and `ui/hud.rcss`; their 120 ms slide respects reduced-motion settings and does not intercept input.

Nameplates fade smoothly with camera distance, from fully visible at 20 m to absent at 64 m. Tune `data-fade-start` and `data-fade-end` on `#nameplates` in `ui/hud.rml`; all visual styling remains in `ui/nameplates.rcss`. Right-click opens the avatar menu with View Profile and, for your own avatar, Hover Height. Options stack in full-width rows. Hold the right button while moving to an option, then release to activate it; an ordinary right-click leaves the menu open for a left-click selection. Escape, outside click, or the avatar leaving visibility dismisses it.

### Avatar profiles

`ui/profile.rml` and `ui/profile.rcss` define the resizable sidebar floater. Open it from a nameplate’s View Profile menu item or the selected friend’s Profile action. Profile, Picks, and First Life have bounded scroll areas. The existing AgentProfile worker retains full profile text, hidden-age state, groups, and pick summaries; pick details are requested on selection through GenericMessage / PickInfoReply. User-authored content is inserted as text, never RML. Message and teleport actions use the existing session operations; Add Friend remains disabled. Feed and profile editing are not included.

### Hover height

`ui/hover-height.rml` and `ui/hover-height.rcss` define the self-only floater. The slider and editable value share a -3.000 to +3.000 metre range with 0.001 precision. Valid edits preview immediately on the local avatar; the session coalesces AgentPreferences updates after 250 ms without edits and reapplies the value after region handoff. Invalid numeric input is rejected. Server failures appear in the floater.

Nameplates use the world depth buffer without writing depth. Their RCSS transform carries `--world-depth` in `translateZ`; keep this part when tweaking the centering transform. Opaque and alpha-tested scene geometry occlude text, divider, and backing per pixel; blended faces in front (hair, glass) dim them by their coverage, read from exact transparency's per-pixel lists (`ps_world` in `shaders/ui.hlsl`). Hover text works the same way. Ordinary HUD widgets remain overlays. Right-clicks check the same depth before opening the avatar menu.

Hover height is also saved in `user-prefs.json` under `accounts/<avatar UUID>/hover-height` and restored after successful login. `UserPrefs::GetForAccount` and `SaveForAccount` provide isolated, typed per-account preferences with the same atomic save behavior as global preferences. Missing or invalid hover heights fall back to the simulator value.
