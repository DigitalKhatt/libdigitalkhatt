// SPDX-License-Identifier: MIT
#include "MPFont.h"
#include "FeaParser/ComplexChainOptions.h"
#include "FeaParser/ComplexChainTDFA.h"
#include "FeaParser/driver.h"
#include "FeaParser/feaast.h"
#include "Layout/ComplexChainSubtable.h"
#include "Layout/Lookup.h"
#include "Layout/OtLayout.h"
#include "digitalkhatt/project/GlyphSources.h"
#include <hb-ot.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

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
using LookupCalls = std::vector<std::pair<unsigned, unsigned>>; // GSUB index and input cluster.

hb_bool_t recordCall(hb_font_t*, void*, hb_substitution_context_t* context, void* data) {
  const auto* glyphs = hb_buffer_get_glyph_infos(context->buffer, nullptr);
  static_cast<LookupCalls*>(data)->emplace_back(context->lookup_index, glyphs[context->curr].cluster);
  return false;
}

void recompileRegisterFixtures(OtLayout& layout, const fs::path& features, std::string_view mode) {
  using namespace feayy::complex_chain;
  CompilerOptions options{OutputFormat::Draft};
  if (mode == "eager") options = {OutputFormat::Draft, false, false, false, Lookahead::Off};
  else if (mode == "lookahead") options.lookahead = Lookahead::On;
  else if (mode != "selective") throw std::runtime_error("Unknown register test mode");
  RegisterMetrics metrics;
  options.metrics = &metrics;
  feayy::FeaContext context(&layout);
  feayy::Driver driver(context);
  if (!driver.parse_file(features.string())) throw std::runtime_error("Cannot parse register fixtures");
  std::vector<const char*> names{"interior", "earlier.site", "earlier.neutral", "competing.replays",
                                 "nested.tail", "tail.window", "tail.priority", "winning.restart", "winning.priority"};
  // The unframed earlier-beh rule needs one glyph of lookahead for replay.
  if (mode != "eager") names.push_back("unframed");
  for (auto name : names) {
    auto* lookup = layout.lookups.at(layout.lookupsIndexByName.at(name));
    for (auto* stmt : context.lookups.at(name)->getStmts()) {
      auto* block = dynamic_cast<feayy::TableDefinition*>(stmt);
      if (!block || block->name != "complex") continue;
      auto table = std::make_unique<ComplexChainSubtable>(lookup);
      table->name = name;
      block->complexPass().compileComplexChain(layout, *table, options);
      if (!metrics.rules) throw std::runtime_error(std::string(name) + " bypassed register determinization");
      delete std::exchange(lookup->subtables.at(0), table.release());
    }
  }
}

void installMixedFormats(OtLayout& layout, const fs::path& features) {
  using namespace feayy::complex_chain;
  feayy::FeaContext context(&layout);
  feayy::Driver driver(context);
  if (!driver.parse_file(features.string())) throw std::runtime_error("Cannot parse mixed format fixture");
  auto* lookup = layout.lookups.at(layout.lookupsIndexByName.at("mixed.formats"));
  unsigned index = 0;
  for (auto* stmt : context.lookups.at(lookup->name)->getStmts()) {
    auto* block = dynamic_cast<feayy::TableDefinition*>(stmt);
    if (!block || block->name != "complex") continue;
    auto table = std::make_unique<ComplexChainSubtable>(lookup);
    table->name = lookup->name;
    block->complexPass().compileComplexChain(layout, *table, CompilerOptions{checkedOutputFormat(index + 1)});
    delete std::exchange(lookup->subtables.at(index++), table.release());
  }
  if (index != 3) throw std::runtime_error("Expected three complex passes");
}

template <class Sequence>
auto makeBuffer(const OtLayout& layout, const Sequence& input) {
  std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)> buffer(hb_buffer_create(), hb_buffer_destroy);
  unsigned cluster = 0;
  for (auto name : input) hb_buffer_add(buffer.get(), privateBase + layout.glyphCodePerName.at(name), cluster++);
  hb_buffer_set_content_type(buffer.get(), HB_BUFFER_CONTENT_TYPE_UNICODE);
  hb_buffer_set_direction(buffer.get(), HB_DIRECTION_RTL);
  hb_buffer_set_script(buffer.get(), HB_SCRIPT_ARABIC);
  return buffer;
}

template <class Sequence>
std::vector<hb_codepoint_t> shape(const OtLayout& layout, hb_font_t* font, const char* tag, const Sequence& input,
                                  std::span<const hb_feature_t> features = {},
                                  std::vector<hb_glyph_flags_t>* flags = nullptr) {
  auto buffer = makeBuffer(layout, input);
  hb_feature_t feature;
  if (features.empty()) {
    if (!hb_feature_from_string(tag, -1, &feature)) throw std::runtime_error(std::string("Invalid feature ") + tag);
    features = {&feature, 1};
  }
  const char* shapers[] = {"ot", nullptr};
  if (!hb_shape_full(font, buffer.get(), features.data(), features.size(), shapers))
    throw std::runtime_error(std::string(tag) + " failed to shape");
  unsigned length = 0;
  auto* info = hb_buffer_get_glyph_infos(buffer.get(), &length);
  if (length != input.size()) throw std::runtime_error(std::string(tag) + " changed the glyph count");
  std::vector<hb_codepoint_t> result(length);
  if (flags) flags->resize(length);
  for (unsigned i = 0; i < length; ++i) {
    const auto& glyph = info[length - 1 - i];
    if (glyph.cluster != i) throw std::runtime_error(std::string(tag) + " changed a cluster");
    result[i] = glyph.codepoint;
    if (flags) (*flags)[i] = hb_glyph_info_get_glyph_flags(&glyph);
  }
  return result;
}

