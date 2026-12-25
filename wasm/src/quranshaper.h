/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 * SPDX-License-Identifier: MIT
 * See LICENSE in the repository root for the full license text.
 */

#pragma once

#include "GlazeJson.h"
#include "GlyphVis.h"
#include "MPFont.h"
#include "OtLayout.h"
#include "digitalkhatt/geometry/geometry.h"
#include "digitalkhatt/layout/OptimizeLayout.h"
#include "digitalkhatt/project/GlyphSources.h"

#include <emscripten/bind.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef DIGITALKHATTWASM_STATIC_FONTS
OtLayout::FontFactory webFontFactory(const std::string& project);
#endif

struct PageResult {
  std::vector<LineLayoutInfo> page;
  std::vector<digitalkhatt::TextString> originalPage;
};

namespace {

std::string initializationStage = "not started";

std::string getInitializationStage() { return initializationStage; }

} // namespace

class OtLayoutMushaf {
public:
  OtLayoutMushaf() : OtLayoutMushaf("madina.mp") {}

  explicit OtLayoutMushaf(const std::string &fontFile)
      : OtLayoutMushaf(fontFile, unsigned(feayy::complex_chain::OutputFormat::Registers)) {}

  OtLayoutMushaf(const std::string &fontFile, unsigned complexFormat) {
    const auto format = feayy::complex_chain::checkedOutputFormat(complexFormat);
    initializationStage = "reading font assets";
    const auto read = [](const std::string &path) {
      std::ifstream file(path, std::ios::binary);
      if (!file) throw std::runtime_error("Cannot open " + path);
      return std::string{std::istreambuf_iterator<char>{file}, {}};
    };
    const std::string init = "MPGUI:=1;" + read("mfplain.mp") + read("mpost.mp") +
                             read("vmf.mp") + read(fontFile);
    initializationStage = "MetaPost initialization";
    mpFont.initialize(init, fontFile);
    initializationStage = "registering glyph sources";
    digitalkhatt::project::ProjectGlyphSources::load(fontFile).registerWith(mpFont);
    initializationStage = "OtLayout construction";
#ifdef DIGITALKHATTWASM_STATIC_FONTS
    layout = std::make_unique<OtLayout>(&mpFont, true, false, webFontFactory(fontFile));
#else
    layout = std::make_unique<OtLayout>(&mpFont, true);
#endif
    layout->complexChainFormat = format;
    layout->useNormAxisValues = false;
    initializationStage = "feature loading";
    const auto directory = std::filesystem::path(fontFile).parent_path();
    layout->parseFeatureFile((directory / "features.fea").string());
    const auto parametersPath = directory / "parameters.json";
    if (std::filesystem::exists(parametersPath)) {
      ParameterJsonObject parameters;
      const auto data = read(parametersPath.string());
      if (const auto error = glz::read_json(parameters, data)) {
        throw std::runtime_error("parameters.json: " + glz::format_error(error, data));
      }
      layout->readParameters(parameters);
    }
    initializationStage = "complete";
  }

  int executeMetapost(std::string code) {
    try {
      mpFont.execute(code);
      return 0;
    } catch (const std::exception &e) {
      std::cout << "Could not execute MetaPost glyph source!\n"
                << e.what() << '\n';
      return 1;
    }
  }

  void drawPath(std::string glyphName, emscripten::val ctx) {

    if (!mpFont.instance()) {
      std::cout << "cannot initilize mp";
    }

    for (const auto& p : mpFont.renderedGlyphs()) {
      if (p->charname == glyphName) {
        const MPGraphic*body = p->body();

        if (body) {
          edgetoHTML5Path(body, ctx);
        }

        return;
      }
    }

    std::cout << "no char";
  }

