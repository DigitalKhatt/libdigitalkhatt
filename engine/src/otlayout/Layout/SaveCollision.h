#pragma once

#include <span>
#include <unordered_map>

#include "digitalkhatt/core/digitalkahtt_types.h"
#include "digitalkhatt/layout/CollisionReport.h"

class GlyphVis;
class OtLayout;

namespace digitalkhatt::layout {

struct OptParams;

enum class CollisionHeadings { Include, Exclude };

struct CollisionGlyphLocation {
  int line;
  int glyph;
};

struct CollisionPage {
  // Glyphs and geometry contain every glyph on each included line in source
  // order. Contact indices refer to both arrays.
  std::vector<CollisionGlyphLocation> glyphs;
  std::vector<geometry::GeometrySet> geometry;
  std::vector<CollisionContact> contacts;
};

class PreparedCollisionPage {
 public:
  // The source page must retain the same glyphs and line order. Offsets can
  // change before another scan, for example after placement. Concurrent
  // scans read their prepared outlines without touching MetaPost.
  CollisionPage scan(std::span<const LineLayoutInfo> page, double minimumGap) const;

 private:
  friend class SaveCollision;

  struct Glyph {
    const geometry::GeometrySet* outline;
    std::string_view name;
    bool isMark;
  };
  struct Line {
    int index;
    std::vector<Glyph> glyphs;
  };
  std::vector<Line> lines_;
  std::size_t glyphCount_ = 0;
  int topSpace_ = 0;
};

class SaveCollision {
 public:
  explicit SaveCollision(OtLayout& layout) : layout_(layout) {}

  // Prepare on the layout thread because resolving alternates may execute
  // MetaPost. Keep this cache and the source layout alive through the scans.
  PreparedCollisionPage prepare(std::span<const LineLayoutInfo> page, const OptParams& params,
                                CollisionHeadings headings);

 private:
  OtLayout& layout_;
  std::unordered_map<const GlyphVis*, geometry::GeometrySet> outlines_;
};

}  // namespace digitalkhatt::layout
