#include "MPFont.h"
#include "OtLayout.h"
#include "GlyphVis.h"
#include "digitalkhatt/project/GlyphSources.h"

#include <fstream>
#include <iostream>
#include <stdexcept>

// Use MPLib's independent PostScript backend as an oracle for nontrivial pens.
extern "C" mp_edge_object* mp_gr_export(MP, mp_edge_header_node);

namespace {
void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

std::string read(const std::filesystem::path& file) {
  std::ifstream input(file);
  if (!input) throw std::runtime_error(file.string());
  return {std::istreambuf_iterator<char>(input), {}};
}

void checkPath(mp_gr_knot first, mp_gr_knot reference) {
  require(bool(first) == bool(reference), "Missing path");
  if (!first) return;
  auto a = first, b = reference;
  do {
    require(a->x_coord == b->x_coord && a->y_coord == b->y_coord &&
            a->left_x == b->left_x && a->left_y == b->left_y &&
            a->right_x == b->right_x && a->right_y == b->right_y &&
            a->data.info == b->data.info && a->originator == b->originator,
            "Changed knot geometry or metadata");
    a = a->next;
    b = b->next;
    require((a == first) == (b == reference), "Changed knot count");
  } while (a != first);
}

void checkDrawing(const MPGlyph& picture, const mp_edge_object& reference) {
  auto a = picture.body();
  auto b = reference.body;
  bool sawClip = false, sawEnvelope = false, sawDash = false;
  while (a && b) {
    require(a->type == b->type, "Changed command order");
    if (a->type == mp_start_clip_code) {
      sawClip = true;
      checkPath(a->path, reinterpret_cast<mp_clip_object*>(b)->path_p);
    } else if (a->type == mp_fill_code) {
      const auto& x = *a;
      auto& y = *reinterpret_cast<mp_fill_object*>(b);
      checkPath(x.path, y.path_p);
      checkPath((x.pen ? x.pen->path : nullptr), y.pen_p);
      checkPath((x.pen ? x.pen->reverse : nullptr), y.htap_p);
      sawEnvelope |= (x.pen ? x.pen->reverse : nullptr) != nullptr;
      require(x.colorModel == y.color_model && x.color.a_val == y.color.a_val &&
              x.color.b_val == y.color.b_val && x.color.c_val == y.color.c_val, "Changed fill color");
    } else if (a->type == mp_stroked_code) {
      const auto& x = *a;
      auto& y = *reinterpret_cast<mp_stroked_object*>(b);
      checkPath(x.path, y.path_p);
      checkPath((x.pen ? x.pen->path : nullptr), y.pen_p);
      require(x.lineCap == y.lcap && x.lineJoin == y.ljoin && (x.pen && !x.pen->dashes.empty()) == bool(y.dash_p), "Changed stroke");
      if (y.dash_p) {
        sawDash = true;
        require(x.pen->dashOffset == y.dash_p->offset, "Changed dash offset");
        for (size_t i = 0; i < x.pen->dashes.size(); ++i)
          require(x.pen->dashes[i] == y.dash_p->array[i], "Changed dash array");
        require(y.dash_p->array[x.pen->dashes.size()] == -1, "Changed dash count");
      }
    }
    a = a->next;
    b = b->next;
  }
  require(!a && !b && sawClip && sawEnvelope && sawDash, "Incomplete graphic command coverage");
}
void checkLayoutRanges(const std::string& runtime, const std::filesystem::path& project) {
  MPFont font;
  font.initialize(runtime + read(project), project);
  digitalkhatt::project::ProjectGlyphSources::load(project).registerWith(font);
  const std::string source = R"(
    defchar(rangeprobe,-1,100,-1,-1);
      glyphParamRange[0] := (-1,3);
      glyphParamRange[37] := (-2,4);
      fill (0,0)--(10 + (params37 ?? 0),5)--(0,10)--cycle;
    enddefchar;)";
  font.registerGlyphSource("rangeprobe", source, "defchar", -1);
  font.execute(source);
  OtLayout layout(&font, true, false);
  const auto& limits = layout.expandableGlyphs.at("rangeprobe");
  require(limits.minLeft == -1 && limits.maxLeft == 3 && limits.minRight == 0 && limits.maxRight == 0,
          "A new glyph must publish its own limits without a layout registration");
  const auto slot = layout.axisRegistry.add("sparse", 37);
  GlyphParameters coordinates;
  coordinates.set(slot, 9);
  auto code = layout.glyphs.at("rangeprobe").charcode;
  const auto previousScratch = font.renderedGlyph(MPFont::AlternateScratchCode);
  auto* alternate = layout.getAlternate(code, coordinates);
  require(alternate->parameters.value(slot) == 4, "Native alternate ignored a sparse parameter bound");
  coordinates.set(slot, 4);
  require(layout.getAlternate(code, coordinates, false, true) == alternate, "Clamped coordinates must share an alternate");
  const auto wide = coordinates;
  const auto* outline = alternate->mpPath();
  coordinates.set(slot, -2);
  const auto reservedName = "rangeprobe.added_" + std::to_string(layout.glyphNamePerCode.rbegin()->first + 1);
  layout.glyphs[reservedName].width = 123;
  auto* published = layout.getAlternate(code, coordinates, true, true);
  require(outline && alternate->mpPath() == outline && published->mpPath() != outline &&
          published->bbox.urx != alternate->bbox.urx && published == &layout.glyphs.at(published->name),
          "Generating a published alternate replaced the cached outline");
  require(published->name != reservedName && layout.glyphs.at(reservedName).width == 123,
          "Publishing an alternate replaced an existing named glyph");
  require(font.renderedGlyph(MPFont::AlternateScratchCode) == previousScratch,
          "Layout generation overwrote the font's scratch snapshot");
  GlyphParameters middle;
  middle.set(slot, 2);
  layout.getAlternate(code, middle, false, true);
  layout.trimAlternates(2);
  const auto& equivalents = layout.getSubstEquivGlyphs(code);
  require(equivalents.contains(middle) && layout.getAlternate(code, wide) == alternate,
          "Trimming at capacity must preserve both temporary glyphs");
  layout.trimAlternates(1);
  require(!equivalents.contains(middle) && equivalents.at(wide) == alternate &&
          layout.getAlternate(code, wide)->mpPath() == outline && equivalents.at(coordinates) == published,
          "Trimming must evict the least recently used temporary glyph and only its own reference");
  layout.getAlternate(code, middle, false, true);
  layout.getAlternate(code, wide, false, true);
  layout.trimAlternates(1);
  require(!equivalents.contains(middle) && equivalents.at(wide) == alternate,
          "A substitution-equivalent hit must refresh the temporary glyph");
  layout.clearAlternates();
  require(!equivalents.contains(wide) && equivalents.at(coordinates) == published && published->mpPath(),
          "Clearing temporary alternates invalidated a published glyph or retained a dangling reference");
  require(layout.getAlternate(code, wide)->mpPath(), "Could not regenerate a cleared alternate");
  for (const auto* name : {"qaf.isol", "behshape.isol"}) {
    const auto drawing = font.renderedGlyph(layout.glyphs.at(name).charcode);
    const auto& accepted = layout.expandableGlyphs.at(name);
    require(drawing->range(0)->minimum == accepted.minLeft && drawing->range(0)->maximum == accepted.maxLeft,
            "Native limits differ from the shipped Madina glyph");
  }
}

