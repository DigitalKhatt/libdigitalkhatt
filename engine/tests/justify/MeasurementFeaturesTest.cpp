// SPDX-License-Identifier: MIT
#include "../../src/justify/JustificationShaping.h"
#include "../../src/justify/declpolicy/DeclPolicyAdapter.h"

#include <hb-ot.h>
#include <stdexcept>

using namespace digitalkhatt::justify;
using namespace digitalkhatt::justify::runtime;

namespace {

// Two GPOS SinglePos lookups on the same base add distinct x advances.
// This catches measurements that silently drop either feature.
hb_font_t* testFont() {
  static constexpr char gpos[] = {
      0,1, 0,0, 0,10, 0,32, 0,58,                       // Version and directory offsets
      0,1, 'a','r','a','b', 0,8, 0,4, 0,0,              // ScriptList, arab
      0,0, '\xff','\xff', 0,2, 0,0, 0,1,                // Default language system
      0,2, 'm','a','r','k', 0,14, 'm','k','m','k', 0,20,
      0,0, 0,1, 0,0, 0,0, 0,1, 0,1,                    // Feature tables
      0,2, 0,6, 0,28,                                   // LookupList
      0,1, 0,0, 0,1, 0,8, 0,1, 0,8, 0,4, 0,30, 0,1, 0,1, 0,1,
      0,1, 0,0, 0,1, 0,8, 0,1, 0,8, 0,4, 0,70, 0,1, 0,1, 0,1};
  auto* face = hb_face_builder_create();
  auto* blob = hb_blob_create(gpos, sizeof(gpos), HB_MEMORY_MODE_READONLY, nullptr, nullptr);
  hb_face_builder_add_table(face, HB_OT_TAG_GPOS, blob);
  hb_blob_destroy(blob);
  hb_face_set_glyph_count(face, 2);
  auto* font = hb_font_create(face);
  hb_face_destroy(face);
  auto* funcs = hb_font_funcs_create();
  hb_font_funcs_set_nominal_glyph_func(funcs, [](hb_font_t*, void*, hb_codepoint_t ch, hb_codepoint_t* glyph, void*) -> hb_bool_t {
    *glyph = 1;
    return ch == u'ب';
  }, nullptr, nullptr);
  hb_font_funcs_set_glyph_h_advance_func(funcs, [](hb_font_t*, void*, hb_codepoint_t, void*) -> hb_position_t { return 500; }, nullptr, nullptr);
  hb_font_set_funcs(font, funcs, nullptr, nullptr);
  hb_font_funcs_destroy(funcs);
  return font;
}

struct Provider final : FeatureJustificationLayout {
  CompiledJustificationCatalog catalog;
  const CompiledJustificationCatalog* justificationCatalog() const override { return &catalog; }
  hb_font_t* createFont(double, bool) override { return testFont(); }
  int scaleBy() const override { return 0; }
  int topSpace() const override { return 0; }
  int interLineSpacing() const override { return 0; }
  std::string glyphName(hb_font_t*, hb_codepoint_t) const override { return "beh.isol"; }
};

void checkSourceAlternatives(Provider& provider, hb_font_t* font) {
  // Only an alternative needs a glyph. The first branches are character-only.
  provider.catalog = compileJustificationCatalog({
      .name = "test.source",
      .facts = {{.name = "byName", .sourceCharacters = {u'ت'}, .alternatives = {{.glyphSetRef = 0}}},
                {.name = "byForm", .sourceCharacters = {u'ت'}, .alternatives = {{.form = "isol"}}}},
      .stretchPolicies = {{.name = "standard", .steps = {{.operation = "fill_spaces"}}}}});
  resolveJustificationGlyphSets(provider.catalog, [](int) { return std::vector<std::string>{"beh.isol"}; });
  const auto text = analyzeLineForJust(u"ب");
  auto buffer = shapeForMeasurement(text.lineText, font, {}, &provider);
  for (auto mode : {CandidateWidthMode::SourceWord, CandidateWidthMode::SourceContext}) {
    JustInfo info{.font = font, .layout = &provider, .catalog = &provider.catalog, .recognitionBuffer = buffer.get()};
    decl::applyDeclPolicyStage(text, info, {}, 0, mode);
    const auto& glyphs = info.declPolicyState.currentGlyphs;
    if (glyphs.size() != 1 || glyphs.front().facts != 3)
      throw std::runtime_error("Source recognition ignored a glyph or form alternative");
  }
}

}  // namespace

