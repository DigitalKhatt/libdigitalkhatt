#pragma once
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

extern "C" {
#include "AddedFiles/glyphoutput.h"
}

struct MPParameterRange {
  unsigned index;
  double minimum, maximum;
};

struct MPAnchor {
  std::string name;
  int type, x, y;
};

struct MPGraphicPen {
  mp_gr_knot path, reverse;
  std::vector<double> dashes;
  double dashOffset = 0;
};

struct MPGraphicText {
  std::string text, fontName;
  unsigned fontNumber;
  double fontSize, width, height, depth, tx, ty, txx, txy, tyx, tyy;
};

struct MPGraphic {
  int type;
  mp_gr_knot path;
  mp_color color;
  unsigned char colorModel, lineJoin, lineCap;
  double miterLimit;
  std::string preScript, postScript;
  std::unique_ptr<MPGraphicPen> pen;
  std::unique_ptr<MPGraphicText> text;
  const MPGraphic* next = nullptr;

  bool isPaint() const { return type == mp_fill_code || type == mp_stroked_code; }
  const MPGraphic* nextPaint() const {
    auto* p = next;
    while (p && !p->isPaint()) p = p->next;
    return p;
  }
};

class MPGlyph final : public mp_glyph_metrics {
 public:
  MPGlyph(MP mp, void* picture, bool glyph);
  std::string charname, originalglyph, coloredglyph;
  const MPGraphic* body() const { return graphics_.empty() ? nullptr : graphics_.data(); }
  const MPGraphic* layoutBody() const {
    const auto* first = body();
    return first && !first->isPaint() ? first->nextPaint() : first;
  }
  std::span<const MPGraphic> graphics() const { return graphics_; }
  std::span<const MPAnchor> anchors() const { return anchors_; }
  std::span<const MPParameterRange> parameterRanges() const { return ranges_; }
  std::optional<MPParameterRange> range(unsigned index) const;

 private:
  void appendGraphic(const mp_output_graphic& source);
  std::unique_ptr<mp_gr_knot_data[]> knots_;
  // Polygonal pen envelopes are solved during capture and have variable size.
  std::vector<std::unique_ptr<mp_gr_knot_data[]>> envelopes_;
  std::vector<MPGraphic> graphics_;
  std::vector<MPAnchor> anchors_;
  std::vector<MPParameterRange> ranges_;
};

using MPGlyphPtr = std::shared_ptr<const MPGlyph>;
