#include "digitalkhatt/pdf/MushafPdfWriter.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <unordered_map>
#include <hb-ot.h>
#include <glaze/glaze.hpp>
#include "Layout/GlyphVis.h"
#include "automedina/automedina.h"
#include "MPFont.h"
#include "PDFWriter.h"
#include "PDFPage.h"
#include "PDFRectangle.h"
#include "PDFFormXObject.h"
#include "PDFStream.h"
#include "PDFDocumentCopyingContext.h"
#include "PDFPageInput.h"
#include "PDFUsedFont.h"
#include "PageContentContext.h"
#include "XObjectContentContext.h"
#include "DictionaryContext.h"
#include "InputByteArrayStream.h"
#include "IByteWriterWithPosition.h"
#include "ObjectsContext.h"
#include "DocumentContextExtenderAdapter.h"
#include "PDFTextString.h"

namespace digitalkhatt::pdf {
namespace {
using PDFHummus::eSuccess;

// The font codes identify outlines. Use the separate source-text spans for extraction.
constexpr auto paintedText = "/Span << /ActualText ( ) >> BDC\nBT\n";

std::string readFile(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw std::runtime_error("Cannot read " + path.string());
  return {std::istreambuf_iterator<char>(in), {}};
}
std::filesystem::path labelFont() {
  for (const auto& p : {"/System/Library/Fonts/Supplemental/Arial.ttf", "/Library/Fonts/Arial.ttf",
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "C:/Windows/Fonts/arial.ttf"})
    if (std::filesystem::is_regular_file(p)) return p;
  return {};
}
std::string utf16Bytes(TextView text) {
  std::string out{"\xfe\xff", 2};
  for (char16_t c : text) { out += char(c >> 8); out += char(c & 255); }
  return out;
}
std::string actualText(TextView text) {
  std::ostringstream out;
  out << "/Span << /ActualText <FEFF" << std::hex << std::setfill('0');
  for (char16_t c : text) out << std::setw(4) << unsigned(c);
  out << "> >> BDC\n";
  return out.str();
}
double lineMatrixValue(double value) {
  char buffer[32];
  const auto written = std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::fixed, 4);
  if (written.ec == std::errc{}) std::from_chars(buffer, written.ptr, value);
  return value;
}

void writeGlyphCode(std::ostream& out, unsigned code) {
  constexpr char hex[] = "0123456789ABCDEF";
  out << '<' << hex[code >> 4] << hex[code & 15] << "> Tj\n";
}

ObjectIDType writeStream(ObjectsContext& objects, std::string_view contents) {
  const auto id = objects.GetInDirectObjectsRegistry().AllocateNewObjectID();
  objects.StartNewIndirectObject(id);
  auto* stream = objects.StartPDFStream(objects.StartDictionary(), true);
  stream->GetWriteStream()->Write(reinterpret_cast<const IOBasicTypes::Byte*>(contents.data()), contents.size());
  if (objects.EndPDFStream(stream) != eSuccess) throw std::runtime_error("Cannot write Mushaf PDF stream");
  return id;
}

// Keep the invisible text in the same line-sized boxes as the original search layer.
// Each PDF code maps directly to source text, including marks and CGJs. PDFKit
// can use the ToUnicode map even when it ignores ActualText on a text span.
class SearchableText {
 public:
  void draw(ObjectsContext& objects, PageContentContext* context, PDFPage* page,
            TextView source, double x, double y, double span) {
    if (source.empty()) return;

    std::ostringstream code;
    code << "q\n";
    if (source.size() <= maxCodeUnits) {
      drawRun(objects, page, code, source, x, y, span);
    } else {
      // Keep each hex token below the size accepted by Poppler's CMap reader.
      // ActualText preserves the whole line for readers that honor the span.
      code << actualText(source);
      const bool rtl = isRightToLeft(source);
      std::vector<TextView> runs;
      for (auto remaining = source; !remaining.empty();) {
        size_t end = std::min(maxCodeUnits, remaining.size());
        if (end < remaining.size()) {
          if (const auto space = remaining.rfind(u' ', end - 1);
              space != TextView::npos && space != 0) {
            end = space + 1;
          } else if (remaining[end - 1] >= 0xD800 && remaining[end - 1] <= 0xDBFF) {
            --end;
          }
        }
        runs.push_back(remaining.substr(0, end));
        remaining.remove_prefix(end);
      }
      if (rtl) std::reverse(runs.begin(), runs.end());
      for (const auto run : runs) {
        const double runWidth = span * static_cast<double>(run.size()) / source.size();
        drawRun(objects, page, code, run, x, y, runWidth);
        x += runWidth;
      }
      code << "EMC\n";
    }
    code << "Q\n";
    context->WriteFreeCode(code.str());
  }

