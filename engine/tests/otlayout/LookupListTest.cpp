// SPDX-License-Identifier: MIT
#include "LookupList.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using digitalkhatt::ByteBuffer;
using digitalkhatt::ot::SerializedLookup;
using digitalkhatt::ot::appendLookupList;

void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

std::uint16_t u16(const ByteBuffer& data, std::size_t at) {
  require(at + 2 <= data.size(), "Offset outside the table");
  return (data.data()[at] << 8) | data.data()[at + 1];
}

std::uint32_t u32(const ByteBuffer& data, std::size_t at) {
  return (std::uint32_t{u16(data, at)} << 16) | u16(data, at + 2);
}

using Lookups = std::vector<SerializedLookup>;

Lookups makeLookups(std::initializer_list<std::size_t> counts) {
  Lookups lookups;
  for (auto count : counts) {
    const auto i = static_cast<std::uint16_t>(lookups.size());
    SerializedLookup lookup{"test", static_cast<std::uint16_t>(1 + i % 3), 0, std::nullopt, {}};
    if (i % 2) {
      lookup.flags = 0x10;
      lookup.markFilteringSet = i - 1;  // Including set zero.
    }
    for (std::size_t j = 0; j < count; ++j) {
      auto& payload = lookup.subtables.emplace_back();
      payload.writeU16(i);
      payload.writeU16(static_cast<std::uint16_t>(j));
      if (j % 2) payload.writeU16(0xffff);
    }
    lookups.push_back(std::move(lookup));
  }
  return lookups;
}

// Follow the emitted offsets independently of the writer's placement plan.
// Use a nonzero list origin and distinct, variable-sized payloads.
std::vector<std::size_t> verify(const Lookups& lookups, std::uint16_t extensionType) {
  ByteBuffer data;
  data.writeU32(0x12345678);
  const auto start = data.size();
  appendLookupList(data, extensionType, lookups);
  require(u32(data, 0) == 0x12345678, "Prefix overwritten");
  require(u16(data, start) == lookups.size(), "Wrong lookup count");
  std::vector<std::size_t> offsets;
  std::size_t expectedSize = start + 2 + 2 * lookups.size();
  for (std::size_t i = 0; i < lookups.size(); ++i) {
    const auto& lookup = lookups[i];
    const auto offset = u16(data, start + 2 + 2 * i);
    offsets.push_back(offset);
    const auto header = start + offset;
    require(u16(data, header) == extensionType, "Wrong extension type");
    require(u16(data, header + 2) == lookup.flags, "Wrong lookup flags");
    const auto count = u16(data, header + 4);
    require(count == lookup.subtables.size(), "Subtable count changed");
    expectedSize += 6 + 2 * count;
    if (lookup.markFilteringSet) {
      require(u16(data, header + 6 + 2 * count) == *lookup.markFilteringSet, "Wrong mark filtering set");
      expectedSize += 2;
    }
    for (std::size_t j = 0; j < count; ++j) {
      const auto record = header + u16(data, header + 6 + 2 * j);
      require(u16(data, record) == 1, "Invalid extension format");
      require(u16(data, record + 2) == lookup.type, "Wrong wrapped lookup type");
      const auto payload = record + u32(data, record + 4);
      require(u16(data, payload) == i && u16(data, payload + 2) == j, "Wrong lookup or subtable order");
      expectedSize += 8 + lookup.subtables[j].size();
    }
  }
  require(data.size() == expectedSize, "Unexpected LookupList size");
  return offsets;
}

void expectOverflow(const Lookups& lookups, const std::string& message) {
  ByteBuffer data;
  try {
    appendLookupList(data, 9, lookups);
  } catch (const std::runtime_error& e) {
    require(std::string(e.what()).find(message) != std::string::npos, "Unexpected error");
    require(data.empty(), "A rejected plan wrote partial data");
    return;
  }
  throw std::runtime_error("Expected overflow");
}
}  // namespace

int main() {
  try {
    verify({}, 7);
    const auto small = verify(makeLookups({2, 1, 0}), 9);
    require(small == std::vector<std::size_t>{8, 34, 52}, "Changed compact lookup layout");
    // No boundary between whole lookups fits. Some wrappers of lookup 1
    // must precede the last header, and others must follow it.
    verify(makeLookups({4000, 4000, 4000}), 7);
    // The last wrapper starts at 65528, even though it ends beyond Offset16.
    verify(makeLookups({6553}), 9);
    // Moving just one wrapper after the second header exceeds Offset16.
    const auto reversed = verify(makeLookups({6553, 1}), 9);
    require(reversed[1] < reversed[0], "Expected physical header reordering");
    verify(makeLookups({0, 6553, 0, 0}), 7);
    verify(makeLookups({1, 6551, 6551}), 7);
    expectOverflow(makeLookups({6554}), "Extension wrappers exceed Offset16 in lookup test");
    expectOverflow(makeLookups({65536}), "physical subtables");
    expectOverflow(makeLookups({5000, 5000, 5000}), "LookupList Offset16");
    expectOverflow(Lookups(8193), "LookupList Offset16");
    expectOverflow(Lookups(65536), "Too many lookups");
    std::cout << "LookupList layout and extension offsets passed\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
