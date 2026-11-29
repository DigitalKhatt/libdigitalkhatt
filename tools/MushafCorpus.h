#pragma once

#include <string>
#include <vector>
#include "digitalkhatt/core/digitalkahtt_types.h"

namespace mushaf_tool {
std::vector<digitalkhatt::TextString> loadMushafCorpus(const std::string& database, const std::string& layout);
}
