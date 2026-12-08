// SPDX-License-Identifier: MIT
#include "ComplexChainSubtable.h"
#include "Lookup.h"
#include "OtLayout.h"
#include <limits>

namespace {
using digitalkhatt::ByteBuffer;

ByteBuffer writeClassDef(const std::map<uint16_t, uint16_t>& classes) {
  struct Range { uint16_t first, last, cls; };
  std::vector<Range> ranges;
  for (auto [glyph, cls] : classes) {
    if (!ranges.empty() && glyph == ranges.back().last + 1 && cls == ranges.back().cls)
      ranges.back().last = glyph;
    else
      ranges.push_back({glyph, glyph, cls});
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
    for (auto range : ranges) bytes << range.first << range.last << range.cls;
  }
  return bytes;
}
}  // namespace

digitalkhatt::ByteBuffer ComplexChainSubtable::getOpenTypeTable(bool) {
  auto checked16 = [&](size_t value, const char* field) -> uint16_t {
    if (value > UINT16_MAX) throw std::runtime_error(name + ": " + field + " exceeds 65535");
    return static_cast<uint16_t>(value);
  };
  std::vector<uint16_t> indices;
  for (const auto& target : lookupNames) {
    auto it = m_layout->gsublookupsIndexByName.find(target);
    if (it == m_layout->gsublookupsIndexByName.end())
      throw std::runtime_error(name + ": unknown or disabled GSUB lookup " + target);
    const auto type = m_layout->gsublookups.at(it->second)->type;
    if (type != Lookup::single && type != Lookup::alternate)
      throw std::runtime_error(name + ": complex actions require a single or alternate substitution: " + target);
    if (it->second >= Restart) throw std::runtime_error(name + ": lookup index reserved for restart");
    indices.push_back(it->second);
  }

  ByteBuffer bytes;
  bytes.writeU16(1);
  bytes.writeU16(checked16(10 + 2 * entries.size() + 4 * nodes.size(), "ClassDef offset"));
  bytes.writeU8(minBackup + entries.size() - 1);
  bytes.writeU8(minBackup);
  bytes.writeU8(8);  // maxLoop
  bytes.writeU8(0);
  for (unsigned entry : entries) bytes.writeU16(entry);
  bytes.writeU16(checked16(nodes.size(), "node count"));
  const size_t offsets = bytes.size();
  for (size_t i = 0; i < nodes.size(); ++i) bytes.writeU32(0);
  bytes.append(writeClassDef(glyphClasses));
  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto& node = nodes[i];
    if (bytes.size() > UINT32_MAX) throw std::runtime_error(name + ": node offset exceeds Offset32");
    bytes.patchU32(offsets + 4 * i, bytes.size());
    bytes.writeU8(node.accept);
    bytes.writeU16(checked16(node.actions.size(), "action count"));
    size_t actionOffset = 5 + 2 * node.actions.size() + 4 * node.transitions.size();
    for (size_t j = 0; j < node.actions.size(); ++j)
      bytes.writeU16(checked16(actionOffset + 4 * j, "node-relative action offset"));
    bytes.writeU16(checked16(node.transitions.size(), "transition count"));
    for (auto [cls, to] : node.transitions) {
      bytes.writeU16(cls);
      bytes.writeU16(to);
    }
    for (auto action : node.actions) {
      bytes.writeU8(action.chain);
      bytes.writeU8(action.distance);
      bytes.writeU16(action.lookup == Restart ? Restart : indices.at(action.lookup));
    }
  }
  return bytes;
}
