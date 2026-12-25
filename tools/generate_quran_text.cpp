#include "MushafCorpus.h"
#include "Layout/MushafLayout.h"
#include "qurantext/quran.h"
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace fs = std::filesystem;

struct Corpus {
  std::vector<std::string> words, titles, basmalas;
};

namespace {
void usage() {
  std::cout <<
      "Usage: digitalkhatt_generate_quran_text [options]\n"
      "  --database PATH    Quran SQLite file (default: " DIGITALKHATT_QURAN_DATABASE ")\n"
      "  --column NAME      Text column of words (default: dk_v2)\n"
      "  --transform        Apply native word transformations (default)\n"
      "  --no-transform     Keep database words unchanged, including existing CGJs\n"
      "  -o, --output PATH  JSON corpus (default: quran_corpus.json)\n";
}

std::string exportCorpus(const std::string& database, const std::string& column, bool transform) {
  Corpus corpus;
  corpus.words = mushaf_tool::loadWords(database, column, transform);

  // Ask the same native assembler for the structural text, including
  // column-specific spellings and the two basmalas with a shadda.
  std::vector<digitalkhatt::MushafWordRow> headings;
  for (int i = 1; i <= static_cast<int>(surahNames.size()); ++i) {
    headings.push_back({i, 1, "surah_name", {}});
    headings.push_back({i, 2, "basmallah", {}});
  }
  for (const auto& page : digitalkhatt::assembleMushafText(headings, column)) {
    const auto lines = digitalkhatt::splitMushafLines(page);
    corpus.titles.push_back(mushaf_tool::utf8(lines.at(0)));
    corpus.basmalas.push_back(mushaf_tool::utf8(lines.at(1)));
  }
  std::string json;
  if (glz::write_json(corpus, json)) throw std::runtime_error("Cannot serialize corpus");
  return json;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    std::string database = DIGITALKHATT_QURAN_DATABASE;
    std::string column = "dk_v2";
    fs::path output = "quran_corpus.json";
    bool transform = true;
    for (int i = 1; i < argc; ++i) {
      const std::string_view arg = argv[i];
      auto value = [&]() {
        if (++i == argc || !*argv[i] || std::string_view(argv[i]).starts_with("--"))
          throw std::runtime_error("Missing value for " + std::string(arg));
        return argv[i];
      };
      if (arg == "--help" || arg == "-h") { usage(); return 0; }
      if (arg == "--database") database = value();
      else if (arg == "--column") column = value();
      else if (arg == "--transform") transform = true;
      else if (arg == "--no-transform") transform = false;
      else if (arg == "--output" || arg == "-o") output = value();
      else throw std::runtime_error("Unknown option: " + std::string(arg));
    }

    if (fs::exists(output) && fs::equivalent(database, output))
      throw std::runtime_error("Output must be different from the input database");
    const auto json = exportCorpus(database, column, transform);
    std::ofstream out(output, std::ios::binary);
    out << json << '\n';
    out.close();
    if (!out) throw std::runtime_error("Cannot write " + output.string());
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
