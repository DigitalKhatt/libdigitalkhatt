// SPDX-License-Identifier: MIT
#include "LookupList.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>

namespace digitalkhatt::ot {
namespace {

constexpr std::size_t maxOffset = std::numeric_limits<std::uint16_t>::max();
constexpr std::size_t extensionSize = 8;  // format, lookup type, Offset32 to payload

struct Placement {
  std::size_t index;
  std::size_t offset;
  std::size_t adjacent;
};

// Both the directory and each lookup use forward Offset16s. Reserve room for
// every remaining header up to the START of the last one. Spend the remaining
// bytes on the earliest extension records first: their headers have the
// earliest deadlines. An individual lookup can straddle the cut. Its remaining
// records follow the last header, still in physical lookup order.
bool plan(std::span<const SerializedLookup> lookups, std::span<Placement> order,
          std::size_t headersEnd, std::size_t recordCount) {
  const auto lastStart = headersEnd - lookups[order.back().index].headerSize();
  if (lastStart > maxOffset) return false;
  auto budget = std::min(recordCount, (maxOffset - lastStart) / extensionSize);
  auto deferred = headersEnd + budget * extensionSize;
  std::size_t cursor = 2 + 2 * order.size();
  for (auto& slot : order) {
    const auto& lookup = lookups[slot.index];
    const auto count = lookup.subtables.size();
    slot.offset = cursor;
    slot.adjacent = std::min(count, budget);
    budget -= slot.adjacent;
    cursor += lookup.headerSize() + slot.adjacent * extensionSize;
    if (slot.adjacent < count) {
      deferred += (count - slot.adjacent) * extensionSize;
      if (deferred - extensionSize - slot.offset > maxOffset) return false;
    }
  }
  return true;
}

}  // namespace

void appendLookupList(ByteBuffer& out, std::uint16_t extensionType,
                      std::span<const SerializedLookup> lookups) {
  if (lookups.size() > maxOffset) throw std::runtime_error("Too many lookups in LookupList");
  if (lookups.empty()) {
    out.writeU16(0);
    return;
  }

  std::vector<Placement> order;
  order.reserve(lookups.size());
  std::size_t headersEnd = 2 + 2 * lookups.size();
  std::size_t recordCount = 0;
  std::uint64_t payloadBytes = 0;
  for (const auto& lookup : lookups) {
    const auto count = lookup.subtables.size();
    if (count > maxOffset)
      throw std::runtime_error("Too many physical subtables in lookup " + std::string(lookup.name));
    // Even adjacent wrappers must be reachable. Only their starts need to fit.
    if (count && lookup.headerSize() + (count - 1) * extensionSize > maxOffset)
      throw std::runtime_error("Extension wrappers exceed Offset16 in lookup " + std::string(lookup.name));
    order.push_back({order.size(), 0, 0});
    headersEnd += lookup.headerSize();
    recordCount += count;
    for (const auto& bytes : lookup.subtables) payloadBytes += bytes.size();
  }

  const auto fits = [&] { return plan(lookups, order, headersEnd, recordCount); };
  if (!fits()) {
    // A large early header may itself prevent later headers from fitting.
    // Put large lookups last and keep the directory in its original order.
    std::stable_sort(order.begin(), order.end(), [&](const auto& a, const auto& b) {
      return lookups[a.index].headerSize() < lookups[b.index].headerSize();
    });
    if (!fits()) {
      // Near the limit two large lookups may each need all their records
      // adjacent. Give the second largest first access to the budget.
      std::reverse(order.begin(), order.end() - 1);
      if (!fits())
        throw std::runtime_error("LookupList Offset16 overflow: " + std::to_string(lookups.size()) +
                                 " lookups with " + std::to_string(recordCount) + " subtables");
    }
  }

  const auto start = out.size();
  std::uint64_t payload = headersEnd + recordCount * extensionSize;
  const auto size = start + payload + payloadBytes;
  if (size > std::numeric_limits<std::uint32_t>::max())
    throw std::runtime_error("OpenType layout table exceeds 32 bits");
  out.reserve(static_cast<std::size_t>(size));
  auto writeRecords = [&](const Placement& slot, std::size_t first, std::size_t end) {
    const auto& lookup = lookups[slot.index];
    for (auto j = first; j < end; ++j) {
      const auto record = out.size() - start;
      out.patchU16(start + slot.offset + 6 + 2 * j, static_cast<std::uint16_t>(record - slot.offset));
      out.writeU16(1);
      out.writeU16(lookup.type);
      out.writeU32(static_cast<std::uint32_t>(payload - record));
      payload += lookup.subtables[j].size();
    }
  };

  out.writeU16(static_cast<std::uint16_t>(lookups.size()));
  for (std::size_t i = 0; i < lookups.size(); ++i) out.writeU16(0);
  for (const auto& slot : order) {
    const auto& lookup = lookups[slot.index];
    out.patchU16(start + 2 + 2 * slot.index, static_cast<std::uint16_t>(slot.offset));
    out.writeU16(extensionType);
    out.writeU16(lookup.flags);
    out.writeU16(static_cast<std::uint16_t>(lookup.subtables.size()));
    for (std::size_t i = 0; i < lookup.subtables.size(); ++i) out.writeU16(0);
    if (lookup.markFilteringSet) out.writeU16(*lookup.markFilteringSet);
    writeRecords(slot, 0, slot.adjacent);
  }
  for (const auto& slot : order)
    writeRecords(slot, slot.adjacent, lookups[slot.index].subtables.size());
  for (const auto& slot : order)
    for (const auto& bytes : lookups[slot.index].subtables) out.append(bytes);
}

}  // namespace digitalkhatt::ot
