# Whole-glyph layout export

Use **Generate Layout Info** in VisualMetaFont to write `<font>Layout.variants.bin`
(DKLY v4) in the font project's `output/` directory. The accompanying
`<font>Layout.variants.bin.json` contains source text, glyph names and line
baselines. The native CLI's `--layout-binary PATH` writes the same binary format
and a `PATH.json` sidecar. [Layout comparison guide](compare_layout_binaries.md)

The shared writer obtains each body placement's parameterized `GlyphVis`
through `OtLayout::getGlyph` and writes its MetaPost contours as float32. The
glyph code and complete parameter vector identify each outline variant.

To update Tarteel, copy the exported binary to both app assets under the
existing `oldmadinaLayout.bin` filenames, then rebuild and install the app.
Surah headings use ID zero and the app's separate heading font. Body
placements use nonzero IDs, including basmalas.

## DKLY v4 format

Numbers are big-endian. Outline coordinates are finite IEEE-754 float32.

| Field | Encoding |
| --- | --- |
| Magic and version | u32 `0x444B4C59` (`DKLY`), u16 `4` |
| Page geometry | u32 page width, u32 minimum line spacing |
| Variant count | u16, IDs assigned consecutively from 1 |
| Each variant | u16 original glyph code, u8 contour count |
| Each contour | float32 x/y start, u8 cubic count |
| Each cubic | Six float32 coordinates for two controls and the endpoint |
| Page count | u16 |
| Each page | u8 line count |
| Each line | u8 placement count, placements, then line metadata |
| Each placement | u16 variant ID, u8 cluster, u8 optional-field mask |
| Optional fields | Mask bit 0 for i16 advance, bit 1 for i16 x offset, bit 2 for i16 y offset, bit 3 for u8 Tajweed color, in that order |
| Line metadata | u8 type, i16 x, i32 fixed16.16 x scale, i32 fixed16.16 font size, u16 UTF-16 text length |
| Surah heading (type 1) | Additional u8 surah index |

Mask bits 4–7 are reserved and must be zero. Each line's x position is an
inward offset from the right page edge and includes the right margin. Spacing
glyphs may have empty outlines. The format stores the cubic contours without
a separate close verb.
