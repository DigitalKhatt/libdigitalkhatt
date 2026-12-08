// SPDX-License-Identifier: MIT
#pragma once
#include <cstddef>

namespace feayy::complex_chain {
enum class OutputFormat { Registers, Draft };
enum class Lookahead { Off, On, IfFewerChains };

struct RegisterMetrics {
  unsigned rules = 0, peakLive = 0;
  std::size_t operations = 0;
};

// The explicit backends and individual switches allow the same compiler and
// binary writer to be measured on the same parsed feature rules.
struct CompilerOptions {
  OutputFormat format = OutputFormat::Registers;
  bool coalesceRegisters = true;
  bool removeDeadStores = true;
  bool useFixedTags = true;
  Lookahead lookahead = Lookahead::IfFewerChains;
  RegisterMetrics* metrics = nullptr;
};
}  // namespace feayy::complex_chain
