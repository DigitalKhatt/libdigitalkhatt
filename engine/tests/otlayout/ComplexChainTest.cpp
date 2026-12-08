// SPDX-License-Identifier: MIT
#include "MPFont.h"
#include "Layout/ComplexChainSubtable.h"
#include "Layout/Lookup.h"
#include "Layout/OtLayout.h"
#include "digitalkhatt/project/GlyphSources.h"
#include <hb-ot.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>

namespace fs = std::filesystem;
namespace {
using digitalkhatt::opentype::ChainAction;
using digitalkhatt::opentype::ClassNode;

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
    test("wind", {b,b,m,b,b,mark,m}, {b,b,m,x,b,mark,m});
    test("wind", {b,b,m,b,b}, {x,b,m,b,b});
    test("wind", {b,b,m,h}, {x,b,m,changed});
    test("uniq", {i,w,m,b,b,m,f}, {i,w,m,x,b,m,f});
    test("site", {h,m,b,m,f}, {changed,m,x,m,f});
    test("site", {h,m,b,b,m,f}, {h,m,b,b,m,f});
    test("last", {i,w,b,m,b,mark,b,f}, {i,w,b,m,b,mark,x,f});
    test("last", {i,b,b,f}, {i,b,b,f});
    test("last", {i,w,b,b}, {i,w,b,b});
    test("last", {i,w,b,f,i,w,b,f}, {i,w,x,f,i,w,x,f});

    auto complexTable = [&](const char* name) -> const ComplexChainSubtable& {
      auto* lookup = layout.lookups.at(layout.lookupsIndexByName.at(name));
      return dynamic_cast<const ComplexChainSubtable&>(*lookup->subtables.at(0));
    };
    const auto& unique = complexTable("unique.site");
    for (const auto& node : unique.ChainNode)
      for (const auto& action : node.ChainAction)
        if (action.lookup == ChainAction::Restart)
          throw std::runtime_error("The unique site has no caret and needs no restart");
    if (complexTable("penultimate").ChainNode.size() != 4 || complexTable("repeated.site").backupNode.size() != 2)
      throw std::runtime_error("Expected a four-node sliding window and one glyph of replay backup");

    // These two rules recognize the same words. Only the position of the
    // chosen B differs. Check every medial string through length seven.
    for (unsigned length = 0; length <= 7; ++length) {
      for (unsigned bits = 0; bits < (1u << length); ++bits) {
        std::vector<const char*> word{i, w};
        size_t firstBeh = 0, lastBeh = 0;
        for (unsigned k = 0; k < length; ++k) {
          if (bits & (1u << k)) {
            lastBeh = word.size();
            if (!firstBeh) firstBeh = lastBeh;
            word.push_back(b);
          } else word.push_back(m);
        }
        word.push_back(f);
        auto first = word, last = word;
        if (firstBeh) { first[firstBeh] = x; last[lastBeh] = x; }
        check(layout, font.get(), "uniq", word, first);
        check(layout, font.get(), "last", word, last);
      }
    }

