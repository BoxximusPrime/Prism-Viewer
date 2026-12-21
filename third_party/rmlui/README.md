# RmlUi Win32 platform backend

These files are copied from the MIT-licensed RmlUi 6.3 revision `ba95ffe8bfb6370efb2cdcca927eaad4710c5413`. The [license](../licenses/RmlUi-MIT.txt) applies. Prism uses this backend for Win32 input, IME, and clipboard integration; its renderer is separate.

Original SHA-256 values:

```text
b9260f65a4bc606a2c8f0763b6bb04c9553341e802d415290fbd97aac3540140  RmlUi_Platform_Win32.cpp
adb0be92daa559ff852aae9a47806b4426992617df5eff9773d2d18661d9de60  RmlUi_Platform_Win32.h
16b807d985a379c1f4b695132478a99f4682057b8e3606b446037ad20c37b9df  RmlUi_Include_Windows.h
```

Local changes check UTF conversion results and lengths, use bounded movable clipboard memory with checked allocation/locking and termination, bound IME composition reads, and avoid redefining Windows macros. The source remains identifiable against the pinned upstream files.

# Changes to RmlUi itself

`layout-reuse.patch` is applied to the fetched RmlUi source when CMake configures (`prism_apply_patch` in `CMakeLists.txt`; the copy it leaves in the source folder, `.prism-patch`, is the one applied, so a changed patch replaces the old one). To change the patch, edit the files under `build/release/_deps/rmlui-src`, then write `git diff` from that folder over the patch file. When `GIT_TAG` changes, delete `build/<preset>/_deps/rmlui-*` and remake the patch against the new source.

## Layout reuse

Stock RmlUi 6.3 formats a whole document whenever anything in it is dirty. Prism's windows all live in one document (`ui/hud.rml`), so a clock's new text laid out every row of every open window (`doc/performance/2026-11-10-rendering-review.md`, "UI layout").

With the patch, an absolutely positioned element (every `prism-window`, nameplate and menu) is not formatted again while nothing inside it has changed and its containing block has kept its size:

- `Element::DirtyLayout` clears a flag on the element and on every element that holds it. `Element::OnPropertyChange` now calls it even when the document is already dirty, since each element has to mark its own ancestors.
- `ContainerBox::ClosePositionedElements`, where absolutely positioned elements are formatted, skips one whose flag is set and whose containing block has the size it was last formatted against, and sets the flag after formatting one. The element's position is set either way.
- `FormattingContext::FormatIndependent` clears the flag of whatever it formats, so anything else that formats the element (a measuring pass, `ElementUtilities::FormatElement`) ends the reuse.

The containing block's size is the only thing outside an absolutely positioned element that its formatting reads; inherited properties, `dp` and `vw`/`vh` lengths and media queries reach it as property changes, which dirty the layout. An element skipped this way gets no `OnLayout` call, since its layout did not change.

`Rml::Element::SetLayoutReuse(false)` formats everything again as stock RmlUi does, and `GetLayoutReuseCounts` counts elements formatted and skipped. In the viewer: agent control's `dev_run layout_reuse` flips it, and `metrics` reports `ui.layout_reuse`, `ui.layouts_formatted` and `ui.layouts_reused`.

Not covered: an element in normal flow (a row of a list) is still formatted whenever the positioned element holding it is.