int main() {
  Provider provider;
  auto* font = testFont();
  const auto text = analyzeLineForJust(u"ب");
  auto check = [&](double expected) {
    if (getWidth(text.lineText, font, {}, &provider) != expected) throw std::runtime_error("Wrong line width");
    if (getWordWidth(text.wordInfos.front(), {}, font, nullptr, &provider) != expected) throw std::runtime_error("Wrong word width");
    JustInfo words{.layoutResult = {{}}, .font = font, .layout = &provider};
    if (acceptedWordWidth(text, words, 0) != expected || measureLineWidth(text.lineText, words, {}) != expected)
      throw std::runtime_error("Word and line trials must respect measurement exclusions");
    JustInfo info{.layoutResult = {{}}, .stretchWindows = stretchWindows(text.wordInfos), .font = font, .layout = &provider};
    tryApplyFeatures(0, text, info, {});
    if (info.stretchWindows.front().acceptedWidth != expected) throw std::runtime_error("Wrong contextual width");
    // Turning off dependent deformation alone must not disable GPOS features.
    ShapingBuffer plain(shape(text.lineText, font, {}, &provider, {}, false));
    if (getBufferWidth(plain.get()) != 600) throw std::runtime_error("Ordinary shaping used measurement exclusions");
    ShapingBuffer final(shape(text.lineText, font, {}, &provider));
    if (getBufferWidth(final.get()) != 600) throw std::runtime_error("Measurement exclusions leaked into final shaping");
  };
  check(500);
  DfaLinePolicySource policy{.stretchPolicy = "standard"};
  provider.catalog.linePolicy = compileLineJustificationPolicy(policy);
  check(500);
  auto exclude = [&](std::vector<std::string> tags, double expected) {
    policy.disableForMeasurement = std::move(tags);
    provider.catalog.linePolicy = compileLineJustificationPolicy(policy);
    check(expected);
  };
  exclude({}, 600);
  // A rejected trial must leave the first measured word width intact.
  JustInfo trial{.desiredWidth = 550, .textLineWidth = 600, .layoutResult = {{}}, .font = font, .layout = &provider};
  const FeatureMap shorter{{0, {{"mkmk", 0}}}};
  const auto shrink = [&] { return tryApplyFeatures(0, text, trial, shorter, true, nullptr, true); };
  if (shrink() != AppliedResult::Overflow || trial.layoutResult[0].acceptedWidth != 600 ||
      !trial.fontFeatures.empty() || !trial.acceptedWordBuffers.empty())
    throw std::runtime_error("Rejected word trial changed accepted state");
  trial.desiredWidth = 520;
  if (shrink() != AppliedResult::Positive || trial.layoutResult[0].acceptedWidth != 530 ||
      trial.textLineWidth != 530 || trial.fontFeatures != shorter || !trial.acceptedWordBuffers.at(0))
    throw std::runtime_error("Accepted word trial did not update width, features and glyphs together");
  // Reuse the same window with and without a local feature. A stale mask or
  // a glyph left in the scratch buffer would change the second advance.
  PageShapePlans plans;
  JustInfo context{.desiredWidth = 520, .textLineWidth = 600, .stretchWindows = stretchWindows(text.wordInfos),
                   .stretchPlans = &plans, .font = font, .layout = &provider};
  if (tryApplyFeatures(0, text, context, shorter, false, nullptr, true) != AppliedResult::Positive ||
      context.textLineWidth != 530)
    throw std::runtime_error("Missing contextual feature");
  context.desiredWidth = 650;
  if (tryApplyFeatures(0, text, context, {}) != AppliedResult::Positive ||
      context.stretchWindows.front().acceptedWidth != 600 || context.textLineWidth != 600)
    throw std::runtime_error("Previous contextual trial leaked into the next measurement");
  const auto tag = HB_TAG('m', 'k', 'm', 'k');
  if (!plans.slot(font, {{tag, 0, 4, 5}}) ||
      plans.slot(font, {{tag, 0, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END}}) ||
      plans.slot(font, {{tag, 1, 0, 1}}))
    throw std::runtime_error("Only local ranges may differ when reusing a shaping plan");
  hb_font_changed(font);
  if (plans.slot(font, {{tag, 0, 0, 1}})) throw std::runtime_error("Reused plan after the font changed");
  exclude({"mark"}, 570);
  exclude({"mkmk"}, 530);
  exclude({"mark", "mkmk"}, 500);
  checkSourceAlternatives(provider, font);
  hb_font_destroy(font);
}
