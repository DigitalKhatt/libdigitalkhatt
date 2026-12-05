#include "MPGlyph.h"
#include <algorithm>

extern "C" {
#include "AddedFiles/newmp.h"
}

static std::string copyString(mp_output_string value) {
  return value.size ? std::string(value.data, value.size) : std::string{};
}

std::optional<MPParameterRange> MPGlyph::range(unsigned index) const {
  const auto it = std::lower_bound(ranges_.begin(), ranges_.end(), index,
      [](const MPParameterRange& range, unsigned slot) { return range.index < slot; });
  return it != ranges_.end() && it->index == index ? std::optional{*it} : std::nullopt;
}

void MPGlyph::appendGraphic(const mp_output_graphic& source) {
  auto& command = graphics_.emplace_back();
  command.type = source.type;
  command.path = source.path;
  command.color = source.color;
  command.colorModel = source.color_model;
  command.lineJoin = source.line_join;
  command.lineCap = source.line_cap;
  command.miterLimit = source.miter_limit;
  command.preScript = copyString(source.prescript);
  command.postScript = copyString(source.postscript);
  if (source.pen || source.reverse || source.dashes) {
    command.pen = std::make_unique<MPGraphicPen>();
    command.pen->path = source.pen;
    command.pen->reverse = source.reverse;
    if (source.dashes) {
      command.pen->dashOffset = source.dashes->offset;
      for (auto p = source.dashes->array; *p != -1.0; ++p) command.pen->dashes.push_back(*p);
    }
  }
  if (source.type == mp_text_code)
    command.text = std::make_unique<MPGraphicText>(MPGraphicText{
        copyString(source.text), copyString(source.font_name), source.font_number, source.font_size,
        source.width, source.height, source.depth, source.tx, source.ty, source.txx, source.txy, source.tyx, source.tyy});
}

MPGlyph::MPGlyph(MP mp, void* picture, bool glyph) : mp_glyph_metrics{} {
  const mp_picture_writer writer{
      this,
      [](void* context, size_t graphics, size_t knots) {
        auto& glyph = *static_cast<MPGlyph*>(context);
        glyph.graphics_.reserve(graphics);
        if (knots) glyph.knots_ = std::make_unique_for_overwrite<mp_gr_knot_data[]>(knots);
        return glyph.knots_.get();
      },
      [](void* context, size_t count) {
        auto& glyph = *static_cast<MPGlyph*>(context);
        return glyph.envelopes_.emplace_back(std::make_unique_for_overwrite<mp_gr_knot_data[]>(count)).get();
      },
      [](void* context, const mp_output_graphic* graphic) { static_cast<MPGlyph*>(context)->appendGraphic(*graphic); },
      [](void* context, size_t count) { static_cast<MPGlyph*>(context)->anchors_.reserve(count); },
      [](void* context, mp_output_string name, int type, int x, int y) {
        static_cast<MPGlyph*>(context)->anchors_.push_back({copyString(name), type, x, y});
      },
      [](void* context, unsigned index, double minimum, double maximum) {
        auto& ranges = static_cast<MPGlyph*>(context)->ranges_;
        if (ranges.empty()) ranges.reserve(2);
        ranges.push_back({index, minimum, maximum});
      }};
  mp_glyph_names names{};
  mp_capture_picture(mp, picture, this, &names, &writer, glyph);
  charname = copyString(names.glyph);
  originalglyph = copyString(names.original);
  coloredglyph = copyString(names.colored);
  for (size_t i = 1; i < graphics_.size(); ++i)
    graphics_[i - 1].next = &graphics_[i];
}
