#pragma once

#include <functional>
#include <span>
#include <string_view>

#include <digitalkhatt/justify/declpolicy/JustificationCandidate.h>

namespace digitalkhatt::justify::decl {

struct PoolShaper;

// All connections in a baseline share a ratio. The callback measures them
// together, returning the actual growth or zero for an invalid trial.
double fitBaselineRatio(double available, unsigned subdivisions, const std::function<double(double)>& measure);

// Each requested width is positive in the direction of the operation.
struct WidthShare {
  double capacity;
  double weight;
  double allocated = 0;

  double ratio() const;
};

void distributeWidth(std::span<WidthShare> shares, double available);

void applyCandidatePool(const PoolShaper& shaper, std::span<const PolicyPhase> phases, unsigned quantization,
                        CandidateWidthMode mode, std::string_view retainedStage, StageContinuation continuation);

}  // namespace digitalkhatt::justify::decl
