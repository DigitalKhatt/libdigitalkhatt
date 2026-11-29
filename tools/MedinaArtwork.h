#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "digitalkhatt/core/digitalkahtt_types.h"

struct sqlite3;

namespace medina_artwork {

// The catalog stores original artwork in raster coordinates (y increasing down).
struct Path {
  std::string d, fillRule;
  std::string fill = "#231f20";
};
struct Word {
  std::string id, utf8;
  digitalkhatt::TextString text;
  double left, right;
};
struct Line {
  std::vector<Word> words;
  double left = 0, right = 0, baseline = 0;
  bool hasBaseline = false;
};

class Catalog {
 public:
  explicit Catalog(const std::filesystem::path& file);
  const Line* line(int page, int number) const;
  std::vector<Path> outlines(int page, int number) const;
  double ordinaryLineWidth = 0;

 private:
  std::shared_ptr<sqlite3> db_;
  std::map<std::pair<int, int>, Line> lines_;
};

// Comparison keys only. Always shape the original corpus string.
std::string alignment(const digitalkhatt::TextString& text, const Line* art);
bool sameLexicalWord(const digitalkhatt::TextString& text, const Word& art);
}  // namespace medina_artwork
