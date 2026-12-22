#include "MedinaArtwork.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <hb.h>
#include <sqlite3.h>
#include <zlib.h>
#include <glaze/glaze.hpp>
#include <stdexcept>

namespace medina_artwork {
struct Ayah {
  int line = 0;
  std::optional<int> marker;
};
struct PageArt {
  std::vector<Path> paint;
  std::vector<Ayah> ayahs;
};
struct Vectors {
  std::map<std::string, Path> paths;
  PageArt pageArt;
};

namespace {
using digitalkhatt::TextString;
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
Statement query(sqlite3* db, const char* sql) {
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    throw std::runtime_error(sqlite3_errmsg(db));
  return {stmt, sqlite3_finalize};
}
bool next(sqlite3_stmt* stmt) {
  const int step = sqlite3_step(stmt);
  if (step == SQLITE_ROW) return true;
  if (step == SQLITE_DONE) return false;
  throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(stmt)));
}

std::string inflateVectors(sqlite3_stmt* stmt) {
  z_stream stream{};
  stream.next_in = static_cast<Bytef*>(const_cast<void*>(sqlite3_column_blob(stmt, 0)));
  stream.avail_in = sqlite3_column_bytes(stmt, 0);
  if (inflateInit(&stream) != Z_OK) throw std::runtime_error("Cannot initialize catalog decompression");
  struct End {
    z_stream* stream;
    ~End() { inflateEnd(stream); }
  } end{&stream};
  std::string output;
  std::array<Bytef, 65536> buffer;
  int status;
  do {
    stream.next_out = buffer.data();
    stream.avail_out = buffer.size();
    status = inflate(&stream, Z_NO_FLUSH);
    output.append(reinterpret_cast<const char*>(buffer.data()), buffer.size() - stream.avail_out);
  } while (status == Z_OK);
  if (status != Z_STREAM_END) throw std::runtime_error("Invalid compressed catalog artwork");
  return output;
}

// Compare bases and digits within each word. Preserve hamza when it is an
// independent letter. The two transcripts encode seats and recitation marks differently.
TextString wordKey(const TextString& word) {
  TextString key;
  auto* unicode = hb_unicode_funcs_get_default();
  for (hb_codepoint_t cp : word) {
    hb_codepoint_t base, mark;
    while (hb_unicode_decompose(unicode, cp, &base, &mark)) cp = base;
    if (cp == 0x671) cp = 0x627;
    auto category = hb_unicode_general_category(unicode, cp);
    if (category == HB_UNICODE_GENERAL_CATEGORY_OTHER_LETTER ||
        category == HB_UNICODE_GENERAL_CATEGORY_DECIMAL_NUMBER) key.push_back(cp);
  }
  return key;
}
}  // namespace

Catalog::Catalog(const std::filesystem::path& file) {
  sqlite3* raw = nullptr;
  const int status = sqlite3_open_v2(file.string().c_str(), &raw, SQLITE_OPEN_READONLY, nullptr);
  db_.reset(raw, sqlite3_close);
  if (status != SQLITE_OK) throw std::runtime_error("Cannot open the Medina catalog at " + file.string());
  sqlite3_busy_timeout(raw, 5000);
  auto coordinates = query(raw, "SELECT CAST(substr(page_id,5) AS INTEGER),pdf_to_raster FROM catalog_coordinates");
  while (next(coordinates.get())) {
    const auto page = sqlite3_column_int(coordinates.get(), 0);
    const auto* json = reinterpret_cast<const char*>(sqlite3_column_text(coordinates.get(), 1));
    std::array<double, 6> transform{};
    if (!json || glz::read_json(transform, std::string_view(json)) ||
        !std::ranges::all_of(transform, [](double value) { return std::isfinite(value); }) ||
        transform[1] != 0 || transform[2] != 0 || transform[0] <= 0 || transform[3] <= 0)
      throw std::runtime_error("Expected an axis-aligned PDF-to-raster transform for page " + std::to_string(page));
    scales_.emplace(page, PageScale{FontUnitsPerPdfPoint / transform[0], FontUnitsPerPdfPoint / transform[3]});
  }
  auto words = query(raw,
                     "SELECT CAST(substr(page_id,5) AS INTEGER),line,text,x,x+w,id "
                     "FROM words ORDER BY page_id,line,ordinal");
  while (next(words.get())) {
    auto& row = lines_[{sqlite3_column_int(words.get(), 0), sqlite3_column_int(words.get(), 1)}];
    const double left = sqlite3_column_double(words.get(), 3), right = sqlite3_column_double(words.get(), 4);
    row.left = row.words.empty() ? left : std::min(row.left, left);
    row.right = row.words.empty() ? right : std::max(row.right, right);
    const auto* chars = static_cast<const char16_t*>(sqlite3_column_text16(words.get(), 2));
    if (!chars) throw std::runtime_error("Missing catalog word transcript");
    TextString text(chars, sqlite3_column_bytes16(words.get(), 2) / sizeof(char16_t));
    const auto* utf8 = reinterpret_cast<const char*>(sqlite3_column_text(words.get(), 2));
    const auto* id = reinterpret_cast<const char*>(sqlite3_column_text(words.get(), 5));
    row.words.push_back({id, utf8, std::move(text), left, right});
  }
  auto baselines = query(raw,
                         "SELECT CAST(substr(s.page_id,5) AS INTEGER),w.line,avg(s.baseline) "
                         "FROM catalog_subwords s JOIN words w ON w.id=s.word_id WHERE s.baseline IS NOT NULL GROUP BY s.page_id,w.line");
  while (next(baselines.get())) {
    auto& row = lines_.at({sqlite3_column_int(baselines.get(), 0), sqlite3_column_int(baselines.get(), 1)});
    row.baseline = sqlite3_column_double(baselines.get(), 2);
    row.hasBaseline = true;
  }
  // The independent font reconstruction reports the ordinary artwork line span.
  // Outer ayah numerals omit the surrounding ornament in their word bounds.
  std::vector<double> widths;
  auto isDigit = [](char16_t c) { return c >= u'٠' && c <= u'٩'; };
  for (const auto& [key, row] : lines_)
    if (key.first > 2 && !row.words.front().text.empty() && !row.words.back().text.empty() &&
        !isDigit(row.words.front().text.front()) && !isDigit(row.words.back().text.front()) && row.right > row.left)
      widths.push_back(row.right - row.left);
  if (widths.empty()) throw std::runtime_error("No ordinary lines in the catalog");
  std::sort(widths.begin(), widths.end());
  ordinaryLineWidth = (widths[(widths.size() - 1) / 2] + widths[widths.size() / 2]) / 2;
}

