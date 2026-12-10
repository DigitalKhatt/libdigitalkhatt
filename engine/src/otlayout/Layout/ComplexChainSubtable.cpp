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
// Both extensions use subtable-relative offsets and counted, flat sections.
struct MachineWriter {
  ByteBuffer out;
  size_t offsetBase;
  void word(size_t value) {
    if (value > UINT16_MAX) throw std::runtime_error("complex subtable field exceeds uint16");
    out.writeU16(uint16_t(value));
  }
  void wide(size_t value) {
    if (value > UINT32_MAX) throw std::runtime_error("complex subtable field exceeds uint32");
    out.writeU32(uint32_t(value));
  }
  void section(unsigned id) {
    if (out.size() > UINT32_MAX) throw std::runtime_error("complex subtable exceeds Offset32");
    out.patchU32(offsetBase + 4 * id, uint32_t(out.size()));
  }
  void directories(const ComplexChainSubtable& table, const std::vector<uint16_t>& lookups,
                   const std::vector<unsigned>& entry) {
    if (entry.empty()) throw std::runtime_error("complex subtable has no entry state");
    word(entry.size() - 1);
    offsetBase = out.size();
    for (unsigned i = 0; i < 8; ++i) wide(0);
    for (unsigned node : entry) word(node);
    section(0);
    out.append(writeClassDef(table.ClassDef));
    section(1);
    word(lookups.size());
    for (auto l : lookups) word(l);
  }
};

ByteBuffer writeRegisters(const ComplexChainSubtable& table, const std::vector<uint16_t>& lookups) {
  using Machine = digitalkhatt::opentype::RegisterMachine;
  const auto& m = table.registers;
  MachineWriter w;
  w.word(2); w.word(m.positions); w.word(m.histories);
  w.directories(table, lookups, m.entry);
  w.section(2);
  w.word(m.nodes.size());
  size_t count = 0;
  for (const auto& n : m.nodes) {
    w.word(n.final); w.wide(count); w.word(n.edges.size());
    count += n.edges.size();
  }
  w.section(3);
  w.wide(count);
  for (const auto& n : m.nodes) for (const auto& e : n.edges) {
    w.word(e.classIndex); w.word(e.node); w.word(e.program);
  }
  w.section(4);
  w.word(m.programs.size());
  count = 0;
  for (const auto& p : m.programs) { w.wide(count); w.word(p.size()); count += p.size(); }
  w.section(5);
  w.wide(count);
  for (const auto& p : m.programs) for (const auto& op : p) {
    w.word(op.opcode); w.word(op.target); w.word(op.operand);
  }
  w.section(6);
  w.word(m.finals.size());
  count = 0;
  for (const auto& f : m.finals) {
    w.word(f.history); w.wide(count); w.word(f.calls.size()); count += f.calls.size();
  }
  w.section(7);
  w.wide(count);
  for (const auto& f : m.finals) for (const Machine::Call& a : f.calls) { w.word(a.lookup); w.word(a.position); }
  return std::move(w.out);
}

ByteBuffer writeBacklinks(const ComplexChainSubtable& table, const std::vector<uint16_t>& lookups) {
  const auto& m = table.backlinks;
  MachineWriter w;
  w.word(3);
  w.directories(table, lookups, m.entry);
  w.section(2);
  w.word(m.nodes.size());
  size_t count = 0;
  for (const auto& n : m.nodes) {
    w.word(n.slotCount); w.word(n.finalSlot); w.wide(count); w.word(n.edges.size());
    count += n.edges.size();
  }
  w.section(3);
  w.wide(count);
  for (const auto& n : m.nodes) for (const auto& e : n.edges) {
    w.word(e.classIndex); w.word(e.node); w.word(e.row);
  }
  w.section(4);
  w.word(m.rows.size());
  count = 0;
  for (const auto& row : m.rows) {
    unsigned sourceSlots = 0;
    for (const auto& link : row) sourceSlots = std::max(sourceSlots, link.predecessor + 1);
    w.word(sourceSlots); w.wide(count); w.word(row.size());
    count += row.size();
  }
  w.section(5);
  w.wide(count);
  for (const auto& row : m.rows) for (const auto& link : row) {
    w.word(link.predecessor); w.word(link.actionList);
  }
  w.section(6);
  w.word(m.actions.size());
  count = 0;
  for (const auto& list : m.actions) { w.wide(count); w.word(list.size()); count += list.size(); }
  w.section(7);
  w.wide(count);
  for (const auto& list : m.actions) for (unsigned action : list) w.word(action);
  return std::move(w.out);
}
}  // namespace

digitalkhatt::ByteBuffer ComplexChainSubtable::getOpenTypeTable(bool) {
  auto checked16 = [&](size_t value, const char* field) -> uint16_t {
    if (value > UINT16_MAX) throw std::runtime_error(name + ": " + field + " exceeds 65535");
    return static_cast<uint16_t>(value);
  };
  std::vector<uint16_t> lookupIndices;
  const bool gsub = m_lookup->isGsubLookup();
  const auto& indices = gsub ? m_layout->gsublookupsIndexByName : m_layout->gposlookupsIndexByName;
  for (const auto& target : lookupNames) {
    auto it = indices.find(target);
    if (it == indices.end())
      throw std::runtime_error(name + ": unknown or disabled " + (gsub ? "GSUB" : "GPOS") + " lookup " + target);
    if (gsub) {
      const auto type = m_layout->gsublookups.at(it->second)->type;
      if (type != Lookup::single && type != Lookup::alternate)
        throw std::runtime_error(name + ": complex actions require a single or alternate substitution: " + target);
    }
    if (it->second >= ChainAction::Restart) throw std::runtime_error(name + ": lookup index reserved for restart");
    lookupIndices.push_back(it->second);
  }

  if (SubstFormat == 2) return writeRegisters(*this, lookupIndices);
  if (SubstFormat == 3) return writeBacklinks(*this, lookupIndices);
  if (SubstFormat != 1) throw std::runtime_error(name + ": unknown complex subtable format");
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