template <class Sequence>
void check(const OtLayout& layout, hb_font_t* font, const char* tag, const Sequence& input, const Sequence& expected) {
  const auto result = shape(layout, font, tag, input);
  if (result.size() != expected.size()) throw std::runtime_error(std::string(tag) + " unexpected glyph count");
  unsigned i = 0;
  for (auto name : expected) {
    if (result[i] != layout.glyphCodePerName.at(name))
      throw std::runtime_error(std::string(tag) + " glyph " + std::to_string(i) + ": expected " +
                               name + ", got " + layout.glyphNamePerCode.at(result[i]));
    ++i;
  }
}

// Every mask on this word should give exactly the substitutions produced by
// feeding its contiguous enabled spans to the same lookup as separate buffers.
void checkFeatureRanges(const OtLayout& layout, hb_font_t* font, const char* tag, Names names) {
  std::span word{names.begin(), names.size()};
  const hb_tag_t feature = hb_tag_from_string(tag, -1);
  for (unsigned mask = 0; mask < (1u << word.size()); ++mask) {
    std::vector<hb_feature_t> ranges{{feature, 0, 0, HB_FEATURE_GLOBAL_END}};
    std::vector<hb_codepoint_t> expected;
    for (unsigned j = 0; j < word.size();) {
      if (!(mask & (1u << j))) {
        expected.push_back(layout.glyphCodePerName.at(word[j++]));
        continue;
      }
      const unsigned first = j++;
      while (j < word.size() && (mask & (1u << j))) ++j;
      ranges.push_back({feature, 1, first, j});
      const auto slice = shape(layout, font, tag, word.subspan(first, j - first));
      expected.insert(expected.end(), slice.begin(), slice.end());
    }
    if (shape(layout, font, tag, word, ranges) != expected)
      throw std::runtime_error(std::string(tag) + " disagrees with separate spans for mask " + std::to_string(mask));
  }
}

// The feature compiler currently fills the scalar slots on every incoming edge.
// Install a legal sparse program to exercise the optimizer through HarfBuzz.
void installSparseRegisterFixture(OtLayout& layout) {
  using namespace feayy::complex_chain;
  auto* lookup = layout.lookups.at(layout.lookupsIndexByName.at("sparse.positions"));
  auto& table = dynamic_cast<ComplexChainSubtable&>(*lookup->subtables.at(0));
  table.ClassDef = {{layout.glyphCodePerName.at("behshape.medi"), 1},
                    {layout.glyphCodePerName.at("meem.medi"), 2},
                    {layout.glyphCodePerName.at("heh.isol"), 3}};
  table.lookupNames = {"observe.first", "observe.second"};
  Machine machine;
  machine.positions = 4;
  machine.entry = {0};
  machine.nodes = {{0, {{1, 1, 1}, {2, 1, 2}}}, {1, {{3, 2, 3}}}, {2, {}}};
  // B writes only r0, M only r1. H makes a second copy of r0. Both finals
  // and the H transition read r3, which has never been set.
  machine.programs = {{}, {{Machine::SetPosition, 0, 0}}, {{Machine::SetPosition, 1, 0}},
                      {{Machine::CopyPosition, 0, 0}, {Machine::CopyPosition, 1, 1},
                       {Machine::CopyPosition, 2, 0}, {Machine::CopyPosition, 3, 3}}};
  machine.finals = {{}, {Machine::None, {{0, 0}, {1, 1}, {1, 3}}},
                    {Machine::None, {{0, 0}, {1, 1}, {0, 2}, {1, 3}}}};
  coalescePositions(machine);
  if (machine.positions >= 4) throw std::runtime_error("Identical copies of r0 should share a position");
  table.registers = std::move(machine);
}

