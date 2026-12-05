#pragma once
#include "mplibps.h"

/* Transient views used only during the C-to-C++ shipout callback. */
typedef struct mp_output_string {
  const char* data;
  size_t size;
} mp_output_string;

typedef struct mp_output_graphic {
  int type;
  mp_gr_knot path, pen, reverse;
  mp_color color;
  unsigned char color_model, line_join, line_cap;
  double miter_limit;
  const mp_dash_object* dashes;
  mp_output_string prescript, postscript;
  mp_output_string text, font_name;
  unsigned font_number;
  double font_size, width, height, depth, tx, ty, txx, txy, tyx, tyy;
} mp_output_graphic;

typedef struct mp_picture_writer {
  void* context;
  mp_gr_knot (*reserve_picture)(void*, size_t graphics, size_t knots);
  mp_gr_knot (*new_envelope)(void*, size_t count);
  void (*add_graphic)(void*, const mp_output_graphic*);
  void (*reserve_anchors)(void*, size_t count);
  void (*add_anchor)(void*, mp_output_string, int type, int x, int y);
  void (*add_range)(void*, unsigned index, double minimum, double maximum);
} mp_picture_writer;

typedef struct mp_glyph_metrics {
  double minx, miny, maxx, maxy;
  double width, height, depth, ital_corr;
  int charcode, unicode, glyphtype;
  double charlt, charrt, lefttatweel, xpart, ypart;
  double xleftanchor, yleftanchor, xrightanchor, yrightanchor;
} mp_glyph_metrics;

typedef struct mp_glyph_names {
  mp_output_string glyph, original, colored;
} mp_glyph_names;
