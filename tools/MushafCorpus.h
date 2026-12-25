#pragma once

#include <string>
#include <vector>
#include "digitalkhatt/core/digitalkahtt_types.h"

namespace mushaf_tool {
std::string utf8(digitalkhatt::TextView text);
// One element per word_number_all, including verse markers. Never split on
// spaces, since a transformed word can itself contain a space.
std::vector<std::string> loadWords(const std::string& database,
    const std::string& column, bool transformWords);
std::vector<digitalkhatt::TextString> loadMushafCorpus(const std::string& database,
    const std::string& layout);
}
