// SPDX-License-Identifier: MIT
#pragma once

#include "Subtable.h"
#include <compare>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace digitalkhatt::opentype {

struct ChainAction {
  static constexpr unsigned Restart = 0xffff;

  unsigned chainid, distance;
  unsigned lookup;  // Index into lookupNames until serialization, or Restart.
  auto operator<=>(const ChainAction&) const = default;
};

struct ClassNode {
  static constexpr unsigned DefaultClass = 0xffff;

  unsigned classIndex, chainNode;
  auto operator<=>(const ClassNode&) const = default;
};

struct ChainNode {
  unsigned actionid = 0;
  std::vector<opentype::ChainAction> ChainAction;
  std::vector<opentype::ClassNode> ClassNode;  // In increasing classIndex order.
  auto operator<=>(const ChainNode&) const = default;
};
}  // namespace digitalkhatt::opentype

// The OpenType draft and HarfBuzz call this format ComplexChainLookup1.
struct ComplexChainSubtable : Subtable {
  using Subtable::Subtable;

  static constexpr uint16_t SubstFormat = 1;
  std::map<uint16_t, uint16_t> ClassDef;
  unsigned minBackup = 0;
  static constexpr uint8_t maxLoop = 8;
  static constexpr uint8_t reserved = 0;
  std::vector<unsigned> backupNode;  // Indexed by backup length minus minBackup.
  std::vector<digitalkhatt::opentype::ChainNode> ChainNode;

  std::vector<std::string> lookupNames;  // Compiler-side GSUB references.

  bool isExtended() override { return true; }
  digitalkhatt::ByteBuffer getOpenTypeTable(bool extended) override;
};