void checkTdfaCalls(const OtLayout& layout, hb_font_t* font, LookupCalls& observed) {
  const unsigned first = layout.gsublookupsIndexByName.at("observe.first");
  const unsigned second = layout.gsublookupsIndexByName.at("observe.second");
  const char *i = "behshape.init", *b = "behshape.medi", *m = "meem.medi", *f = "meem.fina";
  const char *a = "alef.isol", *w = "waw.isol", *h = "heh.isol";
  auto expect = [&](const char* tag, const std::vector<const char*>& input, const LookupCalls& calls) {
    observed.clear();
    shape(layout, font, tag, input);
    if (observed != calls) {
      const size_t k = std::mismatch(observed.begin(), observed.end(), calls.begin(), calls.end()).first - observed.begin();
      throw std::runtime_error(std::string(tag) + " differs at callback " + std::to_string(k) +
                               " (expected " + std::to_string(calls.size()) + ", got " + std::to_string(observed.size()) + ")");
    }
  };
  // The two paths enter the same state before H with different target assignments.
  expect("rshr", {w,b,h}, {{first,1},{second,1}});
  expect("rshr", {b,m,h}, {{first,0},{second,1}});
  // The register-only fixture installs a hand-written sparse register program.
  if (layout.complexChainFormat == feayy::complex_chain::OutputFormat::Registers) {
    expect("rspr", {b}, {{first,0}});
    expect("rspr", {m}, {{second,0}});
    expect("rspr", {b,h}, {{first,0},{first,0}});
    expect("rspr", {m,h}, {{second,0}});
  }
  expect("rord", {i,b,"fatha",b,f}, {{first,1},{second,1},{first,3},{second,3}});
  expect("rord", {i,b,b}, {});
  expect("rord[0:3]", {i,b,b,f}, {});
  // The third B starts another iteration, but only the first two finish.
  expect("rord", {i,b,w,b,a,b}, {{first,1},{second,1},{second,3}});
  expect("rord", {i,b,a,b,w,b}, {{second,1},{first,3},{second,3}});
  // A longer scalar winner supersedes the accepting history at W.
  expect("rord", {i,b,w,f}, {{second,3}});
  expect("rord", {i,b,b,m,f}, {{first,1},{first,2},{second,3},{second,3}});
  std::vector<const char*> repeated{i};
  LookupCalls history;
  for (unsigned at = 1; at <= 512; ++at) {
    repeated.push_back(b);
    history.emplace_back(first, at);
    history.emplace_back(second, at);
  }
  expect("rord", repeated, {});
  repeated.push_back(f);
  expect("rord", repeated, history);

  // The last B supplies the caret. The nested M call runs again on ordinary resume.
  expect("rcrt", {i,b,b,b,m,h,f}, {{second,4},{second,4}});
  expect("rcrt", {i,b,b,b,m,h}, {{first,1},{first,2},{first,3},{second,4}});
  expect("rcrt", {i,b,w,w,m,f}, {{second,4},{second,2},{second,3},{second,4}});
  expect("rcrt", {i,w,w,m,f}, {{second,3}});

  std::vector<const char*> word{a,b,m};
  LookupCalls calls;
  for (unsigned j = 0; j < 2048; ++j) {
    calls.emplace_back(second, word.size());
    word.push_back(h);
  }
  expect("rprg", word, calls);
  word.push_back(f);
  calls.insert(calls.begin(), {first,1});
  expect("rprg", word, calls);

  // Changing B makes the second visit to M terminate. Both visits must call.
  expect("rbwd", {a,m,b}, {{second,1},{first,2},{second,1}});
  expect("rbwd[1:3]", {a,m,b}, {{second,1}});
}

void checkRewindFailure(const OtLayout& layout, hb_font_t* font, LookupCalls& observed) {
  const Names input{"heh.isol", "alef.isol", "meem.medi", "behshape.medi", "heh.isol"};
  const LookupCalls committed{{layout.gsublookupsIndexByName.at("observe.second"), 0}};
  const hb_feature_t loop{HB_TAG('r','l','o','p'), 1, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END};
  const char* shapers[] = {"ot", nullptr};
  auto buffer = makeBuffer(layout, input);
  auto expectFailure = [&](const char* api, hb_bool_t result) {
    if (result || hb_buffer_allocation_successful(buffer.get()))
      throw std::runtime_error(std::string(api) + " reported success for a nonterminating rewind");
    if (observed != committed)
      throw std::runtime_error(std::string(api) + " must commit only the callback before the rewind");
  };
  observed.clear();
  expectFailure("hb_shape_full", hb_shape_full(font, buffer.get(), &loop, 1, shapers));

  buffer = makeBuffer(layout, input);
  hb_segment_properties_t props;
  hb_buffer_get_segment_properties(buffer.get(), &props);
  std::unique_ptr<hb_shape_plan_t, decltype(&hb_shape_plan_destroy)> plan(
      hb_shape_plan_create(hb_font_get_face(font), &props, &loop, 1, shapers), hb_shape_plan_destroy);
  observed.clear();
  expectFailure("hb_shape_plan_execute", hb_shape_plan_execute(plan.get(), font, buffer.get(), &loop, 1));
}
}  // namespace

