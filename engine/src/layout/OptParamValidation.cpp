#include "digitalkhatt/layout/OptParamValidation.h"

#include <algorithm>
#include <stdexcept>

namespace digitalkhatt::layout {
namespace {
template<class T>
void requireInRange(std::string_view name, T value, OptParamRange<T> range) {
  if (!range.contains(value)) throw std::invalid_argument("Invalid solver setting " + std::string(name));
}
}

bool isValidReportSort(std::string_view sort) {
  return sort == "severity" || sort == "priority";
}

void validateOptParams(const OptParams& p) {
  using namespace opt_param_limits;
  requireInRange("maxIters", p.maxIters, iterations);
  requireInRange("reportMaxFindings", p.reportMaxFindings, findingCount);
  requireInRange("sameWordGap", p.sameWordGap, gap);
  requireInRange("differentWordGap", p.differentWordGap, gap);
  requireInRange("differentLineGap", p.differentLineGap, gap);
  requireInRange("broadphasePadding", p.broadphasePadding, nonnegative);
  requireInRange("tolCollision", p.tolCollision, nonnegative);
  requireInRange("minViolationSeverity", p.minViolationSeverity, nonnegative);
  requireInRange("collisionReportMinGap", p.collisionReportMinGap, gap);
  requireInRange("baseVicinityMarkTolerancePercent", p.baseVicinityMarkTolerancePercent, percent);
  requireInRange("baseVicinityDotTolerancePercent", p.baseVicinityDotTolerancePercent, percent);
  requireInRange("waqfLeftDriftTolerancePercent", p.waqfLeftDriftTolerancePercent, allowancePercent);
  requireInRange("waqfRightDriftTolerancePercent", p.waqfRightDriftTolerancePercent, allowancePercent);
  requireInRange("waqfPreviousLineMarginPercent", p.waqfPreviousLineMarginPercent, percent);
  requireInRange("waqfMinHeight", p.waqfMinHeight, waqfHeight);
  requireInRange("waqfHorizontalAlignmentBandPercent", p.waqfHorizontalAlignmentBandPercent, allowancePercent);
  requireInRange("waqfEscapeMinGap", p.waqfEscapeMinGap, gap);
  requireInRange("waqfEscapeStepPercent", p.waqfEscapeStepPercent, percent);
  requireInRange("waqfEscapeDownStepPercent", p.waqfEscapeDownStepPercent, percent);
  requireInRange("waqfEscapeMaxLeftPercent", p.waqfEscapeMaxLeftPercent, allowancePercent);
  requireInRange("complianceResidualMargin", p.complianceResidualMargin, nonnegative);
  requireInRange("horizontalOrderSelfKeep", p.horizontalOrderSelfKeep, fraction);
  requireInRange("horizontalOrderCrossKeep", p.horizontalOrderCrossKeep, fraction);

  const auto& c = p.compliance;
  requireInRange("compliance.extraLineSpacing", c.extraLineSpacing, extraLineSpacingCompliance);
  requireInRange("compliance.waqfMin", c.waqfMin, nonnegative);
  requireInRange("compliance.waqfTarget", c.waqfTarget, nonnegative);
  requireInRange("compliance.waqfMax", c.waqfMax, nonnegative);
  requireInRange("compliance.waqfXAlign", c.waqfXAlign, nonnegative);
  requireInRange("compliance.hardStayAbove", c.hardStayAbove, nonnegative);
  requireInRange("compliance.hardStayBelow", c.hardStayBelow, nonnegative);
  requireInRange("compliance.squeezeCenter", c.squeezeCenter, nonnegative);
  requireInRange("compliance.baseVicinityLeft", c.baseVicinityLeft, nonnegative);
  requireInRange("compliance.baseVicinityRight", c.baseVicinityRight, nonnegative);
  requireInRange("compliance.stackOrderGap", c.stackOrderGap, nonnegative);
  requireInRange("compliance.stackOrderXAlign", c.stackOrderXAlign, nonnegative);
  requireInRange("compliance.rehWawDotTarget", c.rehWawDotTarget, nonnegative);
  requireInRange("compliance.rehWawKasraFollow", c.rehWawKasraFollow, nonnegative);
  requireInRange("compliance.rehWawBelowMarkGap", c.rehWawBelowMarkGap, nonnegative);
  requireInRange("compliance.rehWawBelowBottom", c.rehWawBelowBottom, nonnegative);
  requireInRange("compliance.horizontalOrder", c.horizontalOrder, nonnegative);
  requireInRange("compliance.matchMarkPosition", c.matchMarkPosition, nonnegative);
  requireInRange("compliance.bowlCluster", c.bowlCluster, nonnegative);
  requireInRange("compliance.ylane", c.ylane, nonnegative);

  const auto& r = p.rehWaw;
  requireInRange("rehWaw.tipGap", r.tipGap, nonnegative);
  requireInRange("rehWaw.dotKasraGap", r.dotKasraGap, nonnegative);
  requireInRange("rehWaw.compactGap", r.compactGap, nonnegative);
  requireInRange("rehWaw.leftGap", r.leftGap, nonnegative);
  requireInRange("rehWaw.preferredGap", r.preferredGap, nonnegative);
  requireInRange("rehWaw.neighborGap", r.neighborGap, nonnegative);
  requireInRange("rehWaw.belowMarkGap", r.belowMarkGap, nonnegative);
  requireInRange("rehWaw.overhangPercent", r.overhangPercent, nonnegative);
  requireInRange("rehWaw.overhangLimit", r.overhangLimit, nonnegative);

  const auto& d = p.downwardEscape;
  requireInRange("downwardEscape.repeatedCollisions", d.repeatedCollisions, repeatedCollisions);
  requireInRange("downwardEscape.maxDescentPercent", d.maxDescentPercent, descentPercent);
  requireInRange("downwardEscape.maxBelowBasePercent", d.maxBelowBasePercent, descentPercent);
  if (!isValidReportSort(p.reportSort)) throw std::invalid_argument("reportSort must be severity or priority");
}

double LegacySearchPadding::padding() const {
  const auto [bodyGap, markGap, bodyX, bodyY, markShift] = values;
  return std::max(bodyGap, markGap) + 2 * std::max({bodyX, bodyY, markShift});
}

void applyLegacyBelowTipFallback(RehWawPlacementParams& params, bool fallback,
                                bool hasOneDotSetting, bool hasTwoDotSetting) {
  if (!hasOneDotSetting) params.oneDotBelowTip = fallback;
  if (!hasTwoDotSetting) params.twoDotsBelowTip = fallback;
}

}  // namespace digitalkhatt::layout
