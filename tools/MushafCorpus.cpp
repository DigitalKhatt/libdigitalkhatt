#include "MushafCorpus.h"

#include <cctype>
#include <memory>
#include <stdexcept>
#include <utility>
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

std::string identifier(const std::string& name) {
  if (name.empty()) throw std::runtime_error("Expected a non-empty SQL identifier");
  for (unsigned char c : name)
    if (!std::isalnum(c) && c != '_') throw std::runtime_error("Invalid SQL identifier: " + name);
  return "\"" + name + "\"";
}
template<class Visitor>
void queryRows(const std::string& database, const std::string& query, Visitor visit) {
  sqlite3* raw = nullptr;
  if (sqlite3_open_v2(database.c_str(), &raw, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
    if (raw) sqlite3_close(raw);
    throw std::runtime_error("Cannot open Quran database: " + database);
  }
  std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, &sqlite3_close);
  sqlite3_busy_timeout(raw, 5000);
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db.get(), query.c_str(), -1, &stmt, nullptr) != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db.get()));
  std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(stmt, &sqlite3_finalize);
  int step;
  const auto text = [&](int i) {
    const auto* value = sqlite3_column_text(stmt, i);
    return value ? std::string(reinterpret_cast<const char*>(value), sqlite3_column_bytes(stmt, i)) : std::string{};
  };
  while ((step = sqlite3_step(stmt)) == SQLITE_ROW) visit(stmt, text);
  if (step != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db.get()));
}
}  // namespace

std::vector<std::string> loadWords(const std::string& database, const std::string& column, bool transformWords) {
  std::vector<std::string> words;
  queryRows(database, "SELECT word_number_all,w." + identifier(column) + " FROM words w ORDER BY word_number_all",
            [&](sqlite3_stmt* stmt, const auto& text) {
    if (sqlite3_column_int64(stmt, 0) != static_cast<sqlite3_int64>(words.size() + 1) ||
        sqlite3_column_type(stmt, 1) != SQLITE_TEXT || !sqlite3_column_bytes(stmt, 1))
      throw std::runtime_error("Missing or invalid " + column + " word " + std::to_string(words.size() + 1));
    auto word = text(1);
    if (transformWords) {
      auto normalized = utf16(word);
      normalizeMushafWord(normalized, column);
      word = utf8(normalized);
    }
    words.push_back(std::move(word));
  });
  if (words.empty()) throw std::runtime_error("Empty words table");
  return words;
}

std::string utf8(TextView text) {
  std::string result;
  for (size_t i = 0; i < text.size(); ++i) {
    uint32_t c = text[i];
    if (c >= 0xd800 && c <= 0xdbff && i+1<text.size()) c = 0x10000+((c-0xd800)<<10)+(text[++i]-0xdc00);
    if (c<128) result += char(c);
    else if (c<2048) { result += char(0xc0|(c>>6)); result += char(0x80|(c&63)); }
    else if (c<65536) { result += char(0xe0|(c>>12)); result += char(0x80|((c>>6)&63)); result += char(0x80|(c&63)); }
    else { result += char(0xf0|(c>>18)); result += char(0x80|((c>>12)&63)); result += char(0x80|((c>>6)&63)); result += char(0x80|(c&63)); }
  }
  return result;
}

std::vector<digitalkhatt::TextString> loadMushafCorpus(const std::string& database,
    const std::string& layout) {
  const auto column = textColumn(layout);
  const std::string query = "SELECT l.page,l.line,l.type,w." + column + " FROM " + identifier(layout) + " l"
      " LEFT JOIN words w ON l.type='ayah' AND l.range_start<=w.word_number_all"
      " AND l.range_end>=w.word_number_all ORDER BY l.page,l.line,w.word_number_all";
  std::vector<MushafWordRow> rows;
  queryRows(database, query, [&](sqlite3_stmt* stmt, const auto& text) {
    rows.push_back({sqlite3_column_int(stmt, 0), sqlite3_column_int(stmt, 1), text(2), utf16(text(3))});
  });
  if (rows.empty() || rows.front().page != 1) throw std::runtime_error("Corpus must start at page 1");
  auto pages = assembleMushafText(rows, column);
  if (static_cast<int>(pages.size()) != rows.back().page) throw std::runtime_error("Corpus contains missing page numbers");
  return pages;
}

}  // namespace mushaf_tool
