/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 * SPDX-License-Identifier: MIT
 * See LICENSE in the repository root for the full license text.
 */

#include "GlyphVis.h"
#include "OtLayout.h"


#include <cmath>
#include <utility>

#include "automedina/automedina.h"
#include "metafont.h"

bool GlyphVis::isColored() {
  return glyphtype == GlyphType::GlyphTypeColored;
}

GlyphVis* GlyphVis::getColoredGlyph() {
  GlyphVis* coloredGlyph = nullptr;

  if (!coloredglyph.empty()) {
    if (m_otLayout->glyphs.contains(coloredglyph)) {
      coloredGlyph = &m_otLayout->glyphs[coloredglyph];
    }
  }

  return coloredGlyph;
}

GlyphType GlyphVis::getGlypfType() {
  return glyphtype;
}

GlyphVis* GlyphVis::getAlternate(GlyphParameters parameters) {
  if (m_otLayout != nullptr && !parameters.isDefault()) {
    return m_otLayout->getAlternate(charcode, parameters);
  } else {
    return this;
  }
}

bool GlyphVis::isAyaNumber() {
  return (charcode >= Automedina::AyaNumberCode && charcode <= Automedina::AyaNumberCode + 286);
}
GlyphVis::GlyphVis(OtLayout* otLayout, MPGlyphPtr edge)
    : sourcePicture_(std::move(edge)), m_otLayout(otLayout) {
  if (sourcePicture_) readPicture(*sourcePicture_);
}

GlyphVis::GlyphVis(OtLayout* otLayout, std::string_view glyphName,
                   const GlyphParameters& coordinates, std::string_view source)
    : parameters(coordinates), expanded(true), m_otLayout(otLayout) {
  const auto& axes = otLayout->axisRegistry.axes();
  std::vector<std::pair<unsigned, double>> values;
  values.reserve(axes.size());
  for (digitalkhatt::GlyphAxisId i = 0; i < axes.size(); ++i)
    values.emplace_back(axes[i].metaPostIndex, parameters.value(i));
  alternatePicture_ = otLayout->font->generateAlternate(glyphName, values, source);
  readPicture(*alternatePicture_);
}

void GlyphVis::readPicture(const MPGlyph& edge) {
  this->name = edge.charname;
  if (!edge.originalglyph.empty() && this->name != edge.originalglyph)
    originalglyph = edge.originalglyph;

  charcode = edge.charcode;
  unicode = edge.unicode;
  width = edge.width;
  height = edge.height;
  depth = edge.depth;
  charlt = edge.charlt;
  charrt = edge.charrt;
  coloredglyph = edge.coloredglyph;
  glyphtype = (GlyphType)edge.glyphtype;

  if (edge.body() == nullptr) {
    bbox.llx = 0;
    bbox.lly = 0;
    bbox.urx = 0;
    bbox.ury = 0;
  } else {
    bbox.llx = edge.minx;
    bbox.lly = edge.miny;
    bbox.urx = edge.maxx;
    bbox.ury = edge.maxy;
  }
  double intpart;
  if (!std::isnan(edge.xleftanchor)) {
    if (std::modf(edge.xleftanchor, &intpart) != 0.0 || std::modf(edge.yleftanchor, &intpart) != 0.0) {
      int stop = 5;
    }
    leftAnchor = Point(round(edge.xleftanchor), round(edge.yleftanchor));
  }
  if (!std::isnan(edge.xrightanchor)) {
    if (std::modf(edge.xrightanchor, &intpart) != 0.0 || std::modf(edge.yrightanchor, &intpart) != 0.0) {
      int stop = 5;
    }
    rightAnchor = Point(round(edge.xrightanchor), round(edge.yrightanchor));
  }

  // matrix = getMatrix(m_otLayout->mp, charcode);
  matrix = {edge.xpart, edge.ypart};

  for (const auto& anchor : edge.anchors()) {
    // auto type = anchor.type == (int)AnchorType::EntryAnchorRTL ? AnchorType::EntryAnchor : (anchor.type == (int)AnchorType::ExitAnchorRTL ? AnchorType::ExitAnchor : (AnchorType)anchor.type);
    anchors.insert_or_assign({anchor.name, (AnchorType)anchor.type},
                             GlyphVisAnchor{Point(anchor.x, anchor.y), anchor.type});
  }
}

bool GlyphVis::conatinsAnchor(const std::string& name, AnchorType type) const {
  return anchors.contains({name, type});
}

Point GlyphVis::getAnchor(const std::string& name, AnchorType type) const {
  const auto anchor = anchors.find({name, type});
  return anchor != anchors.end() ? anchor->second.anchor : Point{};
}
