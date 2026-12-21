#pragma once

#define PCRE2_CODE_UNIT_WIDTH 16
#include <pcre2.h>

#include <string_view>

namespace digitalkhatt {

// pcre2_match falls back automatically when compilation is unavailable.
// A compiled pattern that exhausts its JIT stack needs an explicit retry.
inline int matchUtf16(const pcre2_code* code, std::u16string_view text,
                      PCRE2_SIZE offset, pcre2_match_data* data) {
  const auto match = [&](uint32_t options) {
    return pcre2_match(code, reinterpret_cast<PCRE2_SPTR>(text.data()),
                       text.size(), offset, options, data, nullptr);
  };
  const int result = match(0);
  return result == PCRE2_ERROR_JIT_STACKLIMIT ? match(PCRE2_NO_JIT) : result;
}

}  // namespace digitalkhatt
