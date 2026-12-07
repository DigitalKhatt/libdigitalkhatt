#pragma once

#include <array>
#include <limits>
#include <string_view>

#include "digitalkhatt/layout/OptParams.h"

namespace digitalkhatt::layout {

template<class T> struct OptParamRange {
  T minimum;
  T maximum;

  constexpr bool contains(T value) const { return value >= minimum && value <= maximum; }
};

namespace opt_param_limits {
inline constexpr OptParamRange<double> nonnegative{0, std::numeric_limits<double>::max()};
inline constexpr OptParamRange<double> gap{0, 1000};
inline constexpr OptParamRange<double> percent{0, 100};
inline constexpr OptParamRange<double> allowancePercent{0, 1000};
inline constexpr OptParamRange<double> descentPercent{0, 500};
inline constexpr OptParamRange<double> waqfHeight{0, 1400};
inline constexpr OptParamRange<double> extraLineSpacingCompliance{0, 100};
inline constexpr OptParamRange<double> fraction{0, 1};
inline constexpr OptParamRange<int> iterations{0, 10000};
inline constexpr OptParamRange<int> repeatedCollisions{1, 100};
inline constexpr OptParamRange<int> findingCount{0, std::numeric_limits<int>::max()};
}

bool isValidReportSort(std::string_view sort);
void validateOptParams(const OptParams& params);

// Retain the retired fields across partial settings overlays. They are only
// used to derive broadphasePadding in an overlay that carries a legacy field.
struct LegacySearchPadding {
  static constexpr std::array keys{"minGapBody", "minGapMark", "maxShiftBodyX", "maxShiftBodyY", "maxShiftMark"};
  std::array<double, keys.size()> values{10, 100, 15, 4, 20};

  double padding() const;
};

void applyLegacyBelowTipFallback(RehWawPlacementParams& params, bool fallback,
                                bool hasOneDotSetting, bool hasTwoDotSetting);

}  // namespace digitalkhatt::layout