    // After each complete group, B is both a possible final target and the
    // first glyph of another group. An independent scanner chooses the last
    // complete match, then resumes after the B that received the lookup.
    auto nested = [&](const std::string& word, bool withTail = false) {
      auto glyph = [&](char c) {
        switch (c) {
          case 'A': return a; case 'B': return b; case 'C': return m;
          case 'D': return w; case 'F': return f; case 'H': return h; default: return "space";
        }
      };
      std::vector<const char*> input;
      for (char c : word) input.push_back(glyph(c));
      auto expected = input;
      for (size_t start = 0; start < word.size();) {
        size_t p = start, target = std::string::npos;
        while (p < word.size()) {
          while (p < word.size() && word[p] == 'A') ++p;
          if (p == word.size() || word[p++] != 'B') break;
          while (p < word.size() && word[p] == 'C') ++p;
          while (p < word.size() && word[p] == 'D') ++p;
          if (word.compare(p, 2, "FF")) break;
          p += 2;
          if (p < word.size() && word[p] == 'B') {
            size_t tail = p + 1;
            while (tail < word.size() && word[tail] == 'C') ++tail;
            if (!withTail || (tail < word.size() && word[tail] == 'H')) target = p;
          }
        }
        if (target == std::string::npos) ++start;
        else { expected[target] = x; start = target + 1; }
      }
      check(layout, font.get(), withTail ? "ntal" : "nest", input, expected);
    };
    for (unsigned length = 0; length <= 10; ++length) {
      for (unsigned bits = 0; bits < (1u << length); ++bits) {
        std::string word(length, 'F');
        for (unsigned j = 0; j < length; ++j) if (bits & (1u << j)) word[j] = 'B';
        nested(word);
        nested(word + "CH", true);
      }
    }
    nested("AABCCDFFBFFBCDDFFB");
    nested("BFFB-ABCCDFB-BFFB");
    nested("BFFB" + std::string(300, 'C') + std::string(260, 'D') + "FFB");
    std::string repeatedGroups;
    for (unsigned i = 0; i < 256; ++i) repeatedGroups += "BFF";
    nested(repeatedGroups + "B");
    nested(repeatedGroups + "BCCH", true);
    for (auto left : {"BFF", "ABFF", "BCCFF", "BCDDFF"})
      for (auto right : {"BFF", "AABFF", "BCDFF", "BDFF"}) {
        std::string groups = std::string(left) + right;
        nested(groups + "B");
        nested(groups + "BCCH", true);
      }
    test("nest", {b,f,mark,f,b,mark,f,f,b}, {b,f,mark,f,b,mark,f,f,x});
    test("ntal", {b,f,f,b,m,m,h}, {b,f,f,x,m,m,h});
    test("ntal", {b,f,f,b,f,f,b,m,mark,m,h}, {b,f,f,b,f,f,x,m,mark,m,h});
    test("ntal", {b,f,f,b,f,f,b,m,mark,m}, {b,f,f,b,f,f,b,m,mark,m});
    std::vector<const char*> longTail{a,b,f,f,b,f,f,b};
    longTail.insert(longTail.end(), 300, m);
    longTail.push_back(h);
    auto tailTarget = longTail;
    tailTarget[7] = x;
    check(layout, font.get(), "ntal", longTail, tailTarget);
    test("nctx", {b,f,f,b,h}, {b,f,f,b,changed});
    test("nctx", {a,b,f,f,b,f,f,b,h}, {a,b,f,f,b,f,f,x,h});
    test("nbak", {b,f,f,b,f,f,b}, {b,f,f,b,f,f,x});
    std::vector<const char*> backed(12, a);
    backed.insert(backed.end(), {h,b,f,f,b,f,f,b});
    auto backedExpected = backed;
    backedExpected[12] = changed;
    backedExpected.back() = x;
    check(layout, font.get(), "nbak", backed, backedExpected);
    test("ntag", {a,m,w,b,f,f,m,b,f,f,b,f,f,h}, {a,m,w,x,f,f,m,x,f,f,x,f,f,h});
    test("ntag", {b,f,f,b,f,h}, {b,f,f,b,f,h});
    test("gext", {a,b,a,b,a,b,h}, {a,b,a,b,a,x,h});

    // Follow the actual emitted table for B₀ F F B₁ F F B₂. Its winning
    // chain must restart immediately before B₁ and execute no nested calls.
    const auto& groups = complexTable("nested.groups");
    unsigned nodeIndex = groups.backupNode.front(), actionid = 0, offset = 0;
    std::map<unsigned, unsigned> resume;
    std::set<unsigned> calls;
    for (auto name : {b,f,f,b,f,f,b}) {
      auto classIndex = groups.ClassDef.at(layout.glyphCodePerName.at(name));
      const auto& transitions = groups.ChainNode[nodeIndex].ClassNode;
      auto transition = std::find_if(transitions.begin(), transitions.end(), [&](const ClassNode& entry) {
        return entry.classIndex == classIndex || entry.classIndex == ClassNode::DefaultClass;
      });
      if (transition == transitions.end()) throw std::runtime_error("Missing transition in the grouped rule");
      nodeIndex = transition->chainNode;
      const auto& node = groups.ChainNode[nodeIndex];
      if (node.actionid) actionid = node.actionid;
      for (const auto& action : node.ChainAction) {
        if (action.lookup == ChainAction::Restart) resume[action.chainid] = offset + 1 - action.distance;
        else calls.insert(action.chainid);
      }
      ++offset;
    }
    if (!resume.contains(actionid) || resume.at(actionid) != 3 || calls.contains(actionid))
      throw std::runtime_error("The emitted chain did not restart after the first complete group");

    std::vector<const char*> manyBehs(513, b);
    auto penultimate = manyBehs;
    penultimate[penultimate.size() - 2] = x;
    check(layout, font.get(), "plst", manyBehs, penultimate);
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
    rejects("complex-chain-earlier-site.fea", "winning path can select an earlier lookup site");
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
