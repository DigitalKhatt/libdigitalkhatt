#include "MPFont.h"
#include "Layout/Lookup.h"
#include "Layout/OtLayout.h"
#include "Layout/Subtable.h"
#include "digitalkhatt/project/GlyphSources.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static std::string read(const fs::path& path) {
  std::ifstream stream(path);
  if (!stream) throw std::runtime_error("Cannot open " + path.string());
  return {std::istreambuf_iterator<char>(stream), {}};
}

static void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

struct Result {
  int width = 0;
  std::vector<hb_codepoint_t> glyphs;
  std::vector<int> advances;
  std::vector<uint32_t> instances;
};

static Result shape(hb_font_t* font, const char* text, int target,
                    bool forceWide = false, hb_tag_t extra = HB_TAG_NONE) {
  const hb_feature_t features[] = {
      {HB_TAG('t','j','w','d'), 0, 0, unsigned(-1)},
      {HB_TAG('w','d','e','n'), unsigned(forceWide), 0, unsigned(-1)},
      {HB_TAG('k','e','r','n'), 1, 0, unsigned(-1)},
      {extra, 1, 0, unsigned(-1)}};
  auto* buffer = hb_buffer_create();
  hb_buffer_add_utf8(buffer, text, -1, 0, -1);
  hb_buffer_set_direction(buffer, HB_DIRECTION_RTL);
  hb_buffer_set_script(buffer, HB_SCRIPT_ARABIC);
  hb_buffer_set_language(buffer, hb_language_from_string("ar", -1));
  const unsigned featureCount = std::size(features) - (extra == HB_TAG_NONE);
  float advance = 0, value = -1;
  hb_tag_t axis = HB_TAG('t','e','s','t');
  if (target) {
    require(hb_shape_justify(font, buffer, features, featureCount, nullptr, target, target,
                             &advance, &axis, &value), "JTST shaping failed");
    require(axis == HB_TAG_NONE && value == 0, "JTST must report per-glyph adjustment");
  } else {
    hb_shape(font, buffer, features, featureCount);
  }
  unsigned count = 0;
  const auto* info = hb_buffer_get_glyph_infos(buffer, &count);
  const auto* pos = hb_buffer_get_glyph_positions(buffer, nullptr);
  Result result;
  for (unsigned i = 0; i < count; ++i) {
    result.width += pos[i].x_advance;
    result.glyphs.push_back(info[i].codepoint);
    result.instances.push_back(info[i].instance_id);
    result.advances.push_back(pos[i].x_advance);
  }
  if (target) require(advance == result.width, "The API must return the positioned width");
  hb_buffer_destroy(buffer);
  return result;
}

static void checkParameterSubstitutions(OtLayout& layout) {
  const auto source = layout.glyphCodePerName.at("heh.isol");
  const auto target = layout.glyphCodePerName.at("behshape.medi");
  const auto extra = layout.axisRegistry.add("testAxis", 37);
  // The join values are exactly representable even after division by 20.
  GlyphParameters expected{.lefttatweel = 0.625, .righttatweel = 1.25,
                           .third = -2, .fourth = 3.5, .fifth = -1.25, .scalex = 105};
  expected.set(extra, 7.25);
  for (auto type : {Lookup::single, Lookup::alternate}) {
    auto* lookup = new Lookup(&layout);
    lookup->name = lookup->feature = type == Lookup::single ? "axs1" : "axs2";
    lookup->type = type;
    layout.addLookup(lookup);
    if (type == Lookup::single) {
      auto* table = new SingleSubtableWithParameters(lookup);
      table->subst[source] = {.glyphCode = target, .parameters = expected};
      lookup->subtables.push_back(table);
    } else {
      auto* table = new AlternateSubtableWithParameters(lookup);
      table->alternates[source].emplace_back(target, expected);
      lookup->subtables.push_back(table);
    }
  }
  for (bool normalized : {false, true}) {
    layout.useNormAxisValues = normalized;
    layout.dirty = true;
    auto* font = layout.createFont(1, true, true);
    for (const auto feature : {HB_TAG('a','x','s','1'), HB_TAG('a','x','s','2')}) {
      const auto result = shape(font, "ه", 0, false, feature);
      require(result.glyphs.size() == 1 && result.glyphs.front() == target &&
                  layout.glyphParameters(target, result.instances.front()) == expected,
              "Extended GSUB must round-trip every registered coordinate");
    }
    hb_font_destroy(font);
  }
}

