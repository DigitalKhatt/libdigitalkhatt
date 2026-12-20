# Line justification

The application chooses the line breaks and the target width. In Arabic, a short
line can gain width from a wider letterform, a longer cursive join (kashida), or
more space between words. A long line can use more compact forms or tighter
positioning. For example, a font can give a kashida priority over widening a
space. [Illustrated examples in TUGboat](https://www.tug.org/TUGboat/tb42-3/tb132anane-variable.pdf)

| Method | Mushaf CLI `--justifier` values | How the engine chooses adjustments |
| --- | --- | --- |
| [JTST](JTST.md) | `harfbuzz` | DigitalKhatt’s HarfBuzz fork follows the font’s ordered stretch or shrink steps. |
| [Declarative policy](../declpolicy/README.md) | `decl-policy` | The engine matches joining contexts and applies the actions and priorities in the font’s `table(justdfa)` policy. |
| Natural width | `none` | Ordinary shaping gives the natural line width. |

[Legacy feature-based justification](feature-based.md) is optional. Build with
`-DDIGITALKHATT_ENABLE_LEGACY_JUSTIFIERS=ON` to add `madina`, `indopak`,
`experimental` and `experimental2` to the CLI and VisualMetaFont.
