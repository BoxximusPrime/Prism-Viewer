Content font assets copied unchanged from E:/BoxxyViewer/indra/newview.
Source Sans 3 comes from boxxy_fonts; DejaVu Sans comes from fonts.
Licenses are included alongside the fonts.

PrismContent uses Source Sans 3 for profile, DM, and notification text.
DejaVu Sans and installed Windows language/symbol fonts provide fallbacks.
System fonts are loaded from Windows and are not redistributed.

The legacy viewer uses TwemojiSVG with an SVG renderer. RmlUi's current
FreeType backend does not include that renderer; Segoe UI Emoji is used
instead. Complex shaping and emoji sequences are not guaranteed to match
the legacy viewer exactly.

Floating text over prims (llSetText) uses PrismContent too, as the legacy
viewer drew it in its SansSerif font (Source Sans 3 with the same fallbacks).