  void finish(ObjectsContext& objects) const {
    for (const auto& font : fonts) {
      std::ostringstream cmap;
      cmap << "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n"
              "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
              "/CMapName /Mushaf-Search-" << font.id << " def\n/CMapType 2 def\n"
              "1 begincodespacerange\n<00> <FF>\nendcodespacerange\n";
      // CMaps allow at most 100 mappings in one bfchar block.
      for (size_t begin = 0; begin < font.text.size(); begin += 100) {
        const size_t end = std::min(begin + 100, font.text.size());
        cmap << end - begin << " beginbfchar\n";
        for (size_t i = begin; i < end; ++i) {
          cmap << '<' << std::hex << std::setfill('0') << std::setw(2) << i + firstCode << "> <";
          for (const auto unit : font.text[i]) cmap << std::setw(4) << static_cast<unsigned>(unit);
          cmap << ">\n" << std::dec;
        }
        cmap << "endbfchar\n";
      }
      cmap << "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n";
      const auto unicode = writeStream(objects, cmap.str());

      objects.StartNewIndirectObject(font.id);
      auto* dictionary = objects.StartDictionary();
      dictionary->WriteKey("Type"); objects.WriteName("Font");
      dictionary->WriteKey("Subtype"); objects.WriteName("Type1");
      dictionary->WriteKey("BaseFont"); objects.WriteName("Helvetica");
      dictionary->WriteKey("Encoding");
      auto* encoding = objects.StartDictionary();
      encoding->WriteKey("Type"); objects.WriteName("Encoding");
      encoding->WriteKey("Differences"); objects.StartArray();
      objects.WriteInteger(firstCode);
      for (size_t i = 0; i < font.text.size(); ++i) objects.WriteName("period");
      objects.EndArray(); objects.EndDictionary(encoding);
      dictionary->WriteKey("ToUnicode"); objects.WriteIndirectObjectReference(unicode);
      objects.EndDictionary(dictionary); objects.EndIndirectObject();
    }
  }

 private:
  static constexpr size_t firstCode = 32;
  static constexpr size_t maxCodeUnits = 63;
  struct Font {
    ObjectIDType id;
    std::vector<TextString> text;
  };
  std::vector<Font> fonts;

  static bool isRightToLeft(TextView source) {
    auto* unicode = hb_unicode_funcs_get_default();
    for (const auto character : source) {
      const auto script = hb_unicode_script(unicode, character);
      if (script != HB_SCRIPT_COMMON && script != HB_SCRIPT_INHERITED && script != HB_SCRIPT_UNKNOWN)
        return hb_script_get_horizontal_direction(script) == HB_DIRECTION_RTL;
    }
    return false;
  }