static void checkComplexPositioning(OtLayout& layout, const fs::path& features) {
  using feayy::complex_chain::OutputFormat;
  for (auto format : {OutputFormat::Draft, OutputFormat::Registers, OutputFormat::Backlinks}) {
    layout.complexChainFormat = format;
    layout.loadLookupFile(features.string());
    std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)> parent(layout.createFont(1), hb_font_destroy);
    std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)> font(hb_font_create_sub_font(parent.get()), hb_font_destroy);
    auto* funcs = hb_font_funcs_create();
    hb_font_funcs_set_nominal_glyph_func(funcs, nominal, nullptr, nullptr);
    hb_font_set_funcs(font.get(), funcs, nullptr, nullptr);
    hb_font_funcs_destroy(funcs);
    auto positions = [&](const char* spec, Names text) {
      auto b = makeBuffer(layout, text);
      hb_feature_t f;
      const char* shapers[] = {"ot", nullptr};
      if (!hb_feature_from_string(spec, -1, &f) || !hb_shape_full(font.get(), b.get(), &f, 1, shapers))
        throw std::runtime_error(std::string("GPOS shaping failed: ") + spec);
      unsigned length;
      auto* infos = hb_buffer_get_glyph_infos(b.get(), &length);
      auto* pos = hb_buffer_get_glyph_positions(b.get(), nullptr);
      std::vector<std::array<int64_t,6>> result;
      for (unsigned i = 0; i < length; ++i)
        result.push_back({infos[i].codepoint, infos[i].cluster, pos[i].x_advance, pos[i].y_advance,
                          pos[i].x_offset, pos[i].y_offset});
      return result;
    };
    auto compare = [&](const char* complex, const char* classic, Names text) {
      auto expected = positions(classic, text);
      if (expected == positions("pxot=0", text) || positions(complex, text) != expected)
        throw std::runtime_error(std::string("GPOS mismatch for ") + complex + " in format " + std::to_string(int(format)));
    };
    const char *a = "alef.isol", *w = "waw.isol", *m = "meem.isol";
    compare("pxcm", "pxot", {a,w,m,a,"fatha",w,m});
    compare("pxcm[3:7]", "pxot[3:7]", {a,w,m,a,"fatha",w,m});
    compare("pncm", "pnot", {w,a,a,w,a});
    compare("pccm", "pcot", {w,a,a,w,a});
    compare("pmcm", "pmot", {a,"fatha",w,a,"fatha"});
    compare("prcm", "prot", {w,a,a,a});
    if (!layout.gposlookupsIndexByName.contains("complex.position") ||
        !layout.gposlookupsIndexByName.contains("position.caret") ||
        layout.gsublookupsIndexByName.contains("complex.position"))
      throw std::runtime_error("complex positioning index is in the wrong layout table");
  }
  layout.setExtended(false);
  layout.loadLookupFile(features.string());
  layout.getGPOS();
  if (!layout.gposlookupsIndexByName.contains("classic.calls.complex") ||
      layout.gposlookupsIndexByName.contains("inner.complex"))
    throw std::runtime_error("standard GPOS retained an action on an omitted complex lookup");
  layout.setExtended(true);
  auto checkRejected = [&](const char* filename, std::string_view diagnostic) {
    try {
      layout.loadLookupFile((features.parent_path()/filename).string());
    } catch (const std::runtime_error& error) {
      if (std::string_view(error.what()).find(diagnostic) != std::string_view::npos) return;
      throw;
    }
    throw std::runtime_error(std::string("invalid complex lookup accepted in ") + filename);
  };
  checkRejected("complex-chain-mixed-tables.fea", "requires a GSUB action lookup");
  checkRejected("complex-chain-wrong-gpos-action.fea", "requires a GPOS action lookup");
  checkRejected("complex-chain-missing-prefix.fea", "Error parsing feature file");
}