  double shapeText(std::string text, int lineWidth, float fontScalePerc,
                   bool applyJustification, bool tajweedColor,
                   bool fontExpansion, emscripten::val ctx) {

    layout->applyJustification = applyJustification;

    std::vector<std::string> stdLines;
    std::size_t start = 0;
    while (start <= text.size()) {
      std::size_t nl = text.find('\n', start);
      std::size_t end = (nl == std::string::npos) ? text.size() : nl;
      if (end > start)
        stdLines.push_back(text.substr(start, end - start));
      if (nl == std::string::npos)
        break;
      start = nl + 1;
    }

    auto justification = LineJustification::Distribute;

    if (lineWidth == 0) {
      justification = LineJustification::Center;
    }

    double fontScale = (1 << OtLayout::SCALEBY) * fontScalePerc;

    double scale = 72. / ((4800 << OtLayout::SCALEBY) * fontScalePerc);

    lineWidth = lineWidth / scale;

    auto page = layout->justifyPage(fontScale, lineWidth, lineWidth,
                                    std::move(stdLines), justification, true,
                                    tajweedColor);

    int currentyPos = 0;
    int margin = 0;
    int InterLineSpacing = layout->interLineSpacing() << OtLayout::SCALEBY;

    double maxWidth = 0;

    for (int lineIndex = 0; lineIndex < page.size(); ++lineIndex) {

      auto &line = page[lineIndex];

      int currentxPos = 0; // lineWidth + margin - line.xstartposition;

      Point lastPos{currentxPos, currentyPos};

      ctx.call<void>("save");

      ctx.call<void>("scale", scale, scale);

      ctx.call<void>("transform", 1, 0, 0, -1, lastPos.x(), lastPos.y());

      for (int glyphIndex = 0; glyphIndex < line.glyphs.size(); glyphIndex++) {

        auto &glyph = line.glyphs[glyphIndex];

        if (glyph.color) {
          auto color = glyph.color;

          ctx.set("fillStyle",
                  emscripten::val("rgb(" +
                                  std::to_string(((color >> 24) & 0xff)) + "," +
                                  std::to_string(((color >> 16) & 0xff)) + "," +
                                  std::to_string(((color >> 8) & 0xff)) + ")"));
        }

        Point pos;
        currentxPos -= glyph.x_advance;
        pos.setX(currentxPos + (glyph.x_offset));
        pos.setY(currentyPos - (glyph.y_offset));

        Point diff = pos - lastPos;
        lastPos = pos;

        ctx.call<void>("translate", diff.x(), -diff.y());

        ctx.call<void>("save");
        ctx.call<void>("scale", fontScale, fontScale);

        if (auto *outline = layout->getGlyph(glyph)) {
          edgetoHTML5Path(outline->mpPath(), ctx);
        }
        ctx.call<void>("restore");

        if (glyph.color) {
          ctx.set("fillStyle", "rgb(0,0,0)");
        }
      }

      if (currentxPos < maxWidth)
        maxWidth = currentxPos;

      currentyPos += InterLineSpacing;

      ctx.call<void>("restore");
    }

    trimAlternates();

    return -maxWidth * scale;
  }

  void displayGlyph(int glyphIndex, double leftTatweel, double righttatweel,
                    emscripten::val ctx) {

    GlyphParameters parameters;
    parameters.lefttatweel = leftTatweel;
    parameters.righttatweel = righttatweel;

    GlyphVis *glyph = layout->getGlyph(glyphIndex, parameters);

    if (glyph) {
      edgetoHTML5Path(glyph->mpPath(), ctx);
    }
  }

  void trimAlternates() { layout->trimAlternates(); }
  void clearAlternates() { layout->clearAlternates(); }

