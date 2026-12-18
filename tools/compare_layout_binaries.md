# Compare final binary layouts

Use `compare_layout_binaries.py` to review solver, feature, font, and justification
changes from two **DKLY v4 Whole glyphs** exports. No font, Qt, server, or Python
packages are needed to compare saved exports. Outlines are read directly;
interpolated v3 layouts are not accepted.

```sh
python3 tools/compare_layout_binaries.py \
  --before before.bin --after after.bin \
  --before-repeat before-repeat.bin --after-repeat after-repeat.bin \
  --output-dir output/pdf/layout-comparison
```

Each repeat must be an independent export of the same version and settings.
Binary bytes and text sidecar bytes must match exactly within each version.
`--skip-repeatability-check` explicitly permits comparing two existing files
without repeats; the viewer identifies that comparison as unverified.

## Generate inputs

In the GUI, use **Generate Layout Info**, choosing **Whole glyphs** or **Both**.
Keep copies of `<font>Layout.variants.bin` and its adjacent `.bin.json` sidecar
before and after a change. The sidecar supplies source text, glyph names, and
line baselines. Rename it with the binary: `before.bin` needs `before.bin.json`.
Existing v4 exports without sidecars are supported, with review cases grouped
by line rather than word. `--line-spacing` sets their assumed baseline spacing.

The native CLI uses the same Qt-free v4 writer as the GUI:

```sh
build/tools/digitalkhatt_generate_mushaf \
  --config settings.json -o output/pdf/mushaf.pdf \
  --layout-binary output/pdf/mushaf.bin
```

This writes the PDF, final binary, and `mushaf.bin.json`. Use `--no-pdf --no-report`
for a lighter independent repeat. Binary export is optional and must start at
page 1. It preserves the GUI's float32 outlines and fixed16.16 line metrics.

## Review

The self-contained `comparison.html` includes before/after cubic curves, search,
image/grid controls, movement sorting, and click-to-enlarge details. It preserves
every exact difference in final ink.

With text sidecars, **Word aligned** places the first visible base of each word
at the origin and removes the line scale on each axis. A word with no advancing
base uses its first visible glyph. Choose **Absolute** to restore the original
page positions and scaling. The enlarged view and its glyph table follow this
choice. The same transform applies to nearby ink so its relationship to the
word stays intact.

**Min. internal** filters on the largest change in a glyph's position relative
to that origin, in unscaled font units. Matching uses the source cluster,
glyph name and occurrence within the cluster. Added and removed glyphs appear
in the table without a numeric displacement. **Min. absolute** uses the largest
page displacement. Both minimums are inclusive and apply together in either
view. Set the internal minimum to 1 FU to omit words that only shifted or
scaled. Select **All exact differences** to reset both minimums to zero,
including changes to outlines with no movement.

**Base spacing** filters on the signed change in horizontal distance between
adjacent right-to-left base origins, measured in unscaled font units. A
positive value means added space and a negative value means reduced space.
A word with both appears in each filter and under **Both directions**.
The comparison skips zero-advance marks and requires both bases to match
in source cluster, glyph name, occurrence and outline. **No measured change**
includes pairs that cannot be compared because a base changed shape.
This measures horizontal spacing independently of line scaling and whole-word
movement. Use the clearance check for distances between ink contours.

Choose **Largest added spacing** or **Largest reduced spacing** under **Sort**
to rank words by the largest single increase or decrease in each word. The
matching spacing filter is selected automatically. Select **Both directions**
to restrict the ranking to mixed words. A word with changes of +15 and −140 FU
ranks at 15 FU for added spacing and 140 FU for reduced spacing. The pair
responsible appears first, and ties stay in page order.

Without text sidecars, the viewer compares absolute line positions and
starts with the 30-unit movement filter. The solver comparison also keeps
its existing absolute view.

Select **One word per glyph combination** to review the first example
of each combination in the current sort order. Filtering and sorting run
before grouping, and pagination runs afterwards. Each label shows the number
of matching words. One word can illustrate multiple combinations. Clear
the checkbox to return to every match.

The viewer infers combinations from relative positions. It groups
zero-advance marks with the preceding body and compares adjacent bodies
in unscaled font units. It groups a mark moving on its own with its base.
Whole-word movement and scaling have a separate group. Changes to the
glyph sequence show both sequences. This identifies affected ink without
requiring a record of the applied lookups.

Comparison ignores variant IDs and contour/glyph enumeration order when final
positioned curves and colors are identical. It matches cases by source page,
line and word when sidecars exist, and supports changed glyph sequences. Cubic
control-point differences are exact numeric differences, not a pixel comparison
or a proof that two differently parameterized curves bound different ink.

`changes.csv` retains absolute movements. With word labels, `spacing.csv`
lists the changed base pairs, their source clusters, the two distances
and the signed difference in font units. In `changes.json`, each word's
`alignment` records the origins, scales, internal changes, maximum internal
movement and signed changes for each comparable base pair in `spacing`.
`changes.json` and `summary.json` preserve movements, change
types, source hashes, and repeatability evidence. The tool reads one page's
positioned outlines at a time; the HTML includes only changed cases and context.
Context covers the word's full before/after extent, plus 400 font units on each
side and one adjacent line above and below. The HTML shares repeated glyph data
between cases to keep full-corpus comparisons smaller.

`--no-viewer` writes only `summary.json` and `changes.csv`. It skips the
neighbouring context, `changes.json` and `comparison.html`, for automated
checks that only need the counts and movements.

The binary contains final placements and ink, not XPBD residuals or original
HarfBuzz positions. Use the existing placement/violation exports for explaining
solver constraints. Surah headings use a separate font, absent from v4 outlines,
so this comparison covers body lines and basmalas rather than heading outlines.
