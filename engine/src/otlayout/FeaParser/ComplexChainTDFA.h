// SPDX-License-Identifier: MIT
#pragma once
#include "ComplexChainGraph.h"

namespace feayy::complex_chain {
using Machine = digitalkhatt::opentype::RegisterMachine;

struct TaggedEdge {
  int next;
  std::vector<unsigned> calls; // At the glyph consumed on this edge, in source order.
};
struct TaggedPosition {
  ClassSet classes;
  std::vector<TaggedEdge> edges;
};
struct TaggedRule {
  unsigned backup;
  Positions entry;
  std::vector<TaggedPosition> positions;
  int end() const { return int(positions.size()); }
  bool endsWithCaret() const;
};

// A draft restart encodes the last write to one observed position. Compile that
// projection with the same predecessor ordering and register transfers.
struct Capture {
  int position;
  bool delayed;
  bool coalesce;
};
Machine compileRegisters(const std::vector<TaggedRule>& rules, unsigned classes,
                         std::optional<Capture> capture = {});
digitalkhatt::opentype::BacklinkMachine compileBacklinks(const std::vector<TaggedRule>& rules, unsigned classes);
void coalescePositions(Machine& machine);
bool lowerPrefixRestarts(const Machine& machine, const std::vector<TaggedRule>& rules, ComplexChainSubtable& table);
void compileDraft(const Machine& machine, const std::vector<TaggedRule>& rules, unsigned classes,
                  const CompilerOptions& options, ComplexChainSubtable& table);
}