  PageResult shapeMushafPage(int pageIndex, float fontScalePerc,
                             bool tajweedColor, bool applyForce,
                             const std::vector<digitalkhatt::TextString> &lines,
                             const std::vector<double> &widthRatios,
                             const std::vector<int> &lineTypes) {
    if (pageIndex < 0 || lines.empty() || widthRatios.size() != lines.size() ||
        lineTypes.size() != lines.size()) {
      return {};
    }

    std::vector<LineToJustify> linesToJustify;
    linesToJustify.reserve(lines.size());

    for (int lineIndex = 0; lineIndex < static_cast<int>(lines.size());
         ++lineIndex) {
      int width = pageWidth;
      auto justification = LineJustification::Distribute;
      auto lineType = static_cast<LineType>(lineTypes[lineIndex]);

      bool basmalaOnFirstPages =
          (pageIndex == 0 || pageIndex == 1) && lineIndex == 1;

      if (basmalaOnFirstPages) {
        lineType = LineType::Bism;
      } else if (lineType == LineType::Sura || lineType == LineType::Bism) {
        width = 0;
        justification = LineJustification::Center;
      }


      const double widthRatio = widthRatios[lineIndex];
      if (widthRatio < 1.0) {
        width = static_cast<int>(pageWidth * widthRatio);
        justification = LineJustification::Center;
      }

      linesToJustify.push_back({lines[lineIndex], width, justification,
                                lineType, basmalaOnFirstPages});
    }

    const double emScale = (1 << OtLayout::SCALEBY) * fontScalePerc;
    const auto& catalog = layout->compiledJustificationCatalog;
    JustOption options{JustType::HarfBuzz, JustStyle::XScale};
    if (catalog && catalog->pagePolicy && catalog->linePolicy) {
      options.justType = JustType::DeclPolicy;
      // Preserve Standard shrinking where available, else use the font default.
      options.justShrinkPolicy = catalog->shrinkPolicyIndex("standard");
    }
    layout->applyJustification = true;
    auto page = layout->justifyPage(
        emScale, pageWidth, linesToJustify, pageIndex == 0, tajweedColor,
        HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES,
        options, "qpc_v2_layout");

    if (pageIndex == 0 || pageIndex == 1) {
      for (std::size_t i = 1; i < page.size(); ++i) {
        page[i].ystartposition += 3000 << OtLayout::SCALEBY;
      }
    }

    PageResult result{std::move(page), lines};
    if (applyForce) {
      optimizePage(result.page, emScale);
    }
    return result;
  }

  int mushafPageWidth() const { return pageWidth; }
  int scaleBy() const { return OtLayout::SCALEBY; }

private:
  MPFont mpFont;
  std::unique_ptr<OtLayout> layout;
  const int pageWidth = (17000 - 2 * 400) << OtLayout::SCALEBY;

  void filltoHTML5Path(mp_gr_knot h, emscripten::val ctx) {
    mp_gr_knot p, q;

    ctx.call<void>("moveTo", h->x_coord, h->y_coord);

    p = h;
    do {
      q = p->next;

      ctx.call<void>("bezierCurveTo", p->right_x, p->right_y, q->left_x,
                     q->left_y, q->x_coord, q->y_coord);

      p = q;
    } while (p != h);
    if (h->data.types.left_type != mp_endpoint) {
      ctx.call<void>("closePath");
    }
  }

  void edgetoHTML5Path(const MPGraphic*body, emscripten::val ctx) {

    if (body) {

      ctx.call<void>("beginPath");
      do {
        switch (body->type) {
        case mp_fill_code: {
          filltoHTML5Path((body)->path, ctx);

          break;
        }
        default:
          break;
        }

      } while (body = body->next);

      ctx.call<void>("fill");
    }
  }