PageScale Catalog::scale(int page) const {
  auto it = scales_.find(page);
  if (it == scales_.end())
    throw std::runtime_error("Missing PDF-to-raster transform for page " + std::to_string(page));
  return it->second;
}

const Line* Catalog::line(int page, int number) const {
  auto it = lines_.find({page, number});
  return it == lines_.end() ? nullptr : &it->second;
}

std::vector<Path> Catalog::outlines(int page, int number) const {
  auto stmt = query(db_.get(),
                    "SELECT a.vectors FROM catalog_page_art a JOIN pages p USING(page_id) "
                    "JOIN catalog_pages c USING(page_id) WHERE a.page_id=printf('page%03d',?) AND a.source_sha=p.source_sha AND a.report_sha=c.report_sha");
  sqlite3_bind_int(stmt.get(), 1, page);
  if (!next(stmt.get())) throw std::runtime_error("Original vector artwork unavailable for page " + std::to_string(page));
  const std::string json = inflateVectors(stmt.get());
  Vectors v;
  if (auto error = glz::read<glz::opts{.error_on_unknown_keys = false}>(v, json))
    throw std::runtime_error(glz::format_error(error, json));
  std::vector<Path> paths;
  for (const auto& ayah : v.pageArt.ayahs)
    if (ayah.line == number && ayah.marker) paths.push_back(std::move(v.pageArt.paint.at(*ayah.marker)));
  // Original whole-word paths include the ayah numerals. Keep their layering
  // above the separately painted ornament and bypass inferred letter cuts.
  const auto prefix = "l" + std::to_string(number) + "-w";
  auto it = v.paths.lower_bound(prefix);
  const size_t markers = paths.size();
  while (it != v.paths.end() && it->first.starts_with(prefix)) {
    paths.push_back(std::move(it->second));
    ++it;
  }
  if (paths.size() == markers) throw std::runtime_error("No original word outlines for selected line");
  return paths;
}

std::string alignment(const TextString& text, const Line* art) {
  if (!art || !art->hasBaseline) return "missing";
  std::vector<TextString> corpus, artwork;
  auto append = [](auto& result, const TextString& word) {
    auto key = wordKey(word);
    if (!key.empty()) result.push_back(std::move(key));
  };
  for (size_t start = 0; start < text.size();) {
    const auto end = text.find(u' ', start);
    append(corpus, text.substr(start, end - start));
    if (end == TextString::npos) break;
    start = end + 1;
  }
  for (const auto& word : art->words) append(artwork, word.text);
  if (corpus == artwork) return "base-words";
  TextString left, right;
  for (const auto& word : corpus) left += word;
  for (const auto& word : artwork) right += word;
  return left == right ? "word-boundary" : "line-text";
}

bool alignLineBreak(TextString& first, TextString& second, const Line* firstArt, const Line* secondArt) {
  if (!firstArt || !secondArt || !firstArt->hasBaseline || !secondArt->hasBaseline) return false;
  const size_t words = 1 + std::count(first.begin(), first.end(), u' ');
  const size_t expected = firstArt->words.size();
  if (words + 1 != expected && expected + 1 != words) return false;
  if (alignment(first, firstArt) != "line-text" || alignment(second, secondArt) != "line-text") return false;

  // Move only the separator. Keep the corpus spelling, marks and CGJs intact.
  const TextString joined = first + u' ' + second;
  const size_t split = words < expected ? joined.find(u' ', first.size() + 1) : first.rfind(u' ');
  if (split == TextString::npos) return false;
  auto left = joined.substr(0, split);
  auto right = joined.substr(split + 1);
  if (alignment(left, firstArt) != "base-words" || alignment(right, secondArt) != "base-words") return false;
  first = std::move(left);
  second = std::move(right);
  return true;
}

bool sameLexicalWord(const TextString& text, const Word& art) {
  const auto key = wordKey(text);
  return !key.empty() && !(key.front() >= u'٠' && key.front() <= u'٩') && key == wordKey(art.text);
}
}  // namespace medina_artwork
