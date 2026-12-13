// SPDX-License-Identifier: MIT
#pragma once

#include "digitalkhatt/core/ByteBuffer.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace digitalkhatt::ot {

struct SerializedLookup {
  std::string_view name;
  std::uint16_t type;
  std::uint16_t flags;
  std::optional<std::uint16_t> markFilteringSet;
  std::vector<ByteBuffer> subtables;

  std::size_t headerSize() const {
    return 6 + 2 * subtables.size() + (markFilteringSet ? 2 : 0);
  }
};

// The input order defines the indices used by features, contextual rules and JTST.
void appendLookupList(ByteBuffer& out, std::uint16_t extensionType,
                      std::span<const SerializedLookup> lookups);

}  // namespace digitalkhatt::ot