static void checkPublicApi(hb_font_t* font) {
  auto* buffer = hb_buffer_create();
  const char* ot[] = {"ot", nullptr};
  const char* missing[] = {"missing-shaper", nullptr};
  auto prepare = [&] {
    hb_buffer_clear_contents(buffer);
    hb_buffer_add_utf8(buffer, "هم", -1, 0, -1);
    hb_buffer_guess_segment_properties(buffer);
    hb_buffer_set_language(buffer, hb_language_from_string("ar", -1));
  };
  auto justify = [&](int low, int high, float knownWidth, const char* const* shapers) {
    hb_tag_t axis = HB_TAG('t','e','s','t');
    float value = -1;
    require(hb_shape_justify(font, buffer, nullptr, 0, shapers, low, high, &knownWidth, &axis, &value),
            "Expected a successful justification call");
    require(axis == HB_TAG_NONE && value == 0, "Unexpected font-wide variation axis");
    unsigned count;
    const auto* positions = hb_buffer_get_glyph_positions(buffer, &count);
    int measured = 0;
    for (unsigned i = 0; i < count; ++i) measured += positions[i].x_advance;
    require(knownWidth == measured, "Incorrect achieved advance");
    return measured;
  };
  auto natural = [&](const char* const* shapers) {
    require(hb_shape_full(font, buffer, nullptr, 0, shapers), "Expected ordinary shaping");
    unsigned count;
    const auto* positions = hb_buffer_get_glyph_positions(buffer, &count);
    int width = 0;
    for (unsigned i = 0; i < count; ++i) width += positions[i].x_advance;
    return width;
  };
  prepare();
  const int width = natural(ot);
  prepare();
  require(justify(width - 50, width + 50, 0, ot) == width, "Natural width lies inside the interval");
  prepare();
  require(justify(1077, 1100, width, ot) == 1077, "Stretch to the lower edge of a range");
  auto* firstRun = hb_buffer_create();
  hb_buffer_append(firstRun, buffer, 0, -1);
  prepare();
  justify(1077, 1100, width, ot);
  require(hb_buffer_diff(buffer, firstRun, HB_CODEPOINT_INVALID, 0) == HB_BUFFER_DIFF_FLAG_EQUAL,
          "Repeated JTST shaping must reproduce the same glyphs, clusters, flags and positions");
  const auto* info = hb_buffer_get_glyph_infos(buffer, nullptr);
  const auto* firstInfo = hb_buffer_get_glyph_infos(firstRun, nullptr);
  const auto* pos = hb_buffer_get_glyph_positions(buffer, nullptr);
  const auto* firstPos = hb_buffer_get_glyph_positions(firstRun, nullptr);
  for (unsigned i = 0; i < hb_buffer_get_length(buffer); ++i)
    require(info[i].instance_id == firstInfo[i].instance_id && pos[i].instance_id == firstPos[i].instance_id,
            "Repeated JTST shaping must reproduce both instance IDs");
  hb_buffer_destroy(firstRun);
  prepare();
  require(natural(ot) == width, "A reused buffer must return to ordinary shaping");
  for (const char** available = hb_shape_list_shapers(); *available; ++available) {
    if (std::string(*available) != "fallback") continue;
    const char* fallback[] = {*available, nullptr};
    prepare();
    const int fallbackWidth = natural(fallback);
    prepare();
    require(justify(1077, 1100, 0, fallback) == fallbackWidth, "Respect a requested fallback shaper");
  }
  prepare();
  float advance = 0, value;
  hb_tag_t axis;
  require(!hb_shape_justify(font, buffer, nullptr, 0, missing, 100, 100, &advance, &axis, &value),
          "An unavailable shaper must fail");
  hb_buffer_clear_contents(buffer);
  require(justify(20, 20, 999, ot) == 0, "An empty buffer has zero advance");
  hb_buffer_destroy(buffer);
}

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  try {
    const auto project = fs::absolute(argv[1]);
    const fs::path resources{DIGITALKHATT_METAFONT_RESOURCES};
    MPFont mp;
    mp.initialize("MPGUI:=1;" + read(resources / "mfplain.mp") + read(resources / "mpost.mp") +
                      read(resources / "vmf.mp") + read(project), project);
    digitalkhatt::project::ProjectGlyphSources::load(project).registerWith(mp);
    OtLayout layout(&mp, true, true);
    require(!layout.useNormAxisValues, "A scale axis alone cannot represent the two join axes");
    layout.loadLookupFile("features.fea");
    auto* font = layout.createFont(1);
    checkPublicApi(font);
    require(shape(font, "هم", 1077).width == 1077, "A lower-priority fit must remain available");
    hb_font_destroy(font);
    layout.justTable.stretchSteps = {{true, {layout.lookups.at(layout.lookupsIndexByName.at("expa.ligadecomp.prio1"))}}};
    layout.justTable.lastGsubLookups.clear();
    font = layout.createFont(1);
    const auto natural = shape(font, "هم", 0);
    const auto wide = shape(font, "هم", 2000);
    require(natural.width == 917 && wide.width == 1136, "Madina heh–meem reference widths changed");
    for (int target : {1077, wide.width - 1}) {
      const auto result = shape(font, "هم", target);
      require(result.width == natural.width && result.glyphs == natural.glyphs,
              "A rejected group must preserve both components and their positioning");
    }
    const auto exact = shape(font, "هم", wide.width);
    require(exact.width == wide.width && exact.glyphs == wide.glyphs, "The group must fit at equality");
    hb_font_destroy(font);

    layout.loadLookupFile(argv[2]);
    auto lookup = [&](const char* name) { return layout.lookups.at(layout.lookupsIndexByName.at(name)); };
    const auto firstTable = layout.JTST();
    font = layout.createFont(1);
    const char* text = "ه ";
    const auto base = shape(font, text, 0), joined = shape(font, text, 0, true);
    require(firstTable == layout.JTST(), "JTST lookup indices must be independent of table request order");
    constexpr hb_tag_t shared = HB_TAG('b','o','t','h');
    const auto ordinary = shape(font, text, 0, false, shared);
    require(ordinary.width == base.width + 90, "Ordinary shaping must apply the shared GPOS lookup");
    require(shape(font, text, base.width + 40, false, shared).width == base.width + 40,
            "JTST must run its featureless lookup and reserve the shared lookup for step two");
    require(shape(font, text, base.width + 130, false, shared).width == base.width + 130,
            "The second GPOS step must keep the first lookup active");
    require(shape(font, text, base.width + 210).width == base.width + 210,
            "Every occurrence of a GPOS lookup in a JTST step must run");
    require(shape(font, text, 0, false, shared).advances == ordinary.advances,
            "JTST must preserve ordinary feature selection outside the call");
    hb_font_destroy(font);

    layout.justTable.stretchSteps = {{true, {lookup("widen")}}};
    font = layout.createFont(1);
    require(base.glyphs.size() == 2 && joined.glyphs.size() == 2 &&
            base.glyphs[0] == joined.glyphs[0] && joined.advances[0] - base.advances[0] == 750,
            "Changing heh must kern its unchanged space neighbour");
    require(joined.width > base.width, "Expected a positive positioned cost");
    require(shape(font, text, joined.width - 1).glyphs == base.glyphs, "Over-budget GSUB must roll back");
    require(shape(font, text, joined.width).width == joined.width, "GSUB must fit at its positioned width");
    require(shape(font, text, base.width + 1, true).glyphs == joined.glyphs, "Excessive shrink must roll back");
    require(shape(font, text, base.width, true).width == base.width, "Shrink must fit at equality");
    hb_font_destroy(font);

    layout.justTable.lastGsubLookups = {lookup("finish")};
    font = layout.createFont(1);
    const auto finished = shape(font, text, 0, false, HB_TAG('r','e','f','a'));
    require(finished.width > base.width && finished.width < joined.width, "Expected a distinct post-GSUB price");
    require(shape(font, text, finished.width - 1).glyphs == base.glyphs, "Post-GSUB over budget");
    require(shape(font, text, finished.width).glyphs == finished.glyphs, "Post-GSUB price at equality");
    hb_font_destroy(font);

    layout.justTable.stretchSteps = {{true, {lookup("split")}}};
    layout.justTable.lastGsubLookups.clear();
    font = layout.createFont(1);
    const auto split = shape(font, text, 0, false, HB_TAG('s','p','l','t'));
    require(split.glyphs.size() == 3 && split.width > base.width, "Expected a multiple substitution");
    require(shape(font, text, split.width - 1).glyphs == base.glyphs, "A rejected split must restore the buffer");
    require(shape(font, text, split.width).glyphs == split.glyphs, "GSUB split must fit at equality");
    hb_font_destroy(font);

    layout.justTable.stretchSteps = {{true, {lookup("expa.axis.space")}}};
    font = layout.createFont(1);
    const auto freeSpace = shape(font, text, 2000);
    require(freeSpace.glyphs == base.glyphs && freeSpace.width > base.width,
            "The axis alone must increase the nominal space advance");
    constexpr hb_tag_t fixedJoin = HB_TAG('a','f','i','x');
    const auto fixed = shape(font, text, 0, false, fixedJoin);
    const auto full = shape(font, text, 2000, false, fixedJoin);
    const int capacity = full.width - fixed.width;
    require(full.glyphs == fixed.glyphs && capacity == 90 && freeSpace.width - base.width == 124,
            "Cursive positioning must change the capacity of this axis-only adjustment");
    const int target = fixed.width + capacity / 2;
    const auto partial = shape(font, text, target, false, fixedJoin);
    require(partial.glyphs == fixed.glyphs && partial.width <= target && target - partial.width <= 1,
            "An intermediate axis setting must fit using the positioned capacity");
    require(shape(font, text, full.width, false, fixedJoin).instances == full.instances,
            "The entire axis range must be available at the positioned endpoint");
    hb_font_destroy(font);

    layout.justTable.shrinkSteps = {{false, {lookup("fixed.join"), lookup("first.space")}}};
    font = layout.createFont(1);
    require(shape(font, text, 1).width == fixed.width + 40, "SinglePos after CursivePos must add 40");
    hb_font_destroy(font);
    layout.justTable.shrinkSteps = {{false, {lookup("first.space"), lookup("fixed.join")}}};
    font = layout.createFont(1);
    require(shape(font, text, 1).width == fixed.width, "CursivePos after SinglePos must replace the space advance");
    hb_font_destroy(font);

    layout.justTable.stretchSteps = {{false, {lookup("first.space")}}};
    layout.justTable.shrinkSteps = {{false, {lookup("second.space")}}};
    font = layout.createFont(1);
    require(shape(font, text, base.width + 40, false, shared).width == base.width + 40,
            "A shared shrink lookup must remain reserved when the line stretches");
    hb_font_destroy(font);

    layout.justTable.shrinkSteps.clear();
    layout.allFeatures["shr1"].insert(lookup("second.space"));
    font = layout.createFont(1);
    require(shape(font, text, base.width + 130, false, HB_TAG('s','h','r','1')).width == base.width + 130,
            "An ordinary feature remains active when its lookup is outside the JTST schedule");
    hb_font_destroy(font);
    checkParameterSubstitutions(layout);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
