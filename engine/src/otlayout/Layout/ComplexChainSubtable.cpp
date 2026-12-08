// SPDX-License-Identifier: MIT
#include "ComplexChainSubtable.h"
#include "Lookup.h"
#include "OtLayout.h"

namespace {
using digitalkhatt::ByteBuffer;
using digitalkhatt::opentype::ChainAction;

ByteBuffer writeClassDef(const std::map<uint16_t, uint16_t>& classes) {
  struct Range { uint16_t first, last, classIndex; };
  std::vector<Range> ranges;
  for (auto [glyph, classIndex] : classes) {
    if (!ranges.empty() && glyph == ranges.back().last + 1 && classIndex == ranges.back().classIndex)
      ranges.back().last = glyph;
    else
      ranges.push_back({glyph, glyph, classIndex});
  }
  ByteBuffer bytes;
  const unsigned span = classes.empty() ? 0 : classes.rbegin()->first - classes.begin()->first + 1;
  if (span && span <= UINT16_MAX && 6 + 2 * span < 4 + 6 * ranges.size()) {
    const unsigned first = classes.begin()->first;
    bytes.writeU16(1);
    bytes.writeU16(first);
    bytes.writeU16(span);
    for (unsigned glyph = first; glyph < first + span; ++glyph) {
      auto it = classes.find(glyph);
      bytes.writeU16(it == classes.end() ? 0 : it->second);
    }
  } else {
    if (ranges.size() > UINT16_MAX) throw std::runtime_error("Complex chain ClassDef exceeds 65535 ranges");
    bytes.writeU16(2);
    bytes.writeU16(ranges.size());
    for (auto range : ranges) bytes << range.first << range.last << range.classIndex;
  }
  return bytes;
}
}  // namespace

digitalkhatt::ByteBuffer ComplexChainSubtable::getOpenTypeTable(bool) {
  auto checked16 = [&](size_t value, const char* field) -> uint16_t {
    if (value > UINT16_MAX) throw std::runtime_error(name + ": " + field + " exceeds 65535");
    return static_cast<uint16_t>(value);
  };
  std::vector<uint16_t> lookupIndices;
  for (const auto& target : lookupNames) {
    auto it = m_layout->gsublookupsIndexByName.find(target);
    if (it == m_layout->gsublookupsIndexByName.end())
      throw std::runtime_error(name + ": unknown or disabled GSUB lookup " + target);
    const auto type = m_layout->gsublookups.at(it->second)->type;
    if (type != Lookup::single && type != Lookup::alternate)
      throw std::runtime_error(name + ": complex actions require a single or alternate substitution: " + target);
    if (it->second >= ChainAction::Restart) throw std::runtime_error(name + ": lookup index reserved for restart");
    lookupIndices.push_back(it->second);
  }

  ByteBuffer bytes;
  const auto numNodes = checked16(ChainNode.size(), "numNodes");
  const auto classDefOffset = checked16(10 + 2 * backupNode.size() + 4 * numNodes, "ClassDef offset");
  const auto maxBackup = minBackup + backupNode.size() - 1;
  bytes.writeU16(SubstFormat);
  bytes.writeU16(classDefOffset);
  bytes.writeU8(maxBackup);
  bytes.writeU8(minBackup);
  bytes.writeU8(maxLoop);
  bytes.writeU8(reserved);
  for (unsigned nodeIndex : backupNode) bytes.writeU16(nodeIndex);
  bytes.writeU16(numNodes);
  const size_t chainNodeOffsets = bytes.size();
  for (unsigned i = 0; i < numNodes; ++i) bytes.writeU32(0);
  bytes.append(writeClassDef(ClassDef));
  for (unsigned i = 0; i < numNodes; ++i) {
    const auto& node = ChainNode[i];
    if (bytes.size() > UINT32_MAX) throw std::runtime_error(name + ": ChainNode offset exceeds Offset32");
    bytes.patchU32(chainNodeOffsets + 4 * i, bytes.size());
    const auto numActions = checked16(node.ChainAction.size(), "numActions");
    const auto numTransitions = checked16(node.ClassNode.size(), "numTransitions");
    bytes.writeU8(node.actionid);
    bytes.writeU16(numActions);
    const size_t firstChainActionOffset = 5 + 2 * numActions + 4 * numTransitions;
    for (unsigned j = 0; j < numActions; ++j)
      bytes.writeU16(checked16(firstChainActionOffset + 4 * j, "node-relative ChainAction offset"));
    bytes.writeU16(numTransitions);
    for (const auto& transition : node.ClassNode) {
      bytes.writeU16(transition.classIndex);
      bytes.writeU16(transition.chainNode);
    }
    for (const auto& action : node.ChainAction) {
      bytes.writeU8(action.chainid);
      bytes.writeU8(action.distance);
      bytes.writeU16(action.lookup == ChainAction::Restart ? ChainAction::Restart : lookupIndices.at(action.lookup));
    }
  }
  return bytes;
}
