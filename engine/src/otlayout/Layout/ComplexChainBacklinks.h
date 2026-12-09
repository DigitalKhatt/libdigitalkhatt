// SPDX-License-Identifier: MIT
#pragma once

#include <compare>
#include <vector>

namespace digitalkhatt::opentype {
struct BacklinkMachine {
  static constexpr unsigned NoFinal = 0xffff;
  struct Link {
    unsigned predecessor, actionList;
    auto operator<=>(const Link&) const = default;
  };
  struct Edge { unsigned classIndex, node, row; };
  struct Node {
    unsigned slotCount, finalSlot = NoFinal;
    std::vector<Edge> edges;
  };
  std::vector<unsigned> entry;
  std::vector<Node> nodes;
  // Row i gives one predecessor and ordered action list per destination slot.
  std::vector<std::vector<Link>> rows;
  std::vector<std::vector<unsigned>> actions;
};
} // namespace digitalkhatt::opentype
