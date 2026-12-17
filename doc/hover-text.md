# Floating text (llSetText)

Text a script sets on a prim with `llSetText` is drawn over that prim, in the prim's text colour and alpha. It follows world prims, prims worn by avatars (titlers) and HUD prims.

## Path

- `world_protocol.cpp` reads the text and colour from full (`Text`, `TextColor`) and compressed (flag `0x04`) object updates, cached blocks included. The wire inverts the colour's alpha; `FullObject::text_color` holds it restored. An update without text clears it. The text is session-only: replays do not record it.
- The world worker (`world_worker.cpp`) keeps every prim's text and republishes the whole set (`WorldWorker::hover_texts`) whenever any of it changes. Avatars never carry text.
- Each frame `WorldScene::place_hover_texts` stands each text on its prim as drawn: world prims by their own instance, worn prims by the avatar component that draws them, HUD prims in HUD coordinates. Text on a prim that is not drawn yet (its mesh still loading) is not shown.
- `Ui::set_hover_texts` projects the anchors and keeps one RmlUi element per text in `#hover-texts` (`ui/hud.rml`), styled by `ui/hover-text.rcss`.

## Behaviour kept from the reference viewer

From `E:\BoxxyViewer\indra\newview\llhudtext.cpp` and `llviewerobject.cpp`:

- The anchor is 0.6 of the prim's height above its centre, along world up (HUD up for HUDs), then moved toward the camera by the prim's radius so the prim does not hide its own text.
- The text block is centred over the anchor with its bottom line just above it. CR and LF both break lines, and empty lines are dropped. Long lines wrap at word boundaries at the reference's 1000 px width.
- World text is depth-tested against the scene, fades out between 8 m and 12 m from the camera, and is not drawn past 64 m (`PrimTextMaxDrawDistance`) or the draw distance. Farther text is drawn first. HUD text is never faded or occluded, and draws over world text.
- One-pixel black drop shadow, scaled with the alpha of the text.
- The font is the reference viewer's SansSerif at 10 pt: Source Sans 3, falling back to DejaVu Sans and then the same installed Windows fonts (the `PrismContent` family).

The distances are attributes of `#hover-texts` in `ui/hud.rml` (`data-fade-start`, `data-fade-end`, `data-max-distance`).

## Resolution independence

The reference viewer drew the text at a fixed pixel size, so a larger window or a higher resolution showed smaller text over the same prims, and HUD text drifted against HUD artwork that scales with the window. Here every size and offset is in `vh`, a fraction of the window's height, chosen to match the reference at 1080 lines: 1.235vh text (13.3 px), 1.667vh lines (18 px), 0.62vh below the bottom line, 92.6vh wrap width (1000 px). The text therefore covers the same part of the view at any resolution or DPI. HUD text also scales with the HUD zoom, as the reference's resolution-independent HUD text option did. The drop shadow is one pixel per 1080 lines, rounded, because RmlUi font effects take only whole pixels.

## Known differences

- Emoji come from Segoe UI Emoji, not Twemoji: RmlUi's FreeType backend cannot draw Twemoji's SVG glyphs (see `ui/fonts/README.txt`).
- Prism's UI loads Segoe UI Emoji as the first fallback font, ahead of DejaVu Sans. The reference used its emoji font first only for emoji at U+1F000 and above, and DejaVu first for everything else. So symbols DejaVu has that Segoe UI Emoji also has, such as ✿ ☀ ☁ ⚠ ⚡ ☮ ✌, are drawn as colour emoji here where the reference drew them in DejaVu, in the text's colour. Symbols only DejaVu has (★ ☆ ♡ ➤ ✦ ♛) and those Source Sans 3 has (♥ ☺ ♪ ✓) match. RmlUi picks fallback fonts in load order for every character, so matching this needs a per-character choice the font engine does not offer as is.
- There is no setting yet to hide floating text or to scale it.
- The 256 nearest texts are shown; the reference had no limit.