  void optimizePage(std::vector<LineLayoutInfo> &page, double emScale) {
    using namespace geometry;

    std::unordered_map<GlyphVis *, GeometrySet> glyphToPolys;
    const auto &classes = layout->glyphClasses();
    const auto &marks = digitalkhatt::layout::classesOrEmpty(classes, "marks");
    const auto &topmarks =
        digitalkhatt::layout::classesOrEmpty(classes, "topmarks");
    const auto &lowmarks =
        digitalkhatt::layout::classesOrEmpty(classes, "lowmarks");
    const auto &waqfmarks =
        digitalkhatt::layout::classesOrEmpty(classes, "waqfmarks");
    const auto &topdotmarks =
        digitalkhatt::layout::classesOrEmpty(classes, "topdotmarks");
    const auto &downdotmarks =
        digitalkhatt::layout::classesOrEmpty(classes, "downdotmarks");

    auto isTopMark = [&](const std::string &name) {
      return topmarks.contains(name) || waqfmarks.contains(name) ||
             topdotmarks.contains(name);
    };

    std::vector<std::vector<digitalkhatt::layout::GlyphInstance>> pageGlyphs;
    pageGlyphs.reserve(page.size());
    for (int lineIndex = 0; lineIndex < static_cast<int>(page.size());
         ++lineIndex) {
      auto &line = page[lineIndex];
      auto &lineGlyphs = pageGlyphs.emplace_back();
      lineGlyphs.reserve(line.glyphs.size());

      const auto xScale = line.fontSize * line.xscale;
      const auto yScale = line.fontSize;
      int currentX = -line.xstartposition;
      int currentY =
          -(line.ystartposition - (OtLayout::TopSpace << OtLayout::SCALEBY));
      digitalkhatt::layout::GlyphInstance *currentBase = nullptr;
      digitalkhatt::layout::GlyphInstance *previousBase = nullptr;

      for (int glyphIndex = 0;
           glyphIndex < static_cast<int>(line.glyphs.size()); ++glyphIndex) {
        auto &glyphLayout = line.glyphs[glyphIndex];
        const auto &glyphName = layout->glyphNamePerCode[glyphLayout.codepoint];
        auto *glyphVis = layout->getGlyph(glyphLayout);

        auto glyphToPoly = glyphToPolys.find(glyphVis);
        if (glyphToPoly == glyphToPolys.end()) {
          auto cubics = getGlyphCubic(glyphVis->mpPath());
          auto geometry =
              marks.contains(glyphName)
                  ? buildPolyFromCubics(cubics, CUBIC_FLATNESS_TOLERANCE)
                  : buildConvexPartsFromCubics(cubics,
                                               CUBIC_FLATNESS_TOLERANCE);
          glyphToPoly =
              glyphToPolys.emplace(glyphVis, geometry.scaled(emScale, emScale))
                  .first;
        }

        currentX -= glyphLayout.x_advance * line.xscale;
        auto &glyph = lineGlyphs.emplace_back();
        glyph.isMark = marks.contains(glyphName);
        glyph.isTopMark = isTopMark(glyphName);
        glyph.lineY = currentY;
        glyph.baseX = currentX + glyphLayout.x_offset * line.xscale;
        glyph.baseY = currentY + glyphLayout.y_offset;
        glyph.glyphLayout = &glyphLayout;
        glyph.metrics = {glyphVis->width, glyphVis->height, glyphVis->bbox.llx,
                         glyphVis->bbox.urx};
        glyph.glyphName = glyphName;
        glyph.lineIndex = lineIndex;
        glyph.glyphIndex = glyphIndex;
        if (xScale == 1 && yScale == 1) {
          glyph.geom = &glyphToPoly->second;
        } else {
          glyph.geomScaled = glyphToPoly->second.scaled(xScale, yScale);
        }
        glyph.prevBase = currentBase;
        if (!glyph.isMark) {
          previousBase = currentBase;
          currentBase = &glyph;
          if (previousBase)
            previousBase->nextBase = currentBase;
        }
      }
    }

    auto solverClasses = classes;
    if (!solverClasses.contains("lowerMarkGapExcludedBases")) {
      solverClasses["lowerMarkGapExcludedBases"] = {"hah.isol", "hah.fina", "ain.fina"};
    }
    digitalkhatt::layout::OptParams solverParams;
    digitalkhatt::layout::optimizePage(pageGlyphs, solverClasses, solverParams);

    for (int lineIndex = 0; lineIndex < static_cast<int>(page.size());
         ++lineIndex) {
      for (int glyphIndex = 0;
           glyphIndex < static_cast<int>(page[lineIndex].glyphs.size());
           ++glyphIndex) {
        auto &glyphLayout = page[lineIndex].glyphs[glyphIndex];
        const auto &glyph = pageGlyphs[lineIndex][glyphIndex];
        digitalkhatt::layout::applySolvedGlyphOffsets(glyphLayout, glyph, page[lineIndex].xscale);
      }
    }
  }
};
