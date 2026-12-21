#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>

#include "hb-font.hh"
#include "FeaParser/driver.h"
#include "FeaParser/feaast.h"
#include "MPFont.h"
#include "automedina.h"
#include "Layout/GlyphVis.h"
#include "Layout/Lookup.h"
#include "Layout/OtLayout.h"
#include "Layout/Subtable.h"
#include "digitalkhatt/project/GlyphSources.h"

namespace fs = std::filesystem;

static std::string read(const fs::path& path) {
  std::ifstream stream(path);
  if (!stream) throw std::runtime_error("Cannot read " + path.string());
  return {std::istreambuf_iterator<char>{stream}, {}};
}

// Exercise shared subset resolution independently of the selected font's policy.
class AnchorGroups : public Automedina {
 public:
  AnchorGroups(OtLayout& layout, MPFont& font) : Automedina(&layout, &font, true) {
    classes["marks_topmarks"] = {"smallhighyeh", "smallhighwaw", "fatha"};
    classes["marks_smallletters"] = {"smallhighyeh", "smallhighwaw"};
    for (const auto& [name, members] : classes) layout.addClass(name, members);
  }
  Lookup* getLookup(std::string) override { return nullptr; }
  CalcAnchor getanchorCalcFunctions(std::string, Subtable*) override { return {}; }
  using Automedina::resolveMarkClassAnchor;
};

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  try {
    const auto project = fs::absolute(argv[1]);
    const fs::path resources{DIGITALKHATT_METAFONT_RESOURCES};
    MPFont font;
    font.initialize("MPGUI:=1;" + read(resources / "mfplain.mp") +
        read(resources / "mpost.mp") + read(resources / "vmf.mp") + read(project), project);
    digitalkhatt::project::ProjectGlyphSources::load(project).registerWith(font);
    OtLayout layout(&font, true, false);
    // Use native coordinates for the font’s multi-axis substitutions.
    layout.useNormAxisValues = false;
    layout.loadLookupFile((project.parent_path() / "features.fea").string());
    {
      feayy::FeaContext context(&layout);
      feayy::Driver driver(context);
      if (!driver.parse_string(R"(
          lookup test.advance {
            feature kern;
            pos alef.isol <0 0 15 0>;
          } test.advance;
          lookup test.explicit {
            feature mark;
            pos base [alef.isol] <anchor 10 900> markClass fatha <anchor 0 0> @test;
            pos base [reh.fina] <anchor 20 800> markClass fatha <anchor 0 0> @test;
            pos base [alef.isol] <anchor 30 700> markClass fatha <anchor 0 0> @test;
            pos base [waw.isol] <anchor 40 600> markClass fatha <anchor 0 1> @test;
          } test.explicit;
      )")) throw std::runtime_error("Cannot parse explicit anchor test");
      feayy::LookupDefinitionVisitor visitor(&layout, context);
      context.lookups.at("test.explicit")->accept(visitor);
      context.lookups.at("test.advance")->accept(visitor);
      const auto& parts = layout.lookups.at(layout.lookupsIndexByName.at("test.explicit"))->subtables;
      if (parts.size() != 3) throw std::runtime_error("Only disjoint bases with identical marks may share a subtable");
      auto* first = dynamic_cast<MarkBaseSubtable*>(parts.front());
      if (!first || first->getBaseAnchor("alef.isol", "test", {}) != Point{10, 900} ||
          first->getBaseAnchor("reh.fina", "test", {}) != Point{20, 800})
        throw std::runtime_error("Grouped mark-to-base rows lost their individual coordinates");

      layout.getGPOS();
      hb_cursive_anchor_context_t request{};
      request.type = hb_cursive_anchor_context_t::mark;
      request.lookup_index = layout.gposlookupsIndexByName.at("test.explicit");
      request.glyph_id = layout.glyphCodePerName.at("fatha");
      request.base_glyph_id = layout.glyphCodePerName.at("alef.isol");
      using Font = std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)>;
      Font page(layout.createPageFont(1, true, true), hb_font_destroy);
      int calls = 0;
      auto& group = first->classes.at("test");
      group.markfunction = [&](std::string, std::string, Point adjust, GlyphParameters p) {
        ++calls;
        return Point{int(p.lefttatweel * 8), 0} + adjust;
      };
      auto origin = [&](double width) {
        hb_glyph_info_t info{};
        layout.setGlyphParameters(info, {.lefttatweel = width});
        request.instance_id = info.instance_id;
        hb_position_t x, y;
        if (!page->get_cursive_anchor(&request, &x, &y)) throw std::runtime_error("Missing mark origin");
        return x;
      };
      if (origin(0.375) != 3 || origin(0.625) != 5 || origin(0.375) != 3 || calls != 2)
        throw std::runtime_error("Only identical mark instances should reuse an origin");
      group.markparameters["fatha"] = Point{10, 0};
      page.reset(layout.createPageFont(1, false, true));
      if (origin(0.375) != 13) throw std::runtime_error("A new page must see edited mark origins");
      group.markfunction = {};

      // Native page fonts must distinguish trial joins from neutral advances.
      const auto trialWidth = [&](double left) {
        hb_glyph_info_t info{};
        info.codepoint = layout.glyphCodePerName.at("behshape.init");
        layout.setGlyphParameters(info, {.lefttatweel = left});
        hb_position_t width;
        hb_font_get_glyph_h_advances(page.get(), 1, &info.codepoint, sizeof(info), &width, sizeof(width));
        return width;
      };
      const auto neutral = trialWidth(0);
      const auto extended = trialWidth(1);
      if (extended <= neutral || trialWidth(1) != extended || trialWidth(0) != neutral)
        throw std::runtime_error("Trial advances must follow the current glyph instance");
      auto& base = layout.glyphs.at("behshape.init");
      base.width += 10;
      page.reset(layout.createPageFont(1, false, true));
      if (trialWidth(0) != neutral + 10) throw std::runtime_error("A new page must see edited advances");
      base.width -= 10;

      // A calculated row can depend on the edited row without being dirty
      // itself, as in Old Madina's stretched fatha.
      auto* dependent = static_cast<MarkBaseSubtable*>(parts.at(1));
      dependent->classes.at("test").markfunction = [first](std::string name, std::string cls, Point, GlyphParameters params) {
        return first->getMarkAnchor(name, cls, params);
      };
      layout.getGSUB();
      const auto before = layout.getGPOS();
      auto checkRefresh = [&](const auto& previous) {
        layout.refreshPositioning();
        const auto updated = layout.gpos_array;
        if (updated == previous || updated != layout.getGPOS())
          throw std::runtime_error("Positioning refresh disagrees with a full GPOS rebuild");
        return updated;
      };
      group.markparameters["fatha"] = Point{25, 12};
      first->markDirty();
      const auto edited = checkRefresh(before);
      auto* advance = static_cast<SingleAdjustmentSubtable*>(
          layout.lookups.at(layout.lookupsIndexByName.at("test.advance"))->subtables.front());
      advance->parameters[request.base_glyph_id].xAdvance = 42;
      advance->markDirty();
      const auto wider = checkRefresh(edited);
      advance->parameters.clear();
      advance->markDirty();
      if (checkRefresh(wider) != edited) throw std::runtime_error("Undo left a stale advance");
    }
    Lookup lookup(&layout);
    lookup.name = "test.anchor.precedence";
    MarkBaseSubtable table(&lookup);
    table.name = "probe";
    const std::string className = "testmarkclass";
    const auto scopedName = lookup.name + "_" + className;
    auto& glyph = layout.glyphs.at("alef.isol");
    auto& markClass = table.classes[className];
    markClass.baseparameters[glyph.name] = Point{7, 11};
    markClass.markparameters[glyph.name] = Point{13, 17};
    auto put = [&](const std::string& name, Point point) {
      glyph.anchors.insert_or_assign({name, GlyphVis::AnchorType::MarkAnchor},
          GlyphVisAnchor{point, int(GlyphVis::AnchorType::MarkAnchor)});
    };
    auto erase = [&](const std::string& name) {
      glyph.anchors.erase({name, GlyphVis::AnchorType::MarkAnchor});
    };
    auto check = [&](Point anchor, const char* message) {
      if (table.getBaseAnchor(glyph.name, className, {}) != anchor + Point{7, 11} ||
          table.getMarkAnchor(glyph.name, className, {}) != anchor + Point{13, 17})
        throw std::runtime_error(message);
    };
    markClass.basefunction = markClass.markfunction = [](
        std::string, std::string, Point adjust, GlyphParameters) {
      return Point{700, 800} + adjust;
    };
    put(className, Point{100, 200});
    put(scopedName, Point{300, 400});
    put(lookup.name, Point{500, 600});
    check(Point{300, 400}, "Lookup/class anchor must override the shared class anchor in both roles");
    const auto rolePrefix = lookup.name + "_" + table.name + "_" + className;
    put(rolePrefix + "_base", Point{40, 50});
    put(rolePrefix + "_mark", Point{60, 70});
    check(Point{300, 400}, "Existing lookup/class overrides must retain precedence over role defaults");
    erase(scopedName);
    erase(className);
    erase(lookup.name);
    if (table.getBaseAnchor(glyph.name, className, {}) != Point{47, 61} ||
        table.getMarkAnchor(glyph.name, className, {}) != Point{73, 87})
      throw std::runtime_error("Explicit roles must remain distinct when one glyph serves both roles");
    erase(rolePrefix + "_base");
    erase(rolePrefix + "_mark");
    put(className, Point{100, 200});
    put(lookup.name, Point{500, 600});
    check(Point{100, 200}, "Shared class anchor must override the lookup-wide fallback");
    erase(className);
    check(Point{500, 600}, "Lookup-wide anchor must override calculation functions");
    erase(lookup.name);
    check(Point{700, 800}, "Calculation fallback must retain per-role adjustments");
    markClass.basefunction = markClass.markfunction = {};
    markClass.baseanchors[glyph.name] = markClass.markanchors[glyph.name] = Point{900, 1000};
    check(Point{900, 1000}, "Stored coordinates must remain the final fallback");
    AnchorGroups groups(layout, font);
    auto groupBase = [&] {
      return groups.resolveMarkClassAnchor(glyph, table, className, true)
          .value_or(Point{900, 1000}) + Point{7, 11};
    };
    auto groupMark = [&] {
      return groups.resolveMarkClassAnchor(glyph, table, className, true, "mark")
          .value_or(Point{900, 1000}) + Point{13, 17};
    };
    markClass.markCodes = {layout.glyphCodePerName.at("smallhighyeh")};
    groups.prepareAnchorResolution();
    put("marks_topmarks", Point{100, 200});
    put("marks_smallletters", Point{300, 400});
    if (groupBase() != Point{907, 1011})
      throw std::runtime_error("A lookup-qualified group must not leak into another lookup");
    lookup.name = "marks";
    groups.prepareAnchorResolution();
    if (groupBase() != Point{307, 411})
      throw std::runtime_error("The smallest containing lookup-qualified group must win");
    erase("marks_smallletters");
    if (groupBase() != Point{107, 211})
      throw std::runtime_error("A missing narrower group must allow the broader authored group");
    if (groupMark() != Point{913, 1017})
      throw std::runtime_error("Recipient group points must not replace attached-mark origins");
    put("marks_topmarks_mark", Point{200, 300});
    put("marks_smallletters_mark", Point{400, 500});
    if (groupMark() != Point{413, 517})
      throw std::runtime_error("The narrowest authored incoming group must retain mark adjustments");
    if (groupBase() != Point{107, 211})
      throw std::runtime_error("Incoming group points must not replace recipient points");
    markClass.markCodes.insert(layout.glyphCodePerName.at("fatha"));
    groups.prepareAnchorResolution();
    if (groupMark() != Point{213, 317})
      throw std::runtime_error("Incoming groups must contain the entire positioning class");
    const auto incomingOverride = lookup.name + "_" + table.name + "_" + className + "_mark";
    put(incomingOverride, Point{800, 900});
    if (table.getMarkAnchor(glyph.name, className, {}) != Point{813, 917})
      throw std::runtime_error("An explicit incoming role anchor must override subset matching");
    erase(incomingOverride);
    lookup.name = "test.anchor.precedence";
    groups.prepareAnchorResolution();
    if (groupMark() != Point{913, 1017})
      throw std::runtime_error("Lookup-scoped incoming groups must not leak into another lookup");
    std::cout << "Mark anchor precedence and adjustments passed for both attachment roles\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
