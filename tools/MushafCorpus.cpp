#include "MushafCorpus.h"

#include <cctype>
#include <memory>
#include <stdexcept>
#include <sqlite3.h>
#include "Layout/MushafLayout.h"

namespace mushaf_tool {
using namespace digitalkhatt;
namespace {
TextString utf16(std::string_view text) {
  auto* buffer = hb_buffer_create();
  hb_buffer_add_utf8(buffer, text.data(), static_cast<int>(text.size()), 0, text.size());
  unsigned count = 0;
  auto* info = hb_buffer_get_glyph_infos(buffer, &count);
  TextString result;
  for (unsigned i = 0; i < count; ++i) {
    auto cp = info[i].codepoint;
    if (cp <= 0xffff)
      result.push_back(static_cast<char16_t>(cp));
    else {
      cp -= 0x10000;
      result.push_back(0xd800 + (cp >> 10));
      result.push_back(0xdc00 + (cp & 1023));
    }
  }
  hb_buffer_destroy(buffer);
  return result;
}
std::string textColumn(const std::string& layout) {
  if (layout.starts_with("indopak")) return "dk_indopak";
  return layout == "qpc_v1_layout" ? "dk_v1" : "dk_v2";
}
}  // namespace

std::vector<digitalkhatt::TextString> loadMushafCorpus(const std::string& database, const std::string& layout) {
  // The layout name is used as a quoted SQL identifier.
  for (char c : layout)
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') throw std::runtime_error("Invalid layout table name");
  sqlite3* raw = nullptr;
  if (sqlite3_open_v2(database.c_str(), &raw, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
    if (raw) sqlite3_close(raw);
    throw std::runtime_error("Cannot open Quran database");
  }
  std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, &sqlite3_close);
  sqlite3_busy_timeout(raw, 5000);
  const auto column = textColumn(layout);
  const std::string query = "SELECT l.page,l.line,l.type,w." + column + " FROM \"" + layout + "\" l"
      " LEFT JOIN words w ON l.type='ayah' AND l.range_start<=w.word_number_all"
      " AND l.range_end>=w.word_number_all ORDER BY l.page,l.line,w.word_number_all";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db.get(), query.c_str(), -1, &stmt, nullptr) != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db.get()));
  std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(stmt, &sqlite3_finalize);
  std::vector<MushafWordRow> rows;
  int step;
  const auto text = [&](int i) {
    const auto* value = sqlite3_column_text(stmt, i);
    return value ? std::string(reinterpret_cast<const char*>(value)) : std::string{};
  };
  while ((step = sqlite3_step(stmt)) == SQLITE_ROW) {
    rows.push_back({sqlite3_column_int(stmt, 0), sqlite3_column_int(stmt, 1), text(2), utf16(text(3))});
  }
  if (step != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db.get()));
  if (rows.empty() || rows.front().page != 1) throw std::runtime_error("Corpus must start at page 1");
  auto pages = assembleMushafText(rows, column);
  if (static_cast<int>(pages.size()) != rows.back().page) throw std::runtime_error("Corpus contains missing page numbers");
  return pages;
}

}  // namespace mushaf_tool
