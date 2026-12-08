// SPDX-License-Identifier: MIT
#include "MPFont.h"
#include "Layout/OtLayout.h"
#include "digitalkhatt/project/GlyphSources.h"
#include <hb-ot.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>

namespace fs = std::filesystem;
namespace {
std::string read(const fs::path& path) {
  std::ifstream stream(path);
  if (!stream) throw std::runtime_error("Cannot open " + path.string());
  return {std::istreambuf_iterator<char>(stream), {}};
}

// Keep the regular hb_shape pipeline, while letting a test specify the exact
// glyph stream presented to GSUB, including pre-shaped Arabic joining forms.
constexpr hb_codepoint_t privateBase = 0xf0000;
hb_bool_t nominal(hb_font_t*, void*, hb_codepoint_t unicode, hb_codepoint_t* glyph, void*) {
  if (unicode < privateBase || unicode - privateBase > UINT16_MAX) return false;
  *glyph = unicode - privateBase;
  return true;
}
using Names = std::initializer_list<const char*>;

template <class Sequence>
void check(const OtLayout& layout, hb_font_t* font, const char* tag, const Sequence& input, const Sequence& expected) {
  std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)> buffer(hb_buffer_create(), hb_buffer_destroy);
  unsigned cluster = 0;
  for (auto name : input) hb_buffer_add(buffer.get(), privateBase + layout.glyphCodePerName.at(name), cluster++);
  hb_buffer_set_content_type(buffer.get(), HB_BUFFER_CONTENT_TYPE_UNICODE);
  hb_buffer_set_direction(buffer.get(), HB_DIRECTION_RTL);
  hb_buffer_set_script(buffer.get(), HB_SCRIPT_ARABIC);
  hb_feature_t feature{hb_tag_from_string(tag, -1), 1, 0, HB_FEATURE_GLOBAL_END};
  const char* shapers[] = {"ot", nullptr};
  if (!hb_shape_full(font, buffer.get(), &feature, 1, shapers))
    throw std::runtime_error(std::string(tag) + " failed to shape");
  unsigned length = 0;
  auto* info = hb_buffer_get_glyph_infos(buffer.get(), &length);
  if (length != expected.size()) throw std::runtime_error(std::string(tag) + " changed the glyph count");
  unsigned i = 0;
  for (auto name : expected) {
    const auto& glyph = info[length - 1 - i];
    if (glyph.codepoint != layout.glyphCodePerName.at(name) || glyph.cluster != i)
      throw std::runtime_error(std::string(tag) + " glyph " + std::to_string(i) + ": expected " +
                               name + ", got " + layout.glyphNamePerCode.at(glyph.codepoint));
    ++i;
  }
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  try {
    auto project = fs::absolute(argv[1]);
    const fs::path resources{DIGITALKHATT_METAFONT_RESOURCES};
    MPFont mp;
    mp.initialize("MPGUI:=1;" + read(resources / "mfplain.mp") + read(resources / "mpost.mp") +
                      read(resources / "vmf.mp") + read(project), project);
    digitalkhatt::project::ProjectGlyphSources::load(project).registerWith(mp);
    OtLayout layout(&mp, true, true);
    layout.useNormAxisValues = false;
    layout.loadLookupFile(argv[2]);
    std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)> parent(layout.createFont(1), hb_font_destroy);
    std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)> font(hb_font_create_sub_font(parent.get()), hb_font_destroy);
    auto* funcs = hb_font_funcs_create();
    hb_font_funcs_set_nominal_glyph_func(funcs, nominal, nullptr, nullptr);
    hb_font_set_funcs(font.get(), funcs, nullptr, nullptr);
    hb_font_funcs_destroy(funcs);

    const char *a = "alef.isol", *w = "waw.isol", *h = "heh.isol", *changed = "heh.init", *twice = "heh.medi";
    const char *mark = "fatha", *i = "behshape.init", *b = "behshape.medi", *x = "behshape.medi.expa";
    const char *m = "meem.medi", *f = "meem.fina";
    auto test = [&](const char* tag, Names in, Names out) { check(layout, font.get(), tag, in, out); };
    test("bkst", {h}, {h});
    test("bkst", {w,h}, {w,h});
    test("bkst", {w,a,h}, {w,a,h});
    test("bkst", {a,mark,w,mark,h}, {a,mark,w,mark,changed});
    test("bkcm", {w,h}, {w,changed});
    test("bkcm", {"space",w,h}, {"space",w,changed});
    test("bkcm", {a,w,h}, {a,w,changed});
    test("twop", {h,h}, {twice,twice});
    test("plst", {b}, {b});
    test("plst", {b,b}, {x,b});
    test("plst", {b,b,mark,b}, {b,x,mark,b});
    test("intr", {i,b,b,m,b,b,mark,b,m,f}, {i,b,b,m,b,x,mark,x,m,f});
    test("intr", {b,b,m,f}, {b,b,m,f});
    test("intr", {i,b,b}, {i,b,b});
    test("prio", {h}, {changed});
    test("prio", {h,w}, {twice,w});
    test("ordr", {h}, {twice});
    test("elig", {a,h,w}, {a,mark,changed});
    test("alts", {h,m,w}, {changed,m,w});
    test("alts", {h,m,"space"}, {h,m,"space"});
    std::vector<const char*> longWord(258, m);
    longWord.front() = h;
    longWord.back() = a;
    auto expected = longWord;
    expected.front() = twice;
    check(layout, font.get(), "alts", longWord, expected);
    std::vector<const char*> history(255, a);
    history.back() = h;
    check(layout, font.get(), "hist", history, history);
    history.insert(history.begin(), a);
    expected = history;
    expected.back() = changed;
    check(layout, font.get(), "hist", history, expected);

    auto* face = hb_font_get_face(font.get());
    const unsigned strict = layout.gsublookupsIndexByName.at("strict.backup");
    const hb_codepoint_t heh = layout.glyphCodePerName.at(h);
    if (hb_ot_layout_lookup_would_substitute(face, strict, &heh, 1, true) ||
        !hb_ot_layout_lookup_would_substitute(face, strict, &heh, 1, false))
      throw std::runtime_error("The lookup query must honor the caller's backtrack policy");

    auto rejects = [&](const char* file, const char* diagnostic) {
      OtLayout invalid(&mp, true, true);
      try {
        invalid.loadLookupFile((fs::path(argv[2]).parent_path() / file).string());
        invalid.getGSUB();
      } catch (const std::runtime_error& error) {
        if (std::string(error.what()).find(diagnostic) != std::string::npos) return;
        throw;
      }
      throw std::runtime_error(std::string(file) + " compiled unexpectedly");
    };
    rejects("complex-chain-unbounded.fea", "backtrack must have a finite maximum");
    rejects("complex-chain-length-change.fea", "require a single or alternate substitution");
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