void checkAlternateShipout(MPFont& font, std::unique_ptr<const MPGlyph>& drawing) {
  font.execute("beginchar(alternatechar,-1,11,-1,-1); endchar;");
  const auto scratch = font.renderedGlyph(MPFont::AlternateScratchCode);
  const auto* fontContext = mp_userdata(font.instance());
  const std::span<const std::pair<unsigned, double>> defaults;
  drawing = font.generateAlternate("child", defaults,
      R"(if substring (0,1) of (readfrom "mpost.mp") <> "%": errmessage "Missing project input"; fi
         closefrom "mpost.mp";
         beginchar(alternatechar,-1,40,-1,-1); endchar;
         beginchar(sideglyph,-1,72,-1,-1); endchar;)");
  const auto side = font.renderedGlyph(static_cast<int>(font.numericVariable("sideglyph")));
  require(drawing && drawing->width == 40 && side && side->width == 72 &&
          font.renderedGlyph(MPFont::AlternateScratchCode) == scratch,
          "Shipout did not route the requested picture to its owner");
  for (const auto* source : {"message \"no shipout\";",
                              "beginchar(alternatechar,-1,55,-1,-1); endchar; errmessage \"test failure\";"}) {
    bool failed = false;
    try { drawing = font.generateAlternate("child", defaults, source); }
    catch (const std::runtime_error&) { failed = true; }
    require(failed && drawing && drawing->width == 40 && mp_userdata(font.instance()) == fontContext,
            "A failed request replaced an alternate or retained its execution context");
  }
  drawing = font.generateAlternate("child", 1, 0, 0, 0, 0, 0, {}, 70001);
  require(drawing && drawing->charcode == 70001 && !font.renderedGlyph(70001) &&
          font.numericVariable("alternatechar") == MPFont::AlternateScratchCode,
          "An alternate with a custom character code escaped its capture");
  font.execute("beginchar(alternatechar,-1,88,-1,-1); endchar;");
  require(font.renderedGlyph(MPFont::AlternateScratchCode)->width == 88 && drawing->charcode == 70001,
          "Ordinary shipout after generation changed the independently owned alternate");
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2 && argc != 3) return 2;
  try {
    std::filesystem::path resources = argv[1];
    const auto runtime = "MPGUI:=1;" + read(resources/"mfplain.mp") + read(resources/"mpost.mp") +
                         read(resources/"vmf.mp");
    if (argc == 3) { checkLayoutRanges(runtime, argv[2]); return 0; }
    MPGlyphPtr captured;
    std::weak_ptr<const MPFontGlyphInfo> shipout;
    std::unique_ptr<const MPGlyph> alternate;
    {
      MPFont font;
      font.initialize(runtime, resources/"vmf.mp");
      font.setControlledPictureNames({"construction"});
      font.execute(R"(
        params0 := params1 := 0;
        picture shortdash; shortdash := nullpicture;
        addto shortdash doublepath (0,0)--(3,0);
        defchar(child,65,30,-1,-1);
          glyphParamRange[17] := (-1,2);
          fill (0,0)--(10,0)--(0,10)--cycle;
        enddefchar;
        defchar(probe,66,100,-1,-1);
          glyphParamRange[0] := (-3,2);
          glyphParamRange[37] := (75,125);
          glyphParamRange[37] := (80,120);
          child_(0,0);
          currentpicture := nullpicture;
          addto currentpicture contour unitsquare scaled 20 withpen
            makepen ((-2,-1)--(3,-1)--(0,4)--cycle) withcolor (0.25,0.5,0.75);
          draw (0,0)..(20,10) withpen pencircle scaled 2 dashed shortdash;
          clip currentpicture to unitsquare scaled 40;
          picture construction; construction := currentpicture;
          picture construction.vmfSourceCapture; construction.vmfSourceCapture := currentpicture;
          picture vmfFinalSourceCapture; vmfFinalSourceCapture := currentpicture;
        enddefchar;
      )");
      const auto code = static_cast<int>(font.numericVariable("probe"));
      auto info = font.glyphInfo(code);
      captured = font.renderedGlyph(code);
      require(info && captured.get() == &info->currentPicture &&
              !info.owner_before(captured) && !captured.owner_before(info),
              "The published picture must share the lifetime of its shipout");
      shipout = info;
      require(captured && captured->parameterRanges().size() == 2 && !captured->range(17),
              "A component leaked its parameter bounds into its parent");
      require(captured->range(0)->minimum == -3 && captured->range(37)->maximum == 120,
              "A sparse or repeated parameter bound was lost at shipout");
      const auto* construction = info->picture("construction");
      require(construction && !info->picture("missing") && !font.glyphInfo(-1), "Unexpected picture lookup");
      auto raw = static_cast<mp_edge_header_node>(mp_named_picture(font.instance(), "construction"));
      std::unique_ptr<mp_edge_object, decltype(&mp_gr_toss_objects)> reference(
          mp_gr_export(font.instance(), raw), mp_gr_toss_objects);
      checkDrawing(*construction, *reference);
      checkDrawing(info->controlledPictureSources.at("construction"), *reference);
      checkDrawing(info->controlledPictureSources.at(""), *reference);
      font.execute("beginchar(probe,66,30,-1,-1); child_(0,0); endchar;");
      auto replacement = font.renderedGlyph(captured->charcode);
      require(replacement != captured && replacement->parameterRanges().empty(), "Stale bounds after shipout");
      info.reset();
      checkDrawing(*construction, *reference);
      checkAlternateShipout(font, alternate);
    }
    require(captured->width == 100 && captured->body() && captured->range(37)->minimum == 80 &&
            std::string_view(captured->charname) == "probe", "Glyph lifetime depends on the interpreter");
    {
      const auto retained = shipout.lock();
      require(retained && retained->controlledPictureSources.at("construction").body()->path &&
              retained->picture("construction")->body()->path, "The old shipout lost its layer knots");
    }
    captured.reset();
    require(shipout.expired(), "The old shipout still has an owner");
    require(alternate && alternate->body() && alternate->charcode == 70001 && alternate->range(17),
            "The alternate's picture or ranges depended on the interpreter");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
