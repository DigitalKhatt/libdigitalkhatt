#pragma once

#include <functional>
#include <span>
#include <unordered_map>
#include <vector>

#include "digitalkhatt/core/digitalkahtt_types.h"
#include "digitalkhatt/geometry/geometry.h"

class GlyphVis;
class OtLayout;

namespace digitalkhatt::layout {

// Distances are in page font units. Limits apply to baseline intervals.
struct InterlineOptions {
  bool enabled = false;
  int preferredAdjustment = 35;
  int normalLimit = 70;
  int exceptionalLimit = 150;
  int minimumGap = 15;
  int preferredGap = 100;
  void validate() const;
};

struct InterlineInterval {
  int delta = 0;
  bool belowMinimum = false;
};

// A run has fixed endpoints. clearance(i, delta) measures the closest ink
// between lines i and i+1, and may saturate at preferredGap.
std::vector<InterlineInterval> balanceIntervals(int count, const InterlineOptions& options,
    const std::function<double(int, int)>& clearance);

class AdaptiveInterline {
 public:
  explicit AdaptiveInterline(OtLayout& layout) : layout_(layout) {}
  // Returns one record per interval, including unchanged and protected ones.
  std::vector<InterlineInterval> apply(std::span<LineLayoutInfo> page, int pageNumber,
                                       const InterlineOptions& options);

 private:
  OtLayout& layout_;
  std::unordered_map<const GlyphVis*, geometry::GeometrySet> outlines_;
};
}  // namespace digitalkhatt::layout
