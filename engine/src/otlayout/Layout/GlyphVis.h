/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 * SPDX-License-Identifier: MIT
 * See LICENSE in the repository root for the full license text.
 */

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include "commontypes.h"
#include "metafont.h"
#include "MPGlyph.h"


class OtLayout;

struct GlyphVisAnchor {
  Point anchor;
  int type;
};

enum class GlyphType {
  Unknown = 0,
  GlyphTypeBase = 1,
  GlyphTypeLigature = 2,
  GlyphTypeMark = 3,
  GlyphTypeComponent = 4,
  GlyphTypeColored = 5,
  GlyphTypeTemp = 6,
};

class GlyphVis {
 public:
  struct BBox {
    double llx = 0;
    double lly = 0;
    double urx = 0;
    double ury = 0;
  };

  GlyphVis(OtLayout* otLayout, MPGlyphPtr edge);
  GlyphVis(OtLayout* otLayout, std::string_view glyphName,
           const GlyphParameters& coordinates, std::string_view source);
  GlyphVis() = default;

  bool isAyaNumber();

  std::string name;
  std::string originalglyph;
  // Authoritative provenance for a generated parameterized instance. Unlike
  // originalglyph, this does not depend on a generated name or MetaPost
  // metadata and can identify glyph code 0.
  std::optional<std::uint16_t> sourceGlyphCode;
  std::string coloredglyph;
  GlyphType glyphtype = GlyphType::Unknown;
  int charcode = 0;
  int unicode = -1;
  double width = 0;
  double height = 0;
  double depth = 0;
  double charlt = 0;
  double charrt = 0;
  // Full coordinates used to generate an alternate outline. charlt/charrt are
  // retained for compatibility and diagnostics, but are insufficient once an
  // exported glyph also carries body or future axes.
  GlyphParameters parameters;
  BBox bbox;
  std::optional<Point> leftAnchor;
  std::optional<Point> rightAnchor;

  const MPGraphic* mpPath() const {
    const auto* glyph = picture();
    return glyph ? glyph->layoutBody() : nullptr;
  }

  std::span<const MPParameterRange> parameterRanges() const {
    const auto* glyph = picture();
    return glyph ? glyph->parameterRanges() : std::span<const MPParameterRange>{};
  }
  const MPGlyphPtr& sourcePicture() const { return sourcePicture_; }

  enum class AnchorType {
    MarkAnchor = 1,
    EntryAnchor = 2,
    ExitAnchor = 3,
    EntryAnchorRTL = 4,
    ExitAnchorRTL = 5,
    Anchor = 6,
  };
  struct AnchorKey {
    std::string name;
    AnchorType type;
    bool operator<(const AnchorKey& other) const {
      return std::tie(name, type) < std::tie(other.name, other.type);
    }
  };
  std::map<AnchorKey, GlyphVisAnchor> anchors;
  Transform matrix = {};

  GlyphType getGlypfType();

  bool isColored();

  GlyphVis* getColoredGlyph();

  GlyphVis* getAlternate(GlyphParameters parameters);

  Point getAnchor(const std::string& name, AnchorType type) const;

  bool conatinsAnchor(const std::string& name, AnchorType type) const;
  bool expanded = false;
  bool isAlternate = false;

 private:
  friend class OtLayout;
  std::uint64_t lastAlternateUse_ = 0;
  void readPicture(const MPGlyph& glyph);
  const MPGlyph* picture() const { return alternatePicture_ ? alternatePicture_.get() : sourcePicture_.get(); }
  MPGlyphPtr sourcePicture_;
  std::unique_ptr<const MPGlyph> alternatePicture_;
  OtLayout* m_otLayout = nullptr;
};
