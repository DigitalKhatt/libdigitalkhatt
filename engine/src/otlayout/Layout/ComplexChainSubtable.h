// SPDX-License-Identifier: MIT
#pragma once

#include "Subtable.h"
#include <compare>

struct ComplexChainSubtable : Subtable {
  using Subtable::Subtable;
  static constexpr unsigned Restart = 0xffff;

  struct Action {
    unsigned chain, distance, lookup;  // Index into lookupNames, or Restart.
    auto operator<=>(const Action&) const = default;
  };
  struct Node {
    unsigned accept = 0;
    std::vector<Action> actions;
    std::map<unsigned, unsigned> transitions;
  };

  std::map<uint16_t, uint16_t> glyphClasses;
  std::vector<std::string> lookupNames;
  unsigned minBackup = 0;
  std::vector<unsigned> entries;
  std::vector<Node> nodes;

  bool isExtended() override { return true; }
  digitalkhatt::ByteBuffer getOpenTypeTable(bool extended) override;
};