  void drawRun(ObjectsContext& objects, PDFPage* page, std::ostream& code,
               TextView source, double x, double y, double span) {
    if (fonts.empty() || fonts.back().text.size() == 256 - firstCode)
      fonts.push_back({objects.GetInDirectObjectsRegistry().AllocateNewObjectID(), {}});
    auto& font = fonts.back();
    const auto glyph = static_cast<unsigned>(font.text.size() + firstCode);
    font.text.emplace_back(source);
    const auto name = page->GetResourcesDictionary().AddFontMapping(font.id);
    code << "BT /" << name << " 10 Tf 3 Tr " << std::max(1.0, span / 2.78)
         << " 0 0 1 " << x << ' ' << y << " Tm ";
    writeGlyphCode(code, glyph);
    code << "ET\n";
  }
};

struct Type3Glyph {
  ObjectIDType font;
  unsigned code;
};

struct Type3GlyphProcedure {
  ObjectIDType stream;
  double width;
  PDFRectangle bounds;
};

struct Type3Font {
  ObjectIDType id = 0;
  std::vector<Type3GlyphProcedure> glyphs;
  bool usesAyahParts = false;
};

void includeBounds(PDFRectangle& bounds, const PDFRectangle& other, double x = 0, double y = 0) {
  bounds.LowerLeftX = std::min(bounds.LowerLeftX, other.LowerLeftX + x);
  bounds.LowerLeftY = std::min(bounds.LowerLeftY, other.LowerLeftY + y);
  bounds.UpperRightX = std::max(bounds.UpperRightX, other.UpperRightX + x);
  bounds.UpperRightY = std::max(bounds.UpperRightY, other.UpperRightY + y);
}

std::string procedureName(size_t index) {
  return "glyph" + std::to_string(index);
}

void writeType3Font(ObjectsContext& objects, const Type3Font& font, ObjectIDType ayahResources) {
  if (font.glyphs.empty()) return;

  objects.StartNewIndirectObject(font.id);
  auto* dictionary = objects.StartDictionary();
  dictionary->WriteKey("Type"); objects.WriteName("Font");
  dictionary->WriteKey("Subtype"); objects.WriteName("Type3");
  dictionary->WriteKey("FontMatrix"); objects.StartArray();
  for (double value : {0.001, 0.0, 0.0, 0.001, 0.0, 0.0}) objects.WriteDouble(value);
  objects.EndArray();

  auto bounds = font.glyphs.front().bounds;
  for (const auto& glyph : font.glyphs) includeBounds(bounds, glyph.bounds);
  dictionary->WriteKey("FontBBox"); objects.StartArray();
  for (double value : {bounds.LowerLeftX, bounds.LowerLeftY, bounds.UpperRightX, bounds.UpperRightY})
    objects.WriteDouble(value);
  objects.EndArray();

  dictionary->WriteKey("Encoding");
  auto* encoding = objects.StartDictionary();
  encoding->WriteKey("Type"); objects.WriteName("Encoding");
  encoding->WriteKey("Differences"); objects.StartArray(); objects.WriteInteger(0);
  for (size_t i = 0; i < font.glyphs.size(); ++i) objects.WriteName(procedureName(i));
  objects.EndArray(); objects.EndDictionary(encoding);

  dictionary->WriteKey("CharProcs");
  auto* procedures = objects.StartDictionary();
  for (size_t i = 0; i < font.glyphs.size(); ++i) {
    procedures->WriteKey(procedureName(i));
    objects.WriteIndirectObjectReference(font.glyphs[i].stream);
  }
  objects.EndDictionary(procedures);

  dictionary->WriteKey("FirstChar"); objects.WriteInteger(0);
  dictionary->WriteKey("LastChar"); objects.WriteInteger(font.glyphs.size() - 1);
  dictionary->WriteKey("Widths"); objects.StartArray();
  for (const auto& glyph : font.glyphs) objects.WriteDouble(glyph.width);
  objects.EndArray();

  dictionary->WriteKey("Resources");
  if (font.usesAyahParts) objects.WriteIndirectObjectReference(ayahResources);
  else objects.EndDictionary(objects.StartDictionary());
  objects.EndDictionary(dictionary);
  objects.EndIndirectObject();
}

std::string edgePath(const MPGraphic* body, const MPGraphic* end = nullptr) {
  std::ostringstream out;
  out << std::fixed << std::setprecision(3);
  for (auto* object = body; object != end; object = object->next) {
    if (object->type != mp_fill_code && object->type != mp_stroked_code) continue;
    auto* first = object->path;
    if (!first) continue;
    out << first->x_coord << ' ' << first->y_coord << " m\n";
    auto* p = first;
    do {
      auto* next = p->next;
      out << p->right_x << ' ' << p->right_y << ' ' << next->left_x << ' ' << next->left_y
          << ' ' << next->x_coord << ' ' << next->y_coord << " c\n";
      p = next;
    } while (p != first);
    if (first->data.types.left_type != mp_endpoint) out << "h\n";
  }
  return out.str();
}
std::string coloredEdges(const MPGraphic* body) {
  std::string foreground;
  std::ostringstream out;
  out << std::fixed << std::setprecision(6);
  for (auto* object = body; object; object = object->next) {
    if (object->type != mp_fill_code) continue;
    const auto* fill = object;
    // Generate this fill alone; colors are separated, while foreground paths
    // share a fill operation to preserve holes, as in the editor writer.
    const auto path = edgePath(fill, fill->next);
    if (fill->colorModel == mp_rgb_model) {
      const auto channel = [](double value) { return static_cast<int>(value * 255) / 255.0; };
      out << channel(fill->color.a_val) << ' ' << channel(fill->color.b_val) << ' '
          << channel(fill->color.c_val) << " rg\n" << path << "f\n";
    } else if (fill->colorModel == mp_no_model) {
      foreground += path;
    }
  }
  out << "0 0 0 rg\n" << foreground << "f\n";
  return out.str();
}

class CatalogExtender : public DocumentContextExtenderAdapter {
 public:
  ObjectIDType outlines, labels;
  CatalogExtender(ObjectIDType a, ObjectIDType b) : outlines(a), labels(b) {}
  PDFHummus::EStatusCode OnCatalogWrite(CatalogInformation*, DictionaryContext* dictionary,
      ObjectsContext* objects, PDFHummus::DocumentContext*) override {
    dictionary->WriteKey("Outlines"); objects->WriteIndirectObjectReference(outlines);
    dictionary->WriteKey("PageMode"); objects->WriteName("UseOutlines");
    dictionary->WriteKey("PageLabels"); objects->WriteIndirectObjectReference(labels);
    return eSuccess;
  }
};

// Drawing callbacks for the editor's bundled surah icon font, without QRawFont.
class IconPath {
 public:
  hb_draw_funcs_t* funcs = hb_draw_funcs_create();
  struct Draw { std::ostringstream out; double x = 0, y = 0; };
  IconPath() {
    hb_draw_funcs_set_move_to_func(funcs, [](hb_draw_funcs_t*, void* d, hb_draw_state_t*, float x, float y, void*) {
      auto& v = *static_cast<Draw*>(d); v.out << x << ' ' << y << " m\n"; v.x=x; v.y=y;
    }, nullptr, nullptr);
    hb_draw_funcs_set_line_to_func(funcs, [](hb_draw_funcs_t*, void* d, hb_draw_state_t*, float x, float y, void*) {
      auto& v = *static_cast<Draw*>(d); v.out << x << ' ' << y << " l\n"; v.x=x; v.y=y;
    }, nullptr, nullptr);
    hb_draw_funcs_set_quadratic_to_func(funcs, [](hb_draw_funcs_t*, void* d, hb_draw_state_t*, float cx, float cy, float x, float y, void*) {
      auto& v = *static_cast<Draw*>(d);
      v.out << v.x+(cx-v.x)*2/3 << ' ' << v.y+(cy-v.y)*2/3 << ' ' << x+(cx-x)*2/3 << ' ' << y+(cy-y)*2/3 << ' ' << x << ' ' << y << " c\n";
      v.x=x; v.y=y;
    }, nullptr, nullptr);
    hb_draw_funcs_set_cubic_to_func(funcs, [](hb_draw_funcs_t*, void* d, hb_draw_state_t*, float x1, float y1, float x2, float y2, float x, float y, void*) {
      auto& v = *static_cast<Draw*>(d); v.out << x1 << ' ' << y1 << ' ' << x2 << ' ' << y2 << ' ' << x << ' ' << y << " c\n"; v.x=x; v.y=y;
    }, nullptr, nullptr);
    hb_draw_funcs_set_close_path_func(funcs, [](hb_draw_funcs_t*, void* d, hb_draw_state_t*, void*) { static_cast<Draw*>(d)->out << "h\n"; }, nullptr, nullptr);
    hb_draw_funcs_make_immutable(funcs);
  }
  ~IconPath() { hb_draw_funcs_destroy(funcs); }
  std::string draw(hb_font_t* font, hb_codepoint_t glyph) {
    Draw d; d.out << std::fixed << std::setprecision(3);
    hb_font_draw_glyph(font, glyph, funcs, &d);
    return d.out.str() + "f\n";
  }
};
}  // namespace

