#include "SaveCollision.h"

#include <stdexcept>

#include "GlyphVis.h"
#include "OtLayout.h"
#include "digitalkhatt/layout/ClassMap.h"
#include "digitalkhatt/layout/CollisionMarkPolicy.h"

namespace digitalkhatt::layout {

PreparedCollisionPage SaveCollision::prepare(std::span<const LineLayoutInfo> page, const OptParams& params,
                                             CollisionHeadings headings) {
  PreparedCollisionPage result;
  result.topSpace_ = layout_.topSpace() << OtLayout::SCALEBY;
  result.lines_.reserve(page.size());
  const auto& marks = classesOrEmpty(layout_.glyphClasses(), "marks");
  for (int lineIndex = 0; lineIndex < static_cast<int>(page.size()); ++lineIndex) {
    const auto& line = page[lineIndex];
    if (headings == CollisionHeadings::Exclude && line.type == LineType::Sura) continue;

    auto& prepared = result.lines_.emplace_back(PreparedCollisionPage::Line{lineIndex, {}});
    prepared.glyphs.reserve(line.glyphs.size());
    result.glyphCount_ += line.glyphs.size();
    for (const auto& glyph : line.glyphs) {
      const auto* outline = layout_.getGlyph(glyph);
      if (!outline) throw std::runtime_error("Missing outline in Save Collision");
      const auto& name = layout_.glyphNamePerCode.at(glyph.codepoint);
      auto found = outlines_.find(outline);
      if (found == outlines_.end()) {
        found = outlines_.emplace(outline, geometry::buildConvexPartsFromCubics(
            geometry::getGlyphCubic(outline->mpPath()), geometry::CUBIC_FLATNESS_TOLERANCE)).first;
      }
      prepared.glyphs.push_back({&found->second, name, marks.contains(name) || isAdditionalCollisionMark(name, params)});
    }
  }
  return result;
}

CollisionPage PreparedCollisionPage::scan(std::span<const LineLayoutInfo> page, double minimumGap) const {
  CollisionPage result;
  result.glyphs.reserve(glyphCount_);
  result.geometry.reserve(glyphCount_);
  std::vector<CollisionGlyph> inputs;
  inputs.reserve(glyphCount_);

  for (const auto& prepared : lines_) {
    const auto& line = page[prepared.index];
    const auto xScale = line.horizontalScale();
    const auto yScale = line.fontSize;
    double x = -line.xstartposition;
    const int y = -(line.ystartposition - topSpace_);
    int word = 0;
    for (int glyphIndex = 0; glyphIndex < static_cast<int>(prepared.glyphs.size()); ++glyphIndex) {
      const auto& glyph = line.glyphs[glyphIndex];
      const auto& source = prepared.glyphs[glyphIndex];
      x -= glyph.x_advance * xScale;
      const double px = x + glyph.x_offset * xScale;
      const double py = y + glyph.y_offset * yScale;
      auto& geometry = result.geometry.emplace_back(source.outline->scaleTranslate(xScale, yScale, px, py));
      inputs.push_back({&geometry, source.name, prepared.index, word, source.isMark, yScale});
      result.glyphs.push_back({prepared.index, glyphIndex});
      if (isCollisionSpace(source.name)) ++word;
    }
  }
  result.contacts = findCollisionContacts(inputs, minimumGap);
  return result;
}

}  // namespace digitalkhatt::layout
