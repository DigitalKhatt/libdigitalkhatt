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

Madina’s JTST stretch schedule refers to the GSUB lookup `expa.kashida` by
index. The lookup uses `IgnoreMarks`. The [15 rules][madina-kashida-rules]
in its `complex` block follow the same order as the earlier `table(sub)`
pass. The excerpt shows two of them. The first selects a medial–final
join. The second selects the last eligible medial–medial join in its match
and requires a later final glyph to confirm it.

[madina-kashida-rules]: https://github.com/DigitalKhatt/madinafont/blob/a4c02c9cc47ed4232099095aa37719ad5816ce2b/features.fea#L3228-L3253

```fea
sub complex {
  [/init/] /\.medi/ * @mediexpaleft lookup expa.kashida.left.1
                      @finaexpa3    lookup expa.kashida.right.0.5 ^;
  [/init/] /\.medi/ * @mediexpaleft lookup expa.kashida.left.1
                      @mediexparight6 lookup expa.kashida.right.1
                      /\.medi/ * /[.]fina/ ^;
};
```

After an initial glyph, `/\.medi/ *` consumes zero or more medial forms.
Each `lookup` targets the preceding eligible glyph, so a mark may intervene
between the two targets. Both rules place `^` on the final glyph so the next
search starts at the first eligible glyph after the matched subword. In the
medial–final rule, the last lookup already targets the final. Without `^`,
the medial–medial rule would resume just after the glyph matched by
`@mediexparight6`, inside the same subword.

By default, the compiler emits one tagged deterministic finite automaton
(TDFA) with registers for the block. DigitalKhatt stores it as
`ComplexChainLookup2` (private GSUB type 21, format 2).
From each start, the longest match wins. If several rules reach
the same endpoint, the earliest in source order wins. The matcher saves the
target positions and runs the winning calls in order after the match is
known. For example, on `behshape.init sad.medi meem.medi dal.fina`, both
rules reach `dal.fina`. The medial–final rule wins and calls `expa.kashida.left.1`
on `meem.medi`, then `expa.kashida.right.0.5` on `dal.fina`.
[Register compiler](../../src/otlayout/FeaParser/ComplexChainTDFA.cpp#L169) · [HarfBuzz matcher](https://github.com/DigitalKhatt/harfbuzz/blob/3757aec460371c8f3afb610cbb4101bf78be8f20/src/hb-ot-layout-complex-registers.cc#L114) · [TDFA background](https://en.wikipedia.org/wiki/Tagged_Deterministic_Finite_Automaton)

Each covered `sub callback` uses private GSUB `SingleSubst` format 10.
The JTST collector appends the glyph’s buffer position, source glyph and
cluster, proposed substitute, and four tatweel limits
(`minLeft maxLeft minRight maxRight`). In feature-file units, the first
target allows up to 1 on its left. The second allows up to 0.5 on its right
in the medial–final rule, or 1 in the medial–medial rule. These callbacks
have no grouping markers, so the fitter considers the two records separately.
Madina’s `expa.*` font callback returns false after collection, leaving the
fitter to apply the accepted changes.
[Format 10 writer](../../src/otlayout/Layout/Subtable.cpp#L676) · [Format 10 callback](https://github.com/DigitalKhatt/harfbuzz/blob/3757aec460371c8f3afb610cbb4101bf78be8f20/src/OT/Layout/GSUB/SingleSubstFormat10.hh#L78) · [JTST collector](https://github.com/DigitalKhatt/harfbuzz/blob/3757aec460371c8f3afb610cbb4101bf78be8f20/src/hb-ot-shape-justify.cc#L68)

With `--complex-format 1`, the compiler can encode this same Madina block in
the original OpenType draft using chain actions and restarts. It reports a
compile-time error for blocks it cannot encode in that format. With `--complex-format 3`, a multi-pass TDFA records the transitions and traces the winning lookup calls backwards, then executes them in source order. All three formats expose the same GSUB lookup to the JTST step.
[Format 1 compiler](../../src/otlayout/FeaParser/ComplexChainDraft.cpp#L388) · [OpenType draft](https://github.com/OpenType/opentype-layout/blob/68cd7a85ab4831bae2a2d36bc6389cb1a30eb729/proposals/complex_contextual.md#chainaction)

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
  candidate’s optional stretch or shrink. At half stretch, the medial–final rule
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

## Madina justification examples

The two words below were each shaped as a one-word line with the live Madina
font and its full `table(just)` schedule. The natural width is the sum of the
positioned glyph advances, in font units (1,000 per em). The stretch target
adds 732 units to each word, about half its natural width. The shrink target
removes 120 units. `hb_shape_justify` reached all four targets. Each row
uses one scale. Teal marks the letters whose advances changed.

![Natural, stretched and shrunk forms of نَعْبُدُ and يَسْمَعُ at the same scale.](jtst-word-widths.svg)

- **نَعْبُدُ** stretches from **1,448** to **2,180** units. Across four
  `expa.kashida` steps, the medial–final rule lengthens the beh–dal join.
  The beh takes the `behshape.medi.expa` form and gains 488 units in total.
  The dal gains 244.
  To shrink the word to **1,328**, `expa.shrink` takes 40 units each from
  the initial noon, medial ain and medial beh.
- **يَسْمَعُ** stretches from **1,577** to **2,309** units in three
  `expa.kashida` steps. The medial–medial rule adds 366 units on the left
  of seen and 366 on the right of meem. To shrink the word to **1,457**,
  `expa.shrink` reduces both advances by 60.

On the complete line **ٱلْحَمْدُ لِلَّهِ رَبِّ ٱلْعَٰلَمِينَ ۝٢**, a **2,600-unit**
stretch takes the width from **7,393** to **9,993**. Three words absorb the
increase. **ٱلْحَمْدُ** gains 917 units, **رَبِّ** gains 258 and **ٱلْعَٰلَمِينَ**
gains 1,425. The first word uses the decomposed lam–hah forms, and the
fourth takes a wider final noon. All four spaces keep their 100-unit
advances. Both renderings share the same scale and right edge.

![The Madina line at 7,393 and 9,993 units, with the changed letters highlighted in three words.](jtst-line-widths.svg)

## Binary format

The compiler resolves lookup names to indices for the live font and for
CFF2 fonts exported with `digitalkhatt_generate_opentype --extended`.

Extended GSUB SingleSubst format 11 and AlternateSubst format 10 carry
signed 16.16 adjustments keyed by MetaPost parameter number. The DigitalKhatt
shaper resolves each number through the font's axis registry. For example,
the horizontal scale uses parameter 100 even when it is the only exported
variation axis.

By default the two join adjustments use normalized coordinates only when
`leftTatweel` and `rightTatweel` occupy the first two variation slots in
that order. Otherwise the shaper uses design units for both joins. All
additional parameters always use design units. Regenerate older extended
exports that used normalized joins without these axes, or set
`useNormAxisValues` to match the writer when reading those files.

JTST 1.0 uses big-endian integers. Fields are listed in storage order, and
each `Offset16` is an unsigned 16-bit byte offset.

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