int main(int argc, char** argv) {
  if (argc != 3 && argc != 4) return 2;
  try {
    auto project = fs::absolute(argv[1]);
    const fs::path resources{DIGITALKHATT_METAFONT_RESOURCES};
    MPFont mp;
    mp.initialize("MPGUI:=1;" + read(resources / "mfplain.mp") + read(resources / "mpost.mp") +
                      read(resources / "vmf.mp") + read(project), project);
    digitalkhatt::project::ProjectGlyphSources::load(project).registerWith(mp);
    OtLayout layout(&mp, true, true);
    layout.useNormAxisValues = false;
    if (argc == 4 && std::string_view(argv[3]) == "position") {
      checkComplexPositioning(layout, argv[2]);
      return 0;
    }
    using feayy::complex_chain::OutputFormat;
    const bool backlinks = argc == 4 && std::string_view(argv[3]) == "backlinks";
    const bool draft = argc == 4 && !backlinks;
    layout.complexChainFormat = backlinks ? OutputFormat::Backlinks : draft ? OutputFormat::Draft : OutputFormat::Registers;
    layout.loadLookupFile(argv[2]);
    if (draft) recompileRegisterFixtures(layout, argv[2], argv[3]);
    else if (backlinks) installMixedFormats(layout, argv[2]);
    else installSparseRegisterFixture(layout);
    LookupCalls observed;
    std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)> parent(layout.createFont(1), hb_font_destroy);
    std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)> font(hb_font_create_sub_font(parent.get()), hb_font_destroy);
    auto* funcs = hb_font_funcs_create();
    hb_font_funcs_set_nominal_glyph_func(funcs, nominal, nullptr, nullptr);
    hb_font_funcs_set_substitution_func(funcs, recordCall, &observed, nullptr);
    hb_font_set_funcs(font.get(), funcs, nullptr, nullptr);
    hb_font_funcs_destroy(funcs);

    const char *a = "alef.isol", *w = "waw.isol", *h = "heh.isol", *changed = "heh.init", *twice = "heh.medi";
    const char *mark = "fatha", *i = "behshape.init", *b = "behshape.medi", *x = "behshape.medi.expa";
    const char *m = "meem.medi", *f = "meem.fina";
    auto test = [&](const char* tag, Names in, Names out) { check(layout, font.get(), tag, in, out); };
    auto checkPrefix = [&](const char* feature, const std::vector<const char*>& in, LookupCalls expected) {
      observed.clear();
      shape(layout, font.get(), feature, in);
      for (auto& [tag, pos] : expected)
        tag = layout.gsublookupsIndexByName.at("prefix.t" + std::to_string(tag));
      if (observed != expected) throw std::runtime_error(std::string(feature) + " called the wrong boundary tags");
    };
    checkPrefix("wtdf", {a}, {{5,0}});
    checkPrefix("wtdf", {a,a}, {{2,0},{3,0},{5,1}});
    checkPrefix("wtdf", {a,a,w,w,w}, {{2,0},{1,0},{2,1},{3,1},{4,1},{5,2}});
    checkPrefix("wtdf", {w,w,a}, {{5,0},{5,2}});
    checkPrefix("wtdn", {a,a,w,w}, {{2,0},{1,0},{2,1},{3,1},{4,1},{5,2},{5,3}});
    checkPrefix("wtdf[1:4]", {a,a,mark,w,w}, {{2,1},{3,1},{4,1},{5,3}});
    checkPrefix("pbak", {w,mark,a}, {{4,0}});
    checkPrefix("pbak[1:3]", {w,mark,a}, {});
    std::vector<const char*> longPrefix(300, a);
    longPrefix.push_back(w);
    LookupCalls prefixCalls;
    for (unsigned p = 0; p < 300; ++p) {
      prefixCalls.emplace_back(2, p);
      prefixCalls.emplace_back(p == 299 ? 3 : 1, p);
    }
    prefixCalls.emplace_back(4, 299);
    prefixCalls.emplace_back(5, 300);
    checkPrefix("wtdf", longPrefix, std::move(prefixCalls));
    test("pmut", {h,mark,h,w,w}, {twice,mark,mark,h,w});
    test("pmut[1:3]", {h,h,w,w}, {h,mark,h,w});
    test("pmut", {w,w}, {h,w});
    test("wrep[1:3]", {b,m,f}, {b,m,f});
    test("wrep[2:5]", {i,b,m,b,f}, {i,b,m,b,f});
    test("wrep[1:6]", {h,i,b,m,b,f,h}, {h,i,changed,m,b,f,h});
    test("wrep[1:8]", {b,m,f,b,f,f,b,m,h}, {b,m,f,b,f,f,b,m,h});
    test("wrep[1:9]", {b,m,f,b,f,f,b,m,h}, {b,m,f,b,f,f,x,m,h});
    test("went", {b,m,f}, {b,m,f});
    test("went", {i,b,m,b,f}, {i,changed,m,b,f});
    test("went[2:5]", {i,b,m,b,f}, {i,b,m,b,f});
    test("bkst[2:3]", {a,w,h}, {a,w,h});
    test("bkcm[1:3]", {a,w,h}, {a,w,changed});
    test("bkcm[2:3]", {a,w,h}, {a,w,h});
    test("elig[1:3]", {a,h,w}, {a,mark,w});
    test("twop[1:2]", {h,h,h}, {h,twice,h});
    checkFeatureRanges(layout, font.get(), "wrep", {i,b,m,b,f,b,f,f,b,m,h});
    checkFeatureRanges(layout, font.get(), "wrep", {i,b,mark,m,b,f});
    checkFeatureRanges(layout, font.get(), "wrep", {b,f,f,b,f,f,b,m,h});
    checkFeatureRanges(layout, font.get(), "wpri", {i,b,m,f,f,b,m,h});
    checkFeatureRanges(layout, font.get(), "bkst", {a,mark,w,mark,h});
    checkFeatureRanges(layout, font.get(), "bkcm", {"space",w,h});
    checkFeatureRanges(layout, font.get(), "elig", {a,h,w,a,h,w});
    checkFeatureRanges(layout, font.get(), "twop", {h,h,h,h});
    checkFeatureRanges(layout, font.get(), "alts", {h,m,w,h,m,a});
    checkFeatureRanges(layout, font.get(), "nwin", {b,f,f,b,m,f,f,b,m,h});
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
    if (unique.SubstFormat != static_cast<unsigned>(layout.complexChainFormat)) throw std::runtime_error("Wrong default subtable format");

    if (draft && complexTable("penultimate").ChainNode.size() != 4)
      throw std::runtime_error("Expected a four-node sliding window in draft format");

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
    auto groupTarget = [](const std::string& word, size_t p, bool withTail) {
      size_t target = std::string::npos;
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
      return target;
    };
    auto nested = [&](const std::string& word, bool withTail = false, bool withEarlierBeh = false) {
      auto glyph = [&](char c) {
        switch (c) {
          case 'I': return i; case 'A': return a; case 'B': return b; case 'C': return m;
          case 'D': return w; case 'F': return f; case 'H': return h; default: return "space";
        }
      };
      std::vector<const char*> input;
      for (char c : word) input.push_back(glyph(c));
      auto expected = input;
      for (size_t start = 0; start < word.size();) {
        if (withEarlierBeh && word[start] == 'I') {
          size_t p = start + 1, candidate = std::string::npos, confirmed = std::string::npos;
          while (p < word.size() && (word[p] == 'B' || word[p] == 'C')) {
            if (word[p] == 'B') candidate = p;
            else confirmed = candidate;
            ++p;
          }
          if (confirmed != std::string::npos && p < word.size() && word[p] == 'F') {
            expected[confirmed] = changed;
            start = p + 1;
            continue;
          }
        }
        const auto target = groupTarget(word, start, withTail);
        if (target == std::string::npos) ++start;
        else { expected[target] = x; start = target + 1; }
      }
      check(layout, font.get(), withEarlierBeh ? "wrep" : withTail ? "ntal" : "nest", input, expected);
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
    test("ntal", {f,f,b,m,h}, {f,f,b,m,h});
    test("nwin", {b,f,f,b,m,f,f,b,mark,m,m,h}, {b,f,f,b,m,f,f,x,mark,twice,m,h});
    test("nres", {b,f,f,b,m,f,f,b,m,m,h}, {b,f,f,b,m,f,f,x,twice,twice,h});
    test("nres", {a,b,f,f,b,f,f,b,m,h}, {a,b,f,f,b,f,f,b,m,changed});
    test("nres", {b,f,f,b,f,f,b,m,h,w}, {b,f,f,b,f,f,b,m,h,changed});
    std::vector<const char*> longTail{a,b,f,f,b,f,f,b};
    longTail.insert(longTail.end(), 300, m);
    longTail.push_back(h);
    auto tailTarget = longTail;
    tailTarget[7] = x;
    check(layout, font.get(), "ntal", longTail, tailTarget);
    for (unsigned gap : {254u, 255u, 256u, 2048u}) {
      std::string prefix = "BFFBCCDFFB" + std::string(gap, 'C');
      nested(prefix + "H", true);
      nested(prefix + "-BFFBCH", true);
    }
    // The two lookup bodies have distinguishable first and second applications.
    // Exercise ordinary starts that resemble a replay, interrupted words,
    // and both possible winners on the same stream.
    std::string combinedWord;
    auto combined = [&](auto& self, unsigned left) -> void {
      nested(combinedWord, true, true);
      if (!left) return;
      for (char c : std::string_view("IBCFH")) {
        combinedWord.push_back(c);
        self(self, left - 1);
        combinedWord.pop_back();
      }
    };
    combined(combined, 6);
    for (auto prefix : {"IBCBF", "IBCBCF", "BCBF", "ABCCFFBFFBCCH", "ABBCC", "IBB"})
      for (auto suffix : {"IBCBF", "BCCFFBCH", "BFFBCFFBCCH", "BCF", "DFFBCCH", "HF"})
        nested(std::string(prefix) + suffix, true, true);
    for (unsigned n : {17u, 256u, 2048u}) {
      nested("I" + std::string(n, 'B') + "FFBCH", true, true);
      nested("I" + std::string(n, 'C') + "BFFBCH", true, true);
      nested("IBCC" + std::string(n, 'B') + "FFBCH", true, true);
      nested(repeatedGroups + "B" + std::string(n, 'C') + "HIBCBF", true, true);
    }
    test("wrep", {i,b,mark,m,b,f,b,f,f,b,mark,m,h}, {i,changed,mark,m,b,f,b,f,f,x,mark,m,h});
    test("wrep", {b,mark,m,b,f}, {b,mark,m,b,f});
    test("wpri", {i,b,m,b,f}, {i,b,m,x,f});
    test("wpri", {i,b,m,b,f,w}, {i,b,m,changed,f,w});
    test("wpri", {i,b,m,b,f,h}, {i,b,m,x,f,h});
    // Both source rules start at I here. F records the earlier winner
    // while the group can still reach H. Only the eventual winner acts.
    test("wpri", {i,b,m,f,f,b,m,h}, {i,b,m,f,f,x,m,h});
    test("wpri", {i,b,m,f,f,b,m,w}, {i,changed,m,f,f,b,m,w});
    test("wnil", {b,f,f,b,mark,m,h,b,m,f,i,b,m,f}, {b,f,f,b,mark,m,h,b,m,f,i,changed,m,f});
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

    test("ctxt", {i,b,m,b,f,i,b,m,b,m,f}, {i,x,m,b,f,i,b,m,x,m,f});
    test("regn", {b,m,b,m,f}, {b,m,b,m,f});
    test("regn", {i,b,b,f,i,b,m,f}, {i,b,b,f,i,x,m,f});
    test("regp", {i,b,m,b,b,f}, {i,b,m,x,x,f});
    test("regp", {i,b,m,b,f}, {i,x,m,b,f});
    test("regp", {i,b,b,m,b,m,f}, {i,x,x,m,b,m,f});
    std::vector<const char*> delayed{i,b,mark,m,b};
    delayed.insert(delayed.end(), 512, twice);
    delayed.push_back(f);
    auto confirmed = delayed;
    confirmed[1] = x;
    check(layout, font.get(), "regn", delayed, confirmed);
    delayed.insert(delayed.end() - 1, m);
    confirmed = delayed;
    confirmed[4] = x;
    check(layout, font.get(), "regn", delayed, confirmed);

    // For every short medial word the oracle records the last B confirmed
    // by M. A neutral or ignored glyph can separate the candidate and M.
    std::vector<const char*> word{i};
    auto enumerate = [&](auto& self, unsigned remaining, size_t candidate, size_t confirmedBeh) -> void {
      word.push_back(f);
      auto expectedWord = word;
      if (confirmedBeh) expectedWord[confirmedBeh] = x;
      check(layout, font.get(), "regn", word, expectedWord);
      size_t previous = 0, left = 0, right = 0;
      for (size_t k = 1; k + 1 < word.size(); ++k) {
        if (word[k] == mark) continue;
        if (word[k] == b && previous) { left = previous; right = k; }
        previous = word[k] == b ? k : 0;
      }
      if (right) {
        expectedWord = word;
        expectedWord[left] = expectedWord[right] = x;
      }
      check(layout, font.get(), "regp", word, expectedWord);
      word.pop_back();
      if (!remaining) return;
      for (const char* glyph : {b,m,twice,mark}) {
        word.push_back(glyph);
        self(self, remaining - 1, glyph == b ? word.size() - 1 : candidate,
             glyph == m ? candidate : confirmedBeh);
        word.pop_back();
      }
    };
    enumerate(enumerate, 6, 0, 0);

    // Without an initial delimiter the last B preceding a confirming M
    // wins anywhere in each B/M run that ends in F.
    word.clear();
    auto unframed = [&](auto& self, unsigned remaining) -> void {
      auto expected = word;
      size_t candidate = word.size(), confirmed = word.size();
      for (size_t k = 0; k < word.size(); ++k) {
        if (word[k] == b) candidate = k;
        else if (word[k] == m) confirmed = candidate;
        else {
          if (word[k] == f && confirmed < word.size()) expected[confirmed] = x;
          candidate = confirmed = word.size();
        }
      }
      check(layout, font.get(), "ufrm", word, expected);
      if (!remaining) return;
      for (const char* glyph : {b, m, f, h}) {
        word.push_back(glyph);
        self(self, remaining - 1);
        word.pop_back();
      }
    };
    unframed(unframed, 7);
    word.clear();
    for (unsigned k = 0; k < 256; ++k) word.insert(word.end(), {b, m});
    const size_t lastConfirmed = word.size() - 2;
    word.insert(word.end(), 512, b);
    word.push_back(f);
    auto unframedExpected = word;
    unframedExpected[lastConfirmed] = x;
    check(layout, font.get(), "ufrm", word, unframedExpected);

    if (draft) {
      // Inspect the emitted winning chain on both the original and fresh attempts.
      struct Actions { std::optional<unsigned> resume; std::vector<unsigned> targets; };
      auto attempt = [&](const ComplexChainSubtable& table, const std::vector<const char*>& input, unsigned start) {
        unsigned backup = std::min(start, unsigned(table.backupNode.size() - 1));
        unsigned nodeIndex = table.backupNode[backup], actionid = 0;
        std::map<unsigned, Actions> pending;
        for (unsigned j = start - backup; j < input.size(); ++j) {
          auto cls = table.ClassDef.at(layout.glyphCodePerName.at(input[j]));
          const auto& edges = table.ChainNode[nodeIndex].ClassNode;
          auto edge = std::find_if(edges.begin(), edges.end(), [&](const ClassNode& e) {
            return e.classIndex == cls || e.classIndex == ClassNode::DefaultClass;
          });
          if (edge == edges.end()) break;
          nodeIndex = edge->chainNode;
          const auto& node = table.ChainNode[nodeIndex];
          if (node.actionid) actionid = node.actionid;
          for (const auto& action : node.ChainAction) {
            auto& actions = pending[action.chainid];
            if (action.lookup == ChainAction::Restart) actions.resume = j - action.distance + 1;
            else actions.targets.push_back(j - action.distance);
          }
        }
        if (!actionid) throw std::runtime_error("Expected an accepting chain");
        return pending[actionid];
      };
      for (auto name : {"nested.groups", "nested.tail", "winning.restart"}) {
        const auto& table = complexTable(name);
        std::vector<const char*> input{b,f,f,b};
        bool withTail = std::string_view(name) != "nested.groups";
        // A C after the middle B keeps it viable even with one-glyph lookahead.
        if (withTail) input.push_back(m);
        input.insert(input.end(), {f,f,b});
        const unsigned target = input.size() - 1;
        if (withTail) input.insert(input.end(), {m,m,h});
        auto scan = attempt(table, input, 0);
        if (scan.resume != 3 || !scan.targets.empty())
          throw std::runtime_error("Expected a restart immediately before the second group and no calls");
        auto replay = attempt(table, input, *scan.resume);
        if (replay.resume || replay.targets != std::vector<unsigned>{target})
          throw std::runtime_error("Expected exactly one call on the final B and implicit resume after it");
      }
      const auto& both = complexTable("winning.restart");
      const std::vector<const char*> behWord{i,b,m,b,f};
      const auto behScan = attempt(both, behWord, 0);
      if (behScan.resume != 2 || !behScan.targets.empty())
        throw std::runtime_error("Expected the earlier-beh winner to restart after the confirmed B");
      const auto behReplay = attempt(both, behWord, *behScan.resume);
      if (behReplay.targets != std::vector<unsigned>{1} || behReplay.resume != 5)
        throw std::runtime_error("Expected one earlier-beh lookup and the caret on F");
    }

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

    for (unsigned fillers : {20u, 2048u}) {
      std::vector<const char*> run{a,b,m};
      run.insert(run.end(), fillers, h);
      auto expected = run;
      std::fill(expected.begin() + 3, expected.end(), changed);
      check(layout, font.get(), "prgs", run, expected);  // Failed lookahead.
      run.push_back(f);
      expected.push_back(f);
      expected[1] = x;
      check(layout, font.get(), "prgs", run, expected);  // Resume after B.
    }
    if (!draft) {
      test("mixd", {h,h,h}, {"heh.fina","heh.fina","heh.fina"});
      test("mixd[1:2]", {h,h,h}, {h,"heh.fina",h});
      checkTdfaCalls(layout, font.get(), observed);
      if (!backlinks && complexTable("ordered.calls").registers.positions != 1)
        throw std::runtime_error("Two lookup calls and a caret on the same glyph need one position");
      if (complexTable("observe.carets").registers.histories || complexTable("observe.progress").registers.histories)
        throw std::runtime_error("A loop without a repeated nested lookup needs only scalar positions");
      checkRewindFailure(layout, font.get(), observed);
      const Names boundary{"space",a,b,m,f};
      std::vector<hb_glyph_flags_t> flags;
      shape(layout, font.get(), "prgs", boundary, {}, &flags);
      if (!(flags[1] & HB_GLYPH_FLAG_UNSAFE_TO_BREAK))
        throw std::runtime_error("A contextual winner must protect its entry boundary");
      shape(layout, font.get(), "prgs[1:5]", boundary, {}, &flags);
      if (flags[1] & HB_GLYPH_FLAG_UNSAFE_TO_BREAK)
        throw std::runtime_error("A contextual winner cannot protect a boundary outside its span");
      test("ramb", {a,b,m,f}, {a,b,m,f});
      test("ramb", {i,b,m,b,f}, {i,x,m,b,f});
      test("ramb[1:3]", {b,m,f}, {b,m,f});
      test("rfst", {i,b,m,b,f}, {i,x,m,b,f});
      test("rsnp", {b,w,b,a,b,m,f}, {x,w,changed,a,b,m,f});
      checkFeatureRanges(layout, font.get(), "ramb", {a,b,m,f,i,b,m,b,f});
      checkFeatureRanges(layout, font.get(), "rsnp", {b,w,b,a,b,m,f});
      std::vector<const char*> run, calls;
      for (unsigned k = 0; k < 80; ++k) {
        run.insert(run.end(), {b,m,k % 2 ? a : w});
        calls.insert(calls.end(), {k % 2 ? changed : x,m,k % 2 ? a : w});
      }
      run.insert(run.end(), 300, h);
      calls.insert(calls.end(), 300, h);
      check(layout, font.get(), "rlog", run, run);
      run.push_back(f);
      calls.push_back(f);
      check(layout, font.get(), "rlog", run, calls);
      if (!backlinks && !complexTable("repeated.choices").registers.histories)
        throw std::runtime_error("Repeated choices must carry a winning action history");
      run = {i,b,b};
      run.insert(run.end(), 300, m);
      run.push_back(b);
      run.insert(run.end(), 300, m);
      run.push_back(f);
      calls = run;
      calls[2] = x;
      calls[303] = changed;
      check(layout, font.get(), "rdst", run, calls);
      run = {a,b};
      run.insert(run.end(), 40, h);
      run.push_back(f);
      calls = run;
      std::fill(calls.begin() + 2, calls.end() - 1, changed);
      calls.back() = mark;
      check(layout, font.get(), "rcur", run, calls);
      run.assign(255, a);
      run.push_back(h);
      check(layout, font.get(), "rbak", run, run);
      run.insert(run.begin(), a);
      calls = run;
      calls.back() = changed;
      check(layout, font.get(), "rbak", run, calls);
    }

    auto* face = hb_font_get_face(font.get());
    const unsigned strict = layout.gsublookupsIndexByName.at("strict.backup");
    const hb_codepoint_t heh = layout.glyphCodePerName.at(h);
    if (hb_ot_layout_lookup_would_substitute(face, strict, &heh, 1, true) ||
        !hb_ot_layout_lookup_would_substitute(face, strict, &heh, 1, false))
      throw std::runtime_error("The lookup query must honor the caller's backtrack policy");

    auto rejects = [&](const char* file, const char* diagnostic) {
      OtLayout invalid(&mp, true, true);
      invalid.complexChainFormat = layout.complexChainFormat;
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
    if (draft) {
      rejects("complex-chain-prefix-priority.fea", "cannot prove a fresh start preserves the remaining calls");
      rejects("complex-chain-no-fresh-start.fea", "no fresh start preserves the winning lookup target");
      rejects("complex-chain-unsafe-resume.fea", "no fresh start preserves the winning lookup target");
      rejects("complex-chain-registers.fea", "format 1 cannot encode this repeated lookup history");
      rejects("complex-chain-caret-before-call.fea", "format 1 cannot prove progress");
    }
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
