#include "LookupPatterns.h"
#include "OtLayout.h"
#include "Subtable.h"
#include "Lookup.h"
#include "GlyphVis.h"
#include "MPFont.h"
#include "digitalkhatt/project/GlyphSources.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <set>
#include <algorithm>
using namespace digitalkhatt::layout;
namespace fs = std::filesystem;
static std::string read(const fs::path& p) {
  std::ifstream s(p);
  return {std::istreambuf_iterator<char>(s), {}};
}
static void require(bool b, const char* m) {
  if (!b) throw std::runtime_error(m);
}

static void checkReverseChain(OtLayout& layout) {
  Lookup lookup(&layout);
  lookup.type = Lookup::reversesub;
  ReverseChainSingleSubtable rule(&lookup);
  rule.subst = {{11, 40}, {7, 50}};
  auto word = [](const digitalkhatt::ByteBuffer& bytes, std::size_t at) {
    require(at + 2 <= bytes.size(), "Reverse chain offset outside subtable");
    return (bytes.data()[at] << 8) | bytes.data()[at + 1];
  };
  const auto plain = rule.getOpenTypeTable(false);
  require(word(plain, 0) == 1 && word(plain, 2) == 14 &&
          word(plain, 4) == 0 && word(plain, 6) == 0 && word(plain, 8) == 2 &&
          word(plain, 10) == 50 && word(plain, 12) == 40 &&
          word(plain, 18) == 7 && word(plain, 20) == 11,
          "Empty contexts have no offsets and replacements follow input coverage order");

  rule.lookahead = {{15, 16, 17, 18}, {23}};
  const auto forward = rule.getOpenTypeTable(false);
  require(word(forward, 4) == 0 && word(forward, 6) == 2 &&
          word(forward, word(forward, 8) + 4) == 15 && word(forward, word(forward, 10) + 4) == 23,
          "Lookahead must work without a backtrack");
  rule.backtrack = {{9}, {1, 2, 3, 4, 5}};
  const auto both = rule.getOpenTypeTable(true);
  const auto nearest = word(both, 6), farthest = word(both, 8);
  const auto next = word(both, 12), last = word(both, 14);
  require(word(both, 2) == 22 && word(both, 4) == 2 && word(both, 10) == 2 &&
          word(both, nearest) == 2 && word(both, nearest + 4) == 1 && word(both, nearest + 6) == 5 &&
          word(both, farthest + 4) == 9 && word(both, next + 4) == 15 && word(both, last + 4) == 23 &&
          word(both, 16) == 2 && word(both, 18) == 50 && word(both, 20) == 40,
          "Reverse chain must write each context nearest first with mixed coverage formats");

  rule.subst.clear();
  for (unsigned i = 0; i < 33000; ++i) rule.subst.emplace(i, 33000 - i);
  const auto parts = rule.getOpenTypeTables(false);
  require(parts.size() > 1, "Oversized reverse chain must split before offset overflow");
  unsigned total = 0;
  for (const auto& part : parts) {
    require(part.size() <= 0xffff && word(part, word(part, 6) + 4) == 1 &&
            word(part, word(part, 14) + 4) == 23 && word(part, 18) == 33000 - total,
            "Every reverse chain chunk must retain both contexts and the matching substitutions");
    total += word(part, 16);
  }
  require(total == rule.subst.size(), "Reverse chain split lost substitutions");

  rule.subst = {{7, 50}};
  rule.backtrack = {{}};
  for (unsigned i = 0; i < 65534; i += 2) rule.backtrack.front().insert(i);
  const auto contexts = rule.getOpenTypeTables(false);
  require(contexts.size() == 2, "A large preceding coverage must not wrap the lookahead offset");
  unsigned covered = 0;
  for (const auto& part : contexts) {
    const auto previous = word(part, 6);
    require(word(part, previous) == 1 && word(part, previous + 4) == 2 * covered &&
            word(part, word(part, 10) + 4) == 15 && word(part, 16) == 50,
            "Context split must preserve the other positions and replacement");
    covered += word(part, previous + 2);
  }
  require(covered == rule.backtrack.front().size(), "Reverse chain split lost context glyphs");
}

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  try {
    LookupPattern lazy;
    for (int i = 0; i < 50; ++i) lazy.glyphSets.push_back({1, 2, 3});
    require(lazy.combinations() == UINT64_MAX,
            "Large combinations must saturate without allocating sequences");
    require(lazy.sequence(1000).size() == 50, "A large pattern must support indexed access");
    LookupPattern small;
    small.glyphSets = {{1, 2}, {3, 4, 5}};
    require(small.combinations() == 6 && small.sequence(4) == std::vector<std::uint16_t>({2, 4}),
            "Mixed-radix paging must enumerate each combination once");
    bool rejected = false;
    try {
      small.sequence(6);
    } catch (const std::out_of_range&) {
      rejected = true;
    }
    require(rejected, "Out-of-range pattern indices must reject");
    MPFont font;
    const auto project = fs::absolute(argv[1]);
    const fs::path resources{DIGITALKHATT_METAFONT_RESOURCES};
    font.initialize("MPGUI:=1;" + read(resources / "mfplain.mp") + read(resources / "mpost.mp") +
                        read(resources / "vmf.mp") + read(project),
                    project);
    digitalkhatt::project::ProjectGlyphSources::load(project).registerWith(font);
    OtLayout layout(&font, true, true);
    layout.useNormAxisValues = false;
    layout.loadLookupFile("features.fea");
    checkReverseChain(layout);
    const std::string markLookup = layout.lookupsIndexByName.contains("marks")
        ? "marks" : "defaultmarkposition";
    {
      Lookup lookup(&layout);
      lookup.type = Lookup::chainingpos;
      ChainingSubtable chain(&lookup);
      chain.compiledRule.backtrack = {{9}, {1, 2, 3, 4, 5}};
      chain.compiledRule.input = {{7, 11}};
      chain.compiledRule.lookahead = {{15, 16, 17, 18}};
      const auto bytes = chain.getOpenTypeTable(true);
      auto word = [&](std::size_t at) {
        require(at + 2 <= bytes.size(), "Contextual coverage offset outside subtable");
        return (bytes.data()[at] << 8) | bytes.data()[at + 1];
      };
      // Backtrack is stored nearest first. Each offset must account for
      // the actual size of all preceding ranges and individual glyph lists.
      const auto nearest = word(4), farthest = word(6), input = word(10), next = word(14);
      require(word(nearest) == 2 && word(nearest + 4) == 1 && word(nearest + 6) == 5 &&
              word(farthest) == 1 && word(farthest + 4) == 9 &&
              word(input) == 1 && word(input + 6) == 11 &&
              word(next) == 2 && word(next + 4) == 15 && word(next + 6) == 18,
              "Mixed list and range coverages must preserve contextual glyph order");
    }
    {
      bool released = false;
      static hb_user_data_key_t key;
      auto* previewFont = layout.createFont(1, true);
      hb_font_set_user_data(
          hb_font_get_parent(previewFont), &key, &released,
          [](void* value) { *static_cast<bool*>(value) = true; }, true);
      hb_font_destroy(previewFont);
      require(released, "Destroying a preview font must release its parent and face reference");
    }
    auto patterns = lookupPatterns(layout, markLookup);
    require(!patterns.empty(), "Direct mark subtables must expose pattern groups");
    std::vector<std::uint16_t> sequence{std::uint16_t(layout.glyphCodePerName.at("behshape.init")),
                                        std::uint16_t(layout.glyphCodePerName.at("fatha"))};
    std::vector<GlyphParameters> params(2);
    auto preview = previewLookupPattern(layout, markLookup, sequence, params, false);
    require(preview.selectedLookupApplied,
            "The preview must apply the selected positioning lookup");
    require(preview.glyphs.size() == 2 && !preview.attachments.empty(),
            "Applied mark positioning must expose the actual attachment");
    auto attachment = preview.attachments.front();
    require(attachment.base == 0 && attachment.mark == 1,
            "Parent indices must follow the GPOS attachment chain");
    AnchorTarget target{attachment.lookup, attachment.markClass, "behshape.init",
                        attachment.subtable, AnchorRole::Base};
    AnchorTarget mark{attachment.lookup, attachment.markClass, "fatha", attachment.subtable,
                      AnchorRole::Mark};
    auto basePoint = describeAnchor(layout, target, {});
    auto markPoint = describeAnchor(layout, mark, {});
    require(int(preview.glyphs[0].x) + basePoint.resolved.x() ==
                int(preview.glyphs[1].x) + markPoint.resolved.x(),
            "Positioned attachment X coordinates must align");
    require(int(preview.glyphs[0].y) + basePoint.resolved.y() ==
                int(preview.glyphs[1].y) + markPoint.resolved.y(),
            "Positioned attachment Y coordinates must align");
    const auto original = anchorAdjustment(layout, target);
    const auto originalDirty = layout.dirty;
    describeAnchor(layout, target, {});
    require(anchorAdjustment(layout, target) == original && layout.dirty == originalDirty,
            "Inspecting an anchor must not alter adjustments or dirty state");
    auto moved = adjustmentForMove(layout, target, {}, Point{20, -10});
    setAnchorAdjustment(layout, target, moved);
    auto after = describeAnchor(layout, target, {});
    require(after.resolved == basePoint.resolved + Point{20, -10},
            "Dragging must account for the function's adjustment response");
    auto editedPreview = previewLookupPattern(layout, markLookup, sequence, params, false);
    require(editedPreview.glyphs[1].x == preview.glyphs[1].x + 20 &&
                editedPreview.glyphs[1].y == preview.glyphs[1].y - 10,
            "A pattern edit must refresh neutral anchors");
    auto* editedFace = hb_face_reference(layout.face);
    auto varied = params;
    varied[0].lefttatweel = 1;
    previewLookupPattern(layout, markLookup, sequence, varied, true);
    layout.refreshPositioning();
    require(layout.face == editedFace, "Width samples and page refresh must share one edited face");
    hb_face_destroy(editedFace);
    setAnchorAdjustment(layout, target, original);
    auto unchanged = previewLookupPattern(layout, markLookup, sequence, params, false);
    require(unchanged.glyphs[1].x == preview.glyphs[1].x &&
                unchanged.glyphs[1].y == preview.glyphs[1].y,
            "Restoring an adjustment must restore shaped positioning");
    // Saved adjustments use the same document as the Mushaf editor.
    ParameterJsonObject saved;
    layout.saveParameters(saved);
    setAnchorAdjustment(layout, target, Point{37, -12});
    ParameterJsonObject edited;
    layout.saveParameters(edited);
    std::string json;
    require(!writeParameterJson(edited, json), "Edited parameters must serialize");
    ParameterJsonObject loaded;
    require(!glz::read_json(loaded, json), "Saved parameters must parse");
    setAnchorAdjustment(layout, target, std::nullopt);
    layout.readParameters(loaded);
    require(anchorAdjustment(layout, target) == Point{37, -12},
            "Adjustment must survive a save/reload round trip");
    // readParameters overlays a document; an absent entry is restored explicitly.
    layout.readParameters(saved);
    setAnchorAdjustment(layout, target, original);
    require(anchorAdjustment(layout, target) == original,
            "Round-trip inspection must restore original state");
    const auto contextual = lookupPatterns(layout, "adjusttopmarks.l6").front();
    auto contextualTarget = AnchorTarget{contextual.lookup, contextual.markClass, "behshape.init",
                                         contextual.subtableIndex, AnchorRole::Base};
    ParameterJsonObject beforeInspection, afterInspection;
    layout.saveParameters(beforeInspection);
    GlyphParameters extended;
    extended.lefttatweel = 1;
    describeAnchor(layout, contextualTarget, extended);
    layout.saveParameters(afterInspection);
    std::string beforeJson, afterJson;
    writeParameterJson(beforeInspection, beforeJson);
    writeParameterJson(afterInspection, afterJson);
    require(beforeJson == afterJson,
            "Inspecting a stretched default must not insert parameter records");
    // Generated Madina lookups put the full contexts behind a short guard.
    const auto lowMarks = layout.lookupsIndexByName.contains("rehwawlowmarks.rules")
        ? "rehwawlowmarks.rules" : "lowmarkafterwawandreh.mark";
    auto chains = lookupPatterns(layout, lowMarks);
    require(!chains.empty(),
            "Contextual positioning must expose backtrack, input and lookahead witnesses");
    bool applied = false;
    for (const auto& p : chains) {
      for (std::uint64_t i = 0; i < std::min<std::uint64_t>(p.combinations(), 30); ++i) {
        auto s = p.sequence(i);
        auto r =
            previewLookupPattern(layout, p.lookup, s, std::vector<GlyphParameters>(s.size()), true);
        if (r.selectedLookupApplied &&
            std::find(r.appliedSubtables.begin(), r.appliedSubtables.end(), p.subtableIndex) !=
                r.appliedSubtables.end()) {
          applied = true;
          break;
        }
      }
      if (applied) break;
    }
    require(applied, "At least one generated contextual witness must exercise its selected lookup");
    std::cout << "Lookup patterns: lazy paging, GPOS witnesses, parent alignment, scoped "
                 "adjustments and restoration passed\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
