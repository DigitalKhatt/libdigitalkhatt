# Legacy feature-based line justification

These engines require `-DDIGITALKHATT_ENABLE_LEGACY_JUSTIFIERS=ON` when
configuring the engine. The default build omits `FeatureJustifier.cpp`.
New projects can select [declarative policies](../declpolicy/README.md).

DigitalKhatt’s feature-based justifier uses regular expressions to find letters
and joins that can expand. A policy chooses which matches to try and in what
order. The justifier asks HarfBuzz to apply OpenType character variants
(`cv01`, `cv02`, and others) at the selected text positions. The font supplies
the alternate glyphs, and the justifier measures each trial before accepting it.

The Mushaf CLI selects a policy with `--justifier`. The `madina` and `indopak`
policies choose one candidate per eligible word and try up to two levels.
`indopak` skips the first word and the word preceding an accepted stretch.
The `experimental` and `experimental2` policies make successive passes for
different kinds of joins and final letters. All four use the same feature
assignment and width measurement code. [Policy selection](../../src/justify/FeatureJustifier.cpp#L838)

## How a regular expression selects a join

The engine splits the line at spaces, then splits each word into joining
subwords at letters such as alef, dal and waw that end a join. PCRE2 matches
each subword in logical text order using only its Arabic base letters. An
index map takes each capture back to its UTF-16 offset in the original line,
preserving vowel marks and combining grapheme joiners for shaping.
[Text and index mapping](../../src/justify/JustificationShaping.cpp#L56)

For example, the first pass of the `experimental` policy looks for an
interior beh-type join to lengthen with a kashida.

```regex
^.+(?<k1>[بتثنيسشصض][بتثنيم]).+$
```

`k1` captures two adjacent base letters. The pattern requires a base on
either side, and its greedy prefix selects the last eligible pair in the
subword. In **يَسْتَبِينُ**, the matcher sees **يستبين** and captures **بي**.
The beh and yeh are at zero-based offsets 6 and 8 in the marked word, with a kasra
between them. The `experimental2` policy uses a non-greedy prefix (`.+?`) in
its first beh pass to select the first eligible pair. A single-letter pass
uses a different capture, for example `^.*(?<alt>[بتثكن])$` for the first
group of subword-final alternates.
[Pair patterns](../../src/justify/FeatureJustifier.cpp#L261) · [Final-letter matcher](../../src/justify/FeatureJustifier.cpp#L210)

The `experimental` policy starts with two passes over beh-type joins and two
over the first final-letter group. It then tries final ascender joins, other joins, a second
final-letter group and kaf alternates. Each pass visits words from first to
last and matching subwords from last to first. Once a word has an accepted
beh-type join, later beh passes can extend it further and the main ascender
and other-join passes skip that word. The last two passes try a second join,
first in another subword, then at another site. [Pass order](../../src/justify/FeatureJustifier.cpp#L794) · [Site selection](../../src/justify/FeatureJustifier.cpp#L523)

## How the font selects a glyph

Madina’s justification profile calls `glyphalternates` to build GSUB alternate
substitution lookups (type 3). The builder combines named form mappings with
the left and right tatweel ranges in `expandableGlyphs`. For a glyph with a
positive right limit, `cv02` lists extensions in half-unit steps from 0.5
through `min(maxRight, 6)`. [Madina feature declaration](https://github.com/DigitalKhatt/madinafont/blob/3608c43da2bef6984c41fad43f5fcda6af5e8ef9/features.fea#L2585) · [Alternate list builder](https://github.com/DigitalKhatt/madinafont/blob/3608c43da2bef6984c41fad43f5fcda6af5e8ef9/madina.cpp#L2220)

Each covered input glyph has its own ordered `AlternateSet`. HarfBuzz uses
the feature value as a **one-based index** into that list. An uncovered glyph
or an out-of-range index gives no substitution. For example, `cv01=1` on
`behshape.fina` selects `behshape.fina.expa` at its default width. Value 2
selects that form with one unit of left extension.
[OpenType alternate substitution](https://learn.microsoft.com/en-us/typography/opentype/spec/gsub#lookup-type-3-subtable-alternate-substitution)

| Feature | What the justifier requests at a selected site |
| --- | --- |
| `cv01` | Increase the level on a selected final letter up to 12, or on the first letter of a kashida pair up to 6. Madina uses this for left extension. |
| `cv02` | Select right extension on the second letter. Its value is twice the first letter’s level, or the same level when the second letter ends the subword and belongs to the final ascender class. |
| `cv10=1` | Prepare a beh-family first letter for expansion. Madina maps `behshape.medi` to `behshape.medi.expa` before applying `cv01`. |
| `cv03=1` | Request the kaf alternate on the kaf and its following letter so the font can change either contextual form. |
| `cv11`–`cv19` | Set the applicable tag to 1 on both letters. For example, `cv11=1` opens the heh–final-meem pair. The justifier requests `cv19` for initial lam–dal. The Madina font defines the form changes through `cv18`. |

DigitalKhatt’s native AlternateSubst format 10 stores a replacement glyph and
its parameter adjustments in each entry. A standard justification-profile
export resolves those entries to concrete glyph IDs in GSUB AlternateSubst
format 1. The same feature values select the corresponding entries.
[Feature assignments](../../src/justify/FeatureJustifier.cpp#L283) · [Madina’s form mappings](https://github.com/DigitalKhatt/madinafont/blob/3608c43da2bef6984c41fad43f5fcda6af5e8ef9/madina.cpp#L2073) · [Alternate table conversion](../../src/otlayout/Layout/Subtable.cpp#L1428)

For **يَسْتَبِينُ**, the first level sets `cv10=1` and `cv01=1` on beh,
and `cv02=2` on yeh. The yeh has already shaped to `behshape.medi.beforenoon`,
so HarfBuzz uses that glyph’s right-extension list. The beh extends left and
the yeh extends right by one tatweel unit each. Level 2 requests `cv01=2`
and `cv02=4`. The justifier passes each feature to HarfBuzz on the single
character range `[i, i+1)`. This command reproduces level 1 with a Madina
font exported using `--profile justification`.

```sh
hb-shape --shapers=ot --cluster-level=1 --language=ar \
  --features='cv10[6:7]=1,cv01[6:7]=1,cv02[8:9]=2' madina.otf 'يَسْتَبِينُ'
```

![Madina shapes of يَسْتَبِينُ with the selected beh and yeh highlighted. The natural word advances 2,182 units, level 1 advances 2,427, and level 2 advances 2,673.](beh-yeh-expansion.svg)

## How the line accepts a change

On a short line, the justifier first allows each space to grow toward 250 font
units. If a gap remains, it tries the selected policy’s glyph adjustments.
For each trial it reshapes the word with neighbouring context, including up
to two base letters from each adjacent word. The change in summed horizontal
advances includes any change to cursive positioning or kerning across a space.
[Space allowance and measurement window](../../src/justify/FeatureJustifier.cpp#L850)

A nonzero width change is accepted when the resulting line width is
**strictly below** the target. A zero change keeps the previous choices.
A trial that reaches or exceeds the target stops the glyph passes. With the
`experimental` policy and a target of 2,550 units, the one-word example
stops at level 1 (2,427 units) because level 2 would reach 2,673.
On a line with spaces, the final shaping pass distributes
the remaining width among them. For an overlong line, the Standard shrink
policy measures successive prefixes of `sk01` through `sk20`.
[Trial width decision](../../src/justify/JustificationShaping.cpp#L470) · [Final spacing](../../src/justify/JustificationShaping.cpp#L664)
