// SPDX-License-Identifier: MIT
#pragma once

#include <compare>
#include <vector>

namespace digitalkhatt::opentype {
struct RegisterMachine {
  static constexpr unsigned None = 0xffff;
  enum Opcode { SetPosition, CopyPosition, ClearPosition, EmptyHistory, CopyHistory, AppendHistory };
  struct Operation {
    Opcode opcode;
    unsigned target, operand;
    auto operator<=>(const Operation&) const = default;
  };
  using Program = std::vector<Operation>;
  struct Call {
    unsigned lookup, position;
    auto operator<=>(const Call&) const = default;
  };
  struct Final {
    unsigned history = None;
    std::vector<Call> calls;
    auto operator<=>(const Final&) const = default;
  };
  struct Edge {
    unsigned classIndex, node, program;
    auto operator<=>(const Edge&) const = default;
  };
  struct Node {
    unsigned final = 0; // Zero denotes a non-accepting state.
    std::vector<Edge> edges;
  };
  unsigned positions = 0, histories = 0;
  std::vector<unsigned> entry;
  std::vector<Node> nodes;
  std::vector<Program> programs;
  std::vector<Final> finals;
};
} // namespace digitalkhatt::opentype