struct MushafPdfWriter::Impl {
  OtLayout& layout;
  Options options;
  PDFWriter writer;
  bool started = false;
  double width, height, unit, insetX = 0, insetTop = 0;
  ObjectIDType frame = 0;
  SearchableText searchText;
  static constexpr size_t glyphsPerFont = 256;
  struct Icon { Type3Glyph glyph; double width; };
  struct AyahPart { ObjectIDType form = 0; PDFRectangle bounds; };
  std::vector<Type3Font> bodyFonts;
  Type3Font surahFont;
  std::unordered_map<const GlyphVis*, Type3Glyph> glyphs;
  std::unordered_map<int, Icon> icons;
  std::array<AyahPart, 11> ayahParts;
  ObjectIDType ayahResources = 0;
  std::map<std::string, int> surahCodes;
  hb_blob_t* iconBlob = nullptr;
  hb_face_t* iconFace = nullptr;
  hb_font_t* iconFont = nullptr;
  IconPath iconDraw;
  struct Bookmark { TextString title; ObjectIDType page; double y; };
  std::vector<Bookmark> bookmarks;
  std::optional<int> firstMushafPage;

  Impl(OtLayout& l, const Options& o) : layout(l), options(o),
      width(std::round(o.pageWidthMM * 72 / 25.4)), height(std::round(o.pageHeightMM * 72 / 25.4)),
      unit(72.0 / (4800 * (1 << OtLayout::SCALEBY))) {
    if (options.pageLayout) {
      options.pageLayout->matchBottomMarginToHeight();
      options.pageLayout->matchPaperAspectRatio();
      const auto& geometry = *options.pageLayout;
      geometry.validate();
      width = geometry.paperWidthMM * 72 / 25.4;
      height = geometry.paperHeightMM * 72 / 25.4;
      const double factor = 1 << OtLayout::SCALEBY;
      unit = std::min(width / (geometry.pageWidth * factor), height / (geometry.pageHeight * factor));
      insetX = (width - geometry.pageWidth * factor * unit) / 2;
      insetTop = (height - geometry.pageHeight * factor * unit) / 2;
      options.textWidth = geometry.textWidth() << OtLayout::SCALEBY;
      options.margin = geometry.leftMargin;
    }
    require(std::isfinite(width) && width > 0 && std::isfinite(height) && height > 0,
            "Invalid PDF page size");
  }
  ~Impl() {
    if (iconFont) hb_font_destroy(iconFont);
    if (iconFace) hb_face_destroy(iconFace);
    if (iconBlob) hb_blob_destroy(iconBlob);
  }
  static void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }

  ObjectIDType allocateObject() {
    return writer.GetObjectsContext().GetInDirectObjectsRegistry().AllocateNewObjectID();
  }

  Type3Glyph addGlyph(Type3Font& font, double advance, const PDFRectangle& bounds,
                      const std::string& drawing, bool paintsColor = false) {
    require(font.glyphs.size() < glyphsPerFont, "A Type 3 font cannot hold more than 256 glyphs");
    if (!font.id) font.id = allocateObject();

    std::ostringstream commands;
    commands << std::fixed << std::setprecision(6) << advance << " 0";
    if (paintsColor) {
      commands << " d0\n";
    } else {
      commands << ' ' << bounds.LowerLeftX << ' ' << bounds.LowerLeftY << ' '
               << bounds.UpperRightX << ' ' << bounds.UpperRightY << " d1\n";
    }
    commands << drawing;

    const auto streamId = writeStream(writer.GetObjectsContext(), commands.str());

    const auto code = static_cast<unsigned>(font.glyphs.size());
    font.glyphs.push_back({streamId, advance, bounds});
    return {font.id, code};
  }

  Icon icon(int code) {
    if (auto found = icons.find(code); found != icons.end()) return found->second;
    hb_codepoint_t glyph = 0;
    require(hb_font_get_nominal_glyph(iconFont, code, &glyph), "Missing surah icon");
    hb_glyph_extents_t ext{};
    require(hb_font_get_glyph_extents(iconFont, glyph, &ext), "Missing surah icon extents");
    const double width = ext.width, height = -ext.height;
    std::ostringstream drawing;
    drawing << "1 0 0 1 " << -ext.x_bearing << ' ' << -ext.y_bearing + height / 2 << " cm\n"
            << iconDraw.draw(iconFont, glyph);
    const auto entry = addGlyph(surahFont, width, PDFRectangle(0, -height / 2, width, height / 2), drawing.str());
    return icons.emplace(code, Icon{entry, width}).first->second;
  }

  const AyahPart& ayahPart(size_t index, GlyphVis& glyph) {
    auto& part = ayahParts[index];
    if (part.form) return part;

    auto* colored = index == 0 ? glyph.getColoredGlyph() : nullptr;
    const auto& box = colored ? colored->bbox : glyph.bbox;
    part.bounds = PDFRectangle(box.llx, box.lly, box.urx, box.ury);
    auto* form = writer.StartFormXObject(part.bounds);
    form->GetContentContext()->WriteFreeCode(index == 0
        ? coloredEdges(colored ? colored->mpPath() : glyph.mpPath())
        : edgePath(glyph.mpPath()) + "f\n");
    part.form = form->GetObjectID();
    require(writer.EndFormXObjectAndRelease(form) == eSuccess, "Cannot write ayah glyph component");
    return part;
  }

  Type3Glyph ayahGlyph(Type3Font& font, GlyphVis& glyph) {
    if (!ayahResources) ayahResources = allocateObject();
    font.usesAyahParts = true;

    auto& end = layout.glyphs.at("endofaya");
    const auto digits = std::to_string(glyph.charcode - Automedina::AyaNumberCode + 1);
    auto bounds = ayahPart(0, end).bounds;
    double total = 40 * (digits.size() - 1);
    for (char digit : digits) total += layout.getGlyph(1632 + digit - '0')->width;
    double x = static_cast<int>((end.width - total) / 2);

    std::ostringstream drawing;
    drawing << "/A0 Do\n";
    for (char digit : digits) {
      auto* digitGlyph = layout.getGlyph(1632 + digit - '0');
      const auto index = digit - '0' + 1;
      const int position = static_cast<int>(x);
      includeBounds(bounds, ayahPart(index, *digitGlyph).bounds, position, 120);
      drawing << "q\n1 0 0 1 " << position << " 120 cm\n/A" << index << " Do\nQ\n";
      x += digitGlyph->width + 40;
    }
    return addGlyph(font, end.width, bounds, drawing.str(), true);
  }

  void registerGlyph(GlyphVis& glyph) {
    if (glyphs.contains(&glyph)) return;
    if (bodyFonts.empty() || bodyFonts.back().glyphs.size() == glyphsPerFont)
      bodyFonts.emplace_back();
    auto& font = bodyFonts.back();

    if (glyph.isAyaNumber()) {
      glyphs.emplace(&glyph, ayahGlyph(font, glyph));
      return;
    }

    auto* colored = glyph.name.starts_with("endofaya") ? glyph.getColoredGlyph() : nullptr;
    const auto& box = colored ? colored->bbox : glyph.bbox;
    const bool paintsColor = colored || glyph.name == "endofaya";
    const auto drawing = paintsColor ? coloredEdges(colored ? colored->mpPath() : glyph.mpPath())
                                    : edgePath(glyph.mpPath()) + "f\n";
    glyphs.emplace(&glyph, addGlyph(font, glyph.width, PDFRectangle(box.llx, box.lly, box.urx, box.ury), drawing, paintsColor));
  }

  void writeAyahResources(ObjectsContext& objects) {
    if (!ayahResources) return;
    objects.StartNewIndirectObject(ayahResources);
    auto* resources = objects.StartDictionary();
    resources->WriteKey("XObject");
    auto* xobjects = objects.StartDictionary();
    for (size_t i = 0; i < ayahParts.size(); ++i) {
      if (ayahParts[i].form) {
        xobjects->WriteKey("A" + std::to_string(i));
        objects.WriteIndirectObjectReference(ayahParts[i].form);
      }
    }
    objects.EndDictionary(xobjects);
    objects.EndDictionary(resources);
    objects.EndIndirectObject();
  }

  void drawFrame(PageContentContext* ctx, PDFPage* page, double scale, double x, double y) {
    const auto name = page->GetResourcesDictionary().AddFormXObjectMapping(frame);
    ctx->WriteFreeCode("q\n");
    ctx->cm(scale,0,0,-scale,x,y);
    ctx->WriteFreeCode("/" + name + " Do\nQ\n");
  }
  void notice() {
    const auto fontFile = labelFont();
    require(!fontFile.empty(), "Cannot find a notice font; pass --no-notice or install Arial/DejaVuSans");
    auto* regular = writer.GetFontForFile(fontFile.string());
    auto boldFile = fontFile.parent_path() / "Arial Bold.ttf";
    auto* bold = writer.GetFontForFile(std::filesystem::is_regular_file(boldFile) ? boldFile.string() : fontFile.string());
    require(regular && bold, "Cannot load notice font");
    auto* page = new PDFPage(); page->SetMediaBox(PDFRectangle(0,0,width,height));
    auto* ctx = writer.StartPageContentContext(page);
    const auto title = bold->CalculateTextDimensions("Important Notice",16);
    double y = height-title.height-20;
    ctx->WriteText((width-title.width)/2,y,"Important Notice", AbstractContentContext::TextOptions(bold,16));
    y -= 10;
    const std::string url = "https://github.com/DigitalKhatt/oldmadinafont";
    PDFRectangle urlLinkBox;
    std::vector<std::string> lines = {
      "This mushaf is an experimental development version produced as part",
      "of the DigitalKhatt project and is not yet considered a final release.",
      "The text, typography, and layout are still undergoing review and refinement.",
      "Consequently, this edition may contain errors and may be updated periodically.",
      "For the latest version, updates, and corrections, or to report an issue,",
      "please consult the official project page:", url, ""};
    const auto now = std::time(nullptr); std::ostringstream date;
    date << "Generation Date: " << std::put_time(std::gmtime(&now), "%Y-%m-%d %H:%M:%S UTC"); lines.push_back(date.str());
    for (const auto& line : lines) {
      const auto bounds = regular->CalculateTextDimensions(line,6); y -= bounds.height+10;
      const double x = (width-bounds.width)/2;
      ctx->WriteText(x,y,line,AbstractContentContext::TextOptions(regular,6,AbstractContentContext::eRGB,line==url ? 0x0000ff : 0));
      if (line == url) urlLinkBox = PDFRectangle(x+bounds.xMin,y+bounds.yMin,x+bounds.xMax,y+bounds.yMax);
    }
    require(writer.EndPageContentContext(ctx) == eSuccess,"Cannot finish notice content");
    // Link annotations write indirect objects immediately. The compressed
    // page stream must be closed first, as in the GUI PDF writer.
    require(writer.AttachURLLinktoCurrentPage(url,urlLinkBox) == eSuccess,"Cannot write notice link");
    const auto result = writer.WritePageReleaseAndReturnPageID(page);
    require(result.first == eSuccess,"Cannot write notice page");
    bookmarks.push_back({u"Important Notice",result.second,height});
  }
  void start() {
    PDFCreationSettings settings(true,true);
    require(writer.StartPDF(options.output.string(), ePDFVersion17, LogConfiguration::DefaultLogConfiguration(), settings)==eSuccess,"Cannot start Mushaf PDF");
    started = true;
    auto& info = writer.GetDocumentContext().GetTrailerInformation().GetInfo();
    info.Title = PDFTextString(options.title); info.Author = PDFTextString("DigitalKhatt Project");
    info.Creator = PDFTextString(options.creator);
    if (!options.subject.empty()) info.Subject = PDFTextString(options.subject);
    if (!options.keywords.empty()) info.Keywords = PDFTextString(options.keywords);
    InputByteArrayStream frameStream;
    std::unique_ptr<PDFDocumentCopyingContext> copy;
    std::string surahCodesJson;
    if (options.bundledResources) {
      auto& assets = *options.bundledResources;
      frameStream.Assign(reinterpret_cast<IOBasicTypes::Byte*>(assets.surahFramePdf.data()),
                         assets.surahFramePdf.size());
      copy.reset(writer.CreatePDFCopyingContext(&frameStream));
      iconBlob = hb_blob_create(assets.surahIconFont.data(), assets.surahIconFont.size(),
                               HB_MEMORY_MODE_READONLY, nullptr, nullptr);
      surahCodesJson = assets.surahCodesJson;
    } else {
      copy.reset(writer.CreatePDFCopyingContext((options.resources / "images/surahframe.pdf").string()));
      iconBlob = hb_blob_create_from_file((options.resources / "fonts/icomoon.ttf").string().c_str());
      surahCodesJson = readFile(options.resources / "fonts/surahCodes.json");
    }
    require(bool(copy),"Cannot open bundled surah frame PDF");
    const auto copied = copy->CreateFormXObjectFromPDFPage(0,EPDFPageBox::ePDFPageBoxMediaBox);
    require(copied.first==eSuccess,"Cannot import surah frame"); frame = copied.second;
    iconFace = hb_face_create(iconBlob,0); iconFont = hb_font_create(iconFace);
    hb_ot_font_set_funcs(iconFont); hb_font_set_scale(iconFont,1024,1024);
    require(hb_face_get_glyph_count(iconFace)>0,"Cannot load surah icon font");
    require(!glz::read_json(surahCodes,surahCodesJson),"Cannot parse surah icon mapping");
    if (options.notice) notice();
  }
  void validatePage(const std::vector<LineLayoutInfo>& page, int pageNumber) const {
    if (options.pageLayout) {
      const auto& geometry = *options.pageLayout;
      const int lastBaseline = (geometry.pageHeight - geometry.bottomMargin) << OtLayout::SCALEBY;
      for (const auto& line : page)
        if (line.ystartposition > lastBaseline)
          throw std::runtime_error("Page " + std::to_string(pageNumber) +
              " exceeds the bottom margin; increase page height or reduce line spacing");
    }
  }
  void append(const std::vector<LineLayoutInfo>& page, const std::vector<TextString>& text,
      int pageNumber, int surahBeforePage) {
    require(started,"Mushaf writer is not open");
    validatePage(page, pageNumber);
    require(page.size() == text.size(), "The PDF layout and source text have different line counts");
    if (!firstMushafPage) firstMushafPage = pageNumber;
    // Glyph procedures are separate streams, so write them before opening the page stream.
    int surah = surahBeforePage;
    for (const auto& line : page) {
      if (line.type == LineType::Sura) {
        icon(surahCodes.at(std::to_string(++surah)));
        icon(0xe903);
      } else {
        for (const auto& glyph : line.glyphs) registerGlyph(*layout.getGlyph(glyph));
      }
    }
    auto* pdfPage = new PDFPage(); pdfPage->SetMediaBox(PDFRectangle(0,0,width,height));
    auto* ctx = writer.StartPageContentContext(pdfPage);
    ctx->cm(1,0,0,1,insetX,0);
    auto& objects = writer.GetObjectsContext();
    std::vector<std::pair<TextString,double>> newBookmarks;
    surah = surahBeforePage;
    double sajdaX=0, sajdaY=0; bool sajdaBegun=false;
    for (size_t l=0; l<page.size(); ++l) {
      const auto& line=page[l];
      if (line.type==LineType::Sura) {
        const double frameY = height-insetTop-(line.ystartposition-(1100<<OtLayout::SCALEBY))*unit;
        double frameWidth = width, frameX = 0;
        if (options.pageLayout) {
          // The SVG's visible frame spans 239 of its 256 units.
          frameWidth = options.textWidth * unit * 256 / 239;
          frameX = (options.margin << OtLayout::SCALEBY) * unit - frameWidth * 8.5 / 256;
        }
        drawFrame(ctx,pdfPage,frameWidth/256,frameX,frameY);
        const auto name = icons.at(surahCodes.at(std::to_string(++surah))), word = icons.at(0xe903);
        const double s=1.1;
        const double titleWidth = static_cast<int>(name.width*s)+100+static_cast<int>(word.width*s);
        const double x = options.pageLayout
            ? (options.margin << OtLayout::SCALEBY) + (options.textWidth-titleWidth)/2
            : static_cast<int>((17000-titleWidth)/2);
        const double y=height-insetTop-(line.ystartposition-300)*unit;
        ctx->WriteFreeCode("q\n");
        ctx->cm(unit*s,0,0,unit*s,x*unit,y);
        const auto fontName = pdfPage->GetResourcesDictionary().AddFontMapping(name.glyph.font);
        std::ostringstream title;
        title << paintedText << '/' << fontName << " 1000 Tf\n";
        writeGlyphCode(title, name.glyph.code);
        title << (static_cast<int>(name.width*s)+100)/s << " 0 Td ";
        writeGlyphCode(title, word.glyph.code);
        title << "ET\nEMC\nQ\n";
        ctx->WriteFreeCode(title.str());
        searchText.draw(objects, ctx, pdfPage, text.at(l), x*unit, y, (name.width+word.width)*s*unit);
        const auto number = std::to_string(surah);
        newBookmarks.emplace_back(text.at(l)+u" ("+TextString(number.begin(),number.end())+u")",frameY);
        continue;
      }
      // Keep the precision and operation order used by the editor's PDF text
      // matrices. Apply the font-unit conversion once, before scaling the line.
      const double lineScale = lineMatrixValue(line.horizontalScale());
      const double fontSize = lineMatrixValue(line.fontSize);
      const int right=options.textWidth+(options.margin<<OtLayout::SCALEBY)-line.xstartposition;
      const double baseline=height-insetTop-line.ystartposition*unit;
      searchText.draw(objects, ctx, pdfPage, text.at(l),
          (right-line.currentLineWidth*lineScale)*unit, baseline,
          line.currentLineWidth*lineScale*unit);
      ctx->WriteFreeCode("q\n");
      ctx->cm(unit,0,0,unit,0,height-insetTop);
      std::ostringstream body;
      body << paintedText << std::fixed << std::setprecision(4)
           << lineScale << " 0 0 " << fontSize << ' ' << right << ' ' << -line.ystartposition << " Tm\n";
      std::int64_t x=0, lastX=0, lastY=0;
      double priorX=right;
      ObjectIDType currentFont=0;
      unsigned currentColor=0;
      std::optional<double> sajdaEnd;
      for (const auto& positioned:line.glyphs) {
        x -= positioned.x_advance;
        const auto glyph = glyphs.at(layout.getGlyph(positioned));
        const auto placedX=x+positioned.x_offset;
        const auto placedY=positioned.y_offset;
        const double renderedX=right+placedX*lineScale;
        if (positioned.beginsajda) { sajdaX=priorX; sajdaY=baseline; sajdaBegun=true; }
        else if (positioned.endsajda && sajdaBegun) { sajdaEnd=renderedX; sajdaBegun=false; }
        priorX=renderedX;
        if (positioned.color != currentColor) {
          currentColor = positioned.color;
          body << ((currentColor>>24)&255)/255.0 << ' ' << ((currentColor>>16)&255)/255.0
               << ' ' << ((currentColor>>8)&255)/255.0 << " rg\n";
        }
        if (glyph.font != currentFont) {
          currentFont = glyph.font;
          const auto name = pdfPage->GetResourcesDictionary().AddFontMapping(currentFont);
          body << '/' << name << " 1000 Tf\n";
        }
        body << placedX-lastX << ' ' << placedY-lastY << " Td ";
        writeGlyphCode(body, glyph.code);
        lastX = placedX;
        lastY = placedY;
      }
      body << "ET\nEMC\nQ\n";
      ctx->WriteFreeCode(body.str());
      if (sajdaEnd) {
        const auto begin = static_cast<int>(sajdaY == baseline ? sajdaX : right);
        const auto end = static_cast<int>(*sajdaEnd);
        const double y = baseline + (1100<<OtLayout::SCALEBY)*unit;
        std::ostringstream commands;
        commands << "q\n0 0 0 RG\n" << (50<<OtLayout::SCALEBY)*unit << " w\n"
                 << begin*unit << ' ' << y << " m\n" << end*unit << ' ' << y << " l\nS\nQ\n";
        ctx->WriteFreeCode(commands.str());
      }
    }
    writer.EndPageContentContext(ctx);
    const auto result=writer.WritePageReleaseAndReturnPageID(pdfPage);
    require(result.first==eSuccess,"Cannot write Mushaf page");
    for (auto& [title,y]:newBookmarks) bookmarks.push_back({std::move(title),result.second,y});
  }
  void finish() {
    auto& objects=writer.GetObjectsContext();
    searchText.finish(objects);
    writeAyahResources(objects);
    writeType3Font(objects, surahFont, ayahResources);
    for (const auto& font : bodyFonts) writeType3Font(objects, font, ayahResources);
    auto allocate=[&] { return objects.GetInDirectObjectsRegistry().AllocateNewObjectID(); };
    const auto root=allocate(), labels=allocate();
    std::vector<ObjectIDType> ids; for (size_t i=0;i<bookmarks.size();++i) ids.push_back(allocate());
    objects.StartNewIndirectObject(root); auto* d=objects.StartDictionary();
    d->WriteKey("Type"); objects.WriteName("Outlines");
    if (!ids.empty()) {
      d->WriteKey("First"); objects.WriteIndirectObjectReference(ids.front()); d->WriteKey("Last"); objects.WriteIndirectObjectReference(ids.back());
      d->WriteKey("Count"); objects.WriteInteger(ids.size());
    }
    objects.EndDictionary(d); objects.EndIndirectObject();
    for (size_t i=0;i<ids.size();++i) {
      objects.StartNewIndirectObject(ids[i]); d=objects.StartDictionary();
      d->WriteKey("Title"); d->WriteHexStringValue(utf16Bytes(bookmarks[i].title));
      d->WriteKey("Parent"); objects.WriteIndirectObjectReference(root);
      if (i) { d->WriteKey("Prev"); objects.WriteIndirectObjectReference(ids[i-1]); }
      if (i+1<ids.size()) { d->WriteKey("Next"); objects.WriteIndirectObjectReference(ids[i+1]); }
      d->WriteKey("Dest"); objects.StartArray(); objects.WriteIndirectObjectReference(bookmarks[i].page);
      objects.WriteName("XYZ"); objects.WriteInteger(0); objects.WriteDouble(bookmarks[i].y); objects.WriteInteger(0); objects.EndArray();
      objects.EndDictionary(d); objects.EndIndirectObject();
    }
    objects.StartNewIndirectObject(labels); d=objects.StartDictionary(); d->WriteKey("Nums"); objects.StartArray();
    const auto label=[&](int index,const char* style,int start) {
      objects.WriteInteger(index); auto* v=objects.StartDictionary(); v->WriteKey("S"); objects.WriteName(style); v->WriteKey("St"); objects.WriteInteger(start); objects.EndDictionary(v);
    };
    if (options.notice) label(0,"r",1);
    label(options.notice?1:0,"D",firstMushafPage.value_or(1));
    objects.EndArray(); objects.EndDictionary(d); objects.EndIndirectObject();
    writer.GetDocumentContext().AddDocumentContextExtender(new CatalogExtender(root,labels));
    require(writer.EndPDF()==eSuccess,"Cannot finalize Mushaf PDF"); started=false;
  }
};

MushafPdfWriter::MushafPdfWriter(OtLayout& layout,const Options& options) : impl_(std::make_unique<Impl>(layout,options)) {}
MushafPdfWriter::~MushafPdfWriter() = default;
void MushafPdfWriter::validatePages(const LayoutPageList& pages) const {
  for (size_t i = 0; i < pages.size(); ++i) impl_->validatePage(pages[i], static_cast<int>(i + 1));
}
void MushafPdfWriter::start() { impl_->start(); }
void MushafPdfWriter::appendPage(const std::vector<LineLayoutInfo>& page,const std::vector<TextString>& text,int number,int surahBefore) { impl_->append(page,text,number,surahBefore); }
void MushafPdfWriter::finish() { impl_->finish(); }
}  // namespace digitalkhatt::pdf
