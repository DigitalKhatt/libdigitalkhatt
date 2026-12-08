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
// Offsets in the header are relative to the subtable. Each slice indexes a
// flat array, so the subsetter can preserve programs while renumbering lookups.
ByteBuffer writeRegisters(const ComplexChainSubtable& table, const std::vector<uint16_t>& lookups) {
  using Machine = digitalkhatt::opentype::RegisterMachine;
  const auto& m = table.registers;
  ByteBuffer out;
  auto word = [&](size_t x) {
    if (x > UINT16_MAX) throw std::runtime_error(table.name + ": register field exceeds uint16");
    out.writeU16(uint16_t(x));
  };
  auto wide = [&](size_t x) {
    if (x > UINT32_MAX) throw std::runtime_error(table.name + ": register table exceeds Offset32");
    return uint32_t(x);
  };
  word(2); word(m.positions); word(m.histories); word(m.entry.size() - 1);
  for (unsigned i = 0; i < 8; ++i) out.writeU32(0);
  for (unsigned node : m.entry) word(node);
  auto section = [&](unsigned id) { out.patchU32(8 + 4 * id, wide(out.size())); };
  section(0);
  out.append(writeClassDef(table.ClassDef));
  section(1);
  word(lookups.size());
  for (auto l : lookups) word(l);
  section(2);
  word(m.nodes.size());
  size_t count = 0;
  for (const auto& n : m.nodes) {
    word(n.final); out.writeU32(wide(count)); word(n.edges.size());
    count += n.edges.size();
  }
  section(3);
  out.writeU32(wide(count));
  for (const auto& n : m.nodes) for (const auto& e : n.edges) {
    word(e.classIndex); word(e.node); word(e.program);
  }
  section(4);
  word(m.programs.size());
  count = 0;
  for (const auto& p : m.programs) { out.writeU32(wide(count)); word(p.size()); count += p.size(); }
  section(5);
  out.writeU32(wide(count));
  for (const auto& p : m.programs) for (const auto& op : p) {
    word(op.opcode); word(op.target); word(op.operand);
  }
  section(6);
  word(m.finals.size());
  count = 0;
  for (const auto& f : m.finals) {
    word(f.history); out.writeU32(wide(count)); word(f.calls.size()); count += f.calls.size();
  }
  section(7);
  out.writeU32(wide(count));
  for (const auto& f : m.finals) for (const Machine::Call& a : f.calls) { word(a.lookup); word(a.position); }
  return out;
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

  if (SubstFormat == 2) return writeRegisters(*this, lookupIndices);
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
