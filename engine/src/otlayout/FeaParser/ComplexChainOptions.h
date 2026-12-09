// SPDX-License-Identifier: MIT
#pragma once
#include <cstddef>
#include <stdexcept>
#include <string_view>

namespace feayy::complex_chain {
enum class OutputFormat : unsigned char { Draft = 1, Registers = 2, Backlinks = 3 };
inline OutputFormat checkedOutputFormat(unsigned value) {
  if (value < 1 || value > 3) throw std::invalid_argument("complexFormat must be 1, 2 or 3");
  return static_cast<OutputFormat>(value);
}

inline OutputFormat parseOutputFormat(std::string_view option) {
  if (option == "1") return OutputFormat::Draft;
  if (option == "2") return OutputFormat::Registers;
  if (option == "3") return OutputFormat::Backlinks;
  throw std::invalid_argument("Expected --complex-format 1, 2 or 3");
}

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
