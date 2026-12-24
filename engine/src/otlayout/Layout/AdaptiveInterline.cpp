#include "AdaptiveInterline.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include "GlyphVis.h"
#include "OtLayout.h"
#include "digitalkhatt/layout/CollisionReport.h"

namespace digitalkhatt::layout {
void InterlineOptions::validate() const {
  if (preferredAdjustment < 0 || preferredAdjustment > normalLimit ||
      normalLimit > exceptionalLimit || exceptionalLimit > 1000 ||
      minimumGap <= 0 || minimumGap > preferredGap || preferredGap > 1000)
    throw std::invalid_argument("Invalid interline limits or clearance targets");
}

std::vector<InterlineInterval> balanceIntervals(int count, const InterlineOptions& opt,
    const std::function<double(int, int)>& gap) {
  opt.validate();
  if (count < 0) throw std::invalid_argument("Negative interval count");
  std::vector<InterlineInterval> result(count);
  std::vector<double> initial(count);
  for (int i = 0; i < count; ++i) initial[i] = gap(i, 0);

  // Borrow evenly from the other intervals. Each donor must still satisfy
  // the target after compression. Commit the entire transfer or none of it.
  auto expand = [&](int i, int target, int limit, int floor) {
    int needed = target - result[i].delta;
    if (needed <= 0) return true;
    auto trial = result;
    std::vector<bool> blocked(count);
    while (needed) {
      const int before = needed;
      for (int j = 0; j < count && needed; ++j) {
        if (j == i || blocked[j] || initial[j] < floor ||
            trial[j].delta <= -limit) continue;
        if (gap(j, trial[j].delta - 1) < floor) {
          blocked[j] = true;
          continue;
        }
        --trial[j].delta;
        --needed;
      }
      if (needed == before) return false;
    }
    trial[i].delta = target;
    result.swap(trial);
    return true;
  };

  // Repair actual violations first. Do not assume that translating two
  // curved outlines increases their distance monotonically.
  for (int i = 0; i < count; ++i) {
    if (initial[i] >= opt.minimumGap) continue;
    int best = 0;
    double clearance = initial[i];
    for (int d = 1; d <= opt.exceptionalLimit; ++d) {
      const double next = gap(i, d);
      if (next > clearance) {
        best = d;
        clearance = next;
        if (next >= opt.minimumGap) break;
      }
    }
    if (!expand(i, best, opt.preferredAdjustment, opt.preferredGap) &&
        !expand(i, best, opt.normalLimit, opt.minimumGap))
      expand(i, best, opt.exceptionalLimit, opt.minimumGap);
    result[i].belowMinimum = gap(i, result[i].delta) < opt.minimumGap;
  }

  // Spend a smaller budget on optical clearance. Never take another
  // interval below the preferred gap for a cosmetic improvement.
  for (int i = 0; i < count; ++i) {
    if (initial[i] >= opt.preferredGap || result[i].belowMinimum || result[i].delta < 0) continue;
    const int limit = initial[i] < opt.minimumGap ? opt.normalLimit : opt.preferredAdjustment;
    int best = result[i].delta;
    double clearance = gap(i, best);
    for (int d = best + 1; d <= limit && clearance < opt.preferredGap; ++d) {
      const double next = gap(i, d);
      if (next > clearance) {
        best = d;
        clearance = next;
      }
    }
    expand(i, best, opt.preferredAdjustment, opt.preferredGap);
  }
  return result;
}

namespace {
struct Ink {
  const GlyphVis* glyph;
  double x, y;
  geometry::AABB box;
};
struct Band {
  std::vector<Ink> ink;
  double bottom = std::numeric_limits<double>::infinity();
  double top = -std::numeric_limits<double>::infinity();
  double sx, sy;
};
}  // namespace

std::vector<InterlineInterval> AdaptiveInterline::apply(std::span<LineLayoutInfo> page, int pageNumber,
                                                        const InterlineOptions& opt) {
  std::vector<InterlineInterval> changes(page.empty() ? 0 : page.size() - 1);
  if (!opt.enabled || pageNumber <= 2 || page.size() < 2) return changes;
  opt.validate();
  const int unit = 1 << OtLayout::SCALEBY;
  const int n = static_cast<int>(page.size());
  std::vector<Band> bands(n);
  for (int i = 0; i < n; ++i) {
    auto& line = page[i];
    if (line.type != LineType::Line) continue;
    auto& band = bands[i];
    band.sx = line.horizontalScale();
    band.sy = line.fontSize;
    band.ink.reserve(line.glyphs.size());
    double pen = -line.xstartposition;
    for (auto& g : line.glyphs) {
      pen -= g.x_advance * band.sx;
      if (isCollisionSpace(layout_.glyphNamePerCode.at(g.codepoint))) continue;
      const auto* glyph = layout_.getGlyph(g);
      if (!glyph) throw std::runtime_error("Missing glyph in interline solver");
      const auto& b = glyph->bbox;
      const double x = pen + g.x_offset * band.sx;
      const double y = -line.ystartposition + g.y_offset * band.sy;
      geometry::AABB box{x + b.llx * band.sx, y + b.lly * band.sy,
                         x + b.urx * band.sx, y + b.ury * band.sy};
      band.ink.push_back({glyph, x, y, box});
      band.bottom = std::min(band.bottom, box.miny);
      band.top = std::max(band.top, box.maxy);
    }
  }

  // Only materialize transformed outlines for box pairs close enough to matter.
  auto shape = [&](const Band& band, const Ink& ink, double dy) {
    auto it = outlines_.find(ink.glyph);
    if (it == outlines_.end()) {
      it = outlines_.emplace(ink.glyph, geometry::buildConvexPartsFromCubics(
          geometry::getGlyphCubic(ink.glyph->mpPath()), geometry::CUBIC_FLATNESS_TOLERANCE)).first;
    }
    return it->second.scaleTranslate(band.sx, band.sy, ink.x, ink.y + dy);
  };

  // Keep the first and last baseline of each text run fixed. The PDF writer
  // draws headings separately, and basmalas have their own line geometry.
  for (int start = 0; start < n;) {
    if (page[start].type != LineType::Line) { ++start; continue; }
    int end = start;
    while (end + 1 < n && page[end + 1].type == LineType::Line) ++end;
    auto clearance = [&](int index, int delta) -> double {
      const int i = start + index;
      const auto& a = bands[i];
      const auto& b = bands[i + 1];
      const double dy = delta * unit;
      if (page[i + 1].ystartposition + dy <= page[i].ystartposition)
        return -std::numeric_limits<double>::infinity();
      const double pad = opt.preferredGap * unit;
      if (a.bottom + dy >= b.top + pad) return opt.preferredGap;
      double distance = pad;
      for (const auto& upper : a.ink) {
        if (upper.box.miny + dy >= b.top + pad) continue;
        for (const auto& lower : b.ink) {
          if (upper.box.miny + dy >= lower.box.maxy + pad ||
              upper.box.minx >= lower.box.maxx + pad || upper.box.maxx + pad <= lower.box.minx) continue;
          const auto contact = geometry::getDistance(shape(a, upper, dy), shape(b, lower, 0), pad);
          distance = std::min(distance, contact.contact.depth_or_gap);
        }
      }
      return distance / unit;
    };
    auto run = balanceIntervals(end - start, opt, clearance);
    int shift = 0;
    for (int i = start; i < end; ++i) {
      changes[i] = run[i - start];
      shift += changes[i].delta;
      page[i + 1].ystartposition += shift * unit;
    }
    start = end + 1;
  }
  return changes;
}
}  // namespace digitalkhatt::layout
