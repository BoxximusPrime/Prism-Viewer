# Canonical avatar data

These unmodified compatibility data files come from Linden Lab's official [Second Life viewer repository](https://github.com/secondlife/viewer/tree/bb143726c780303e8302bfd7699d3d2d95935c39/indra/newview/character), commit `bb143726c780303e8302bfd7699d3d2d95935c39`.

The upstream distribution supplies source under LGPL version 2.1 unless otherwise specified. Its original [source notice](LICENSE-source.txt) and [license text](LICENSE) are included. The [manifest](manifest.json) records every original file's source URL, size and SHA-256. No files in that manifest have been modified.

The XML and LLM files provide the canonical skeleton, visual parameters, attachment definitions, system-avatar mesh LODs and morph data needed for content compatibility. They contain no user account or captured avatar data. They remain separate data files; Prism implements its own parsing, shape evaluation, animation, binding, scheduling and rendering. No upstream viewer implementation modules are included here.

The skeleton has 133 bones and 26 collision volumes. The appearance definition has 253 distinct transmitted visual parameters (groups 0 and 3) and 55 attachment points. These are content counts, not fixed engine limits. Built-in procedural motions and animation assets are separate work; this directory does not contain a complete avatar evaluator.

The TGA files are the static colour, mask and bump images that `avatar_lad.xml`'s layer sets name (`tga_file`), read by the texture compositor (`src/texture_compositor.h`) to composite the own avatar's worn layers locally. They are the same upstream character files, under the same licence, but were copied from a local checkout of a viewer fork rather than fetched at the commit above, so their manifest entries carry a note and their hashes have not been compared with upstream. `head_wrinkles_highlights_alpha.tga`, which the definition names, is not among the reference files and is absent here too: its layer draws nothing, as in the reference viewer.
