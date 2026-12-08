# The JTST justification table

DigitalKhatt’s private `JTST` table specifies the order in which the shaper
tries glyph substitution (GSUB) and glyph positioning (GPOS) lookups to
stretch or shrink a line. Its original purpose was to support the two phases
described in the 2021 TUGboat article. Font lookups identify candidates
across the line, then the fitter distributes the required adjustment among them.
[TUGboat (2021), §3 and Listing 1](https://www.tug.org/TUGboat/tb42-3/tb132anane-variable.pdf#page=5)

## Writing a schedule

In a DigitalKhatt feature file, `table(just)` lists lookups by name. Write
`stretch` first and `shrink` second. Either may be empty. The optional
`aftergsub` list names GSUB lookups for final processing. This example uses
lookups from the Madina font.

```fea
table(just) {
  stretch {
    step {
      lookup expa.ligadecomp.prio1;
      lookup expa.kashida;
    }
    lookup expa.kashida;
    lookup expa.stretchspace;
  }
  shrink {
    lookup shr1.cursive;
    lookup expa.shrinkspace;
  }
  aftergsub { lookup markexpansion; }
};
```

A bare `lookup` forms one step. A `step` block groups one or more lookups from
the same table at one priority. Here, the ligature and kashida lookups
contribute candidates to one width allocation. If a gap remains,
the following `lookup expa.kashida;` runs again on the updated glyphs.
[Feature grammar](../../src/otlayout/FeaParser/parser.y#L1567)

### How a GSUB step gathers candidates

This rule from `expa.kashida` uses a regular expression over shaped
glyphs to select a medial–final join. The compiler encodes the `complex`
block in GSUB using the proposed complex contextual chaining format. JTST
holds the enclosing lookup’s index.
[Complex contextual chaining proposal](https://github.com/OpenType/opentype-layout/blob/master/proposals/complex_contextual.md)

```fea
complex {
  [/init/] /\.medi/ * @mediexpaleft lookup expa.kashida.left.1
                      @finaexpa3    lookup expa.kashida.right.0.5 ^;
};
```

After an initial glyph, `/\.medi/ *` matches zero or more medial forms.
Each `lookup` acts on the preceding glyph, and `^` resumes the search after
the final glyph. The nested `sub callback … expfactors …` rules use private
GSUB SingleSubst format 10 to record each glyph’s position, proposed
replacement and extension limits (`minLeft maxLeft minRight maxRight`).
Here the medial glyph can extend by up to 1 on its left and the final glyph
by up to 0.5 on its right. [Format 10 writer](../../src/otlayout/Layout/Subtable.cpp#L676)

## How the shaper fits a line

In the bundled HarfBuzz 15.2.0-based fork, `hb_shape_justify` uses JTST for
horizontal OpenType runs with at least one scheduled step. After ordinary
substitution, it sets aside the GPOS lookups named in either step list,
positions the line with the remaining lookups and sums the horizontal advances.
A width inside the requested interval needs no adjustment. Below the interval,
the shaper stretches toward the lower bound. Above it, the shaper shrinks toward
the upper bound.

A **GSUB step** runs its lookups in order across the whole glyph buffer.
For each width trial, the fitter measures a copy of the line with `aftergsub`
and the positioning lookups reached so far. Changing one glyph can affect
a neighbour’s advance.

- **Ordinary substitutions** can run on their own. A rule such as
  `sub heh.init by heh.init.expa;` replaces every match immediately. The fitter
  makes one all-or-nothing decision for the step’s immediate edits and
  accepts an exact fit. If the rule widens two words and only one replacement
  would fit, it rolls back both and discards that step’s candidates.
  [Test lookup and schedule](../../tests/otlayout/jtst-width.fea)
- If a gap remains, the fitter checks every **recorded candidate** in order,
  even if an early one fills the gap. It accepts each glyph or linked sequence
  whose required change fits, then applies the same fraction of each accepted
  candidate’s optional stretch or shrink. At half stretch, the rule above
  adds 0.5 on the medial glyph’s left and 0.25 on the final glyph’s right.
  [TUGboat, Algorithm 2](https://www.tug.org/TUGboat/tb42-3/tb132anane-variable.pdf#page=6)

A **GPOS step** appends its lookups to the positioning plan and repositions
the line from its default advances. Ordinary positioning runs first, followed
by the GPOS steps reached so far. Each listed occurrence runs once per pass.

Fitting stops when a completed step reaches or crosses the target, or when
the steps run out. A fractional adjustment can finish within one advance
unit of the target. If the last executed step was GSUB, the shaper runs
`aftergsub` in order before final positioning. The Madina font uses it to
adapt marks to changed letterforms.

DigitalKhatt’s feature-based justifier tries character variants one word at
a time, reshaping each word in context and measuring the change in line width.
[Word-by-word feature trials](feature-based.md#how-the-line-accepts-a-change)

## Binary format

The compiler resolves lookup names to indices for the live font and for
CFF2 fonts exported with `digitalkhatt_generate_opentype --extended`.
JTST 1.0 uses big-endian integers. Fields are listed in storage order, and
each `Offset16` is an unsigned 16-bit byte offset. OpenType `JSTF` and Apple
AAT `just` have their own formats.
[OpenType JSTF](https://learn.microsoft.com/en-us/typography/opentype/spec/jstf) · [AAT just](https://developer.apple.com/fonts/TrueType-Reference-Manual/RM06/Chap6just.html)

### JTST header

| Type | Name | Description |
| --- | --- | --- |
| `uint16` | `majorVersion` | Major version, set to 1. |
| `uint16` | `minorVersion` | Minor version, set to 0. |
| `Offset16` | `stretchStepsOffset` | Offset from the start of JTST to the stretch `StepList`. |
| `Offset16` | `shrinkStepsOffset` | Offset from the start of JTST to the shrink `StepList`. |
| `Offset16` | `afterGsubOffset` | Offset from the start of JTST to the final `LookupList` of GSUB indices. |

The header is 10 bytes. A zero header offset means the corresponding list is
absent. The DigitalKhatt writer emits a zero count for an empty list.

### StepList

| Type | Name | Description |
| --- | --- | --- |
| `uint16` | `stepCount` | Number of steps. |
| `Offset16` | `stepOffsets[stepCount]` | Offsets to `Step` records from the start of this `StepList`, in execution order. |

### Step

| Type | Name | Description |
| --- | --- | --- |
| `uint32` | `flags` | Bit 0 selects GSUB (1) or GPOS (0). Set bits 1–31 to zero when writing. |
| `LookupList` | `lookupList` | Inline list of lookup indices in the table selected by `flags`. |

### LookupList

| Type | Name | Description |
| --- | --- | --- |
| `uint16` | `lookupCount` | Number of lookup indices. |
| `uint16` | `lookupIndices[lookupCount]` | Zero-based indices in the selected GSUB or GPOS LookupList, in execution order. An index may appear more than once. |

The reader checks the major version, offsets and counted arrays. The shaper
skips unavailable lookup indices. [Table writer](../../src/otlayout/Layout/OtLayout.cpp#L3413) · [HarfBuzz table reader](https://github.com/DigitalKhatt/harfbuzz/blob/c9f78b9cfb1934df60ce6dc17a0fc67c28a1afb9/src/hb-ot-layout-jtst-table.hh)

### Example header

The published CFF2 font starts its JTST table with
`0001 0000 000A 00AC 00F4` in hex. Byte 10 starts the 16 stretch steps,
byte 172 starts the seven shrink steps, and byte 244 starts a one-entry
list containing GSUB lookup 90. To inspect the bytes, run
`ttx -t JTST -o - digitalkhatt-cff2.otf`. [Example font](https://github.com/DigitalKhatt/visualmetafont/blob/1d1f5ca9cb1b39735b0bc64af76c49d13dfe22c9/examples/testvarfont/digitalkhatt-cff2.otf)
