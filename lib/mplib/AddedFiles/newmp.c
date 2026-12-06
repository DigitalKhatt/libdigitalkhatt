/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 * SPDX-License-Identifier: MIT
 * See LICENSE in the repository root for the full license text.
 */
#include <ctype.h>
#include <limits.h>

#include "mp.c"
#include "newmp.h"

bool mp_has_macro(MP mp, const char* macro_name, size_t length) {
  if (!mp || !macro_name || !length) return false;
  mp_sym symbol = mp_id_lookup(mp, (char*)macro_name, length, false);
  if (!symbol) return false;
  int command = eq_type(symbol) % mp_outer_tag;
  if (command == mp_defined_macro) return true;  // def
  if (command != mp_tag_token) return false;

  // A vardef is stored on the variable itself, even when it has suffixes.
  mp_node variable = equiv_node(symbol);
  if (variable && mp_type(variable) == mp_structured) variable = attr_head(variable);
  return variable && (mp_type(variable) == mp_unsuffixed_macro || mp_type(variable) == mp_suffixed_macro);
}

double mp_get_numeric_internal(MP mp, char* n) {
  double ret = 0;
  size_t l = strlen(n);
  char err[256];
  const char* errid = NULL;
  if (l > 0) {
    mp_sym p = mp_id_lookup(mp, n, l, false);
    if (p == NULL) {
      errid = "variable does not exist";
    } else {
      if (eq_type(p) == mp_internal_quantity) {
        if ((internal_type(equiv(p)) == mp_known)) {
          ret = number_to_double(internal_value(equiv(p)));
        } else {
          errid = "value has the wrong type";
        }
      } else {
        errid = "variable is not an internal";
      }
    }
  }

  return ret;
}
/* VMF's shipout callback uses MPLib's solved geometry and pen routines.
   Borrowed strings and dash lists are copied into the C++ command during add_graphic. */
static mp_output_string output_string(mp_string value) {
  return value ? (mp_output_string){(const char*)value->str, value->len} : (mp_output_string){0};
}

static size_t path_knot_count(mp_knot first) {
  if (!first) return 0;
  size_t count = 1;
  for (mp_knot k = mp_next_knot(first); k != first; k = mp_next_knot(k)) ++count;
  return count;
}

static mp_gr_knot capture_path(MP mp, mp_knot first, mp_gr_knot* next) {
  if (!first) return NULL;
  mp_gr_knot knots = *next;
  mp_knot source = first;
  do {
    mp_gr_knot k = (*next)++;
    *k = (mp_gr_knot_data){0};
    k->x_coord = number_to_double(source->x_coord);
    k->y_coord = number_to_double(source->y_coord);
    k->left_x = number_to_double(source->left_x);
    k->left_y = number_to_double(source->left_y);
    k->right_x = number_to_double(source->right_x);
    k->right_y = number_to_double(source->right_y);
    k->data.info = mp_knot_info(source);
    source = mp_next_knot(source);
    k->next = source == first ? knots : *next;
  } while (source != first);
  return knots;
}

static mp_gr_knot capture_envelope(MP mp, const mp_picture_writer* writer, mp_knot path, mp_knot pen,
                                   quarterword join, quarterword cap, mp_number miter) {
  mp_knot envelope = mp_make_envelope(mp, path, pen, join, cap, miter);
  mp_gr_knot next = envelope ? writer->new_envelope(writer->context, path_knot_count(envelope)) : NULL;
  mp_gr_knot result = capture_path(mp, envelope, &next);
  mp_toss_knot_list(mp, envelope);
  return result;
}

static double output_bound(MP mp, mp_number bound) {
  double v = number_to_double(bound);
  return fabs(v) < 0.00001 ? 0 : v;
}

int mp_shipout_charcode(MP mp) {
  return round_unscaled(internal_value(mp_char_code));
}

static void write_picture(MP mp, mp_edge_header_node h, mp_glyph_metrics* out, const mp_picture_writer* writer) {
  mp_set_bbox(mp, h, true);
  out->minx = output_bound(mp, h->minx);
  out->miny = output_bound(mp, h->miny);
  out->maxx = output_bound(mp, h->maxx);
  out->maxy = output_bound(mp, h->maxy);
  out->charcode = mp_shipout_charcode(mp);
  out->width = number_to_double(internal_value(mp_char_wd));
  out->height = number_to_double(internal_value(mp_char_ht));
  out->depth = number_to_double(internal_value(mp_char_dp));
  out->ital_corr = number_to_double(internal_value(mp_char_ic));

  // Reserve exact storage for ordinary paths. Polygonal pen envelopes are
  // solved later and get their own buffers once their knot counts are known.
  size_t count = 0, knots = 0;
  for (mp_node p = mp_link(mp->spec_head); p; p = mp_link(p)) ++count;
  for (mp_node p = mp_link(edge_list(h)); p; p = mp_link(p)) {
    ++count;
    switch (mp_type(p)) {
      case mp_fill_node_type:
      case mp_stroked_node_type: {
        mp_fill_node paint = (mp_fill_node)p;
        mp_knot pen = mp_pen_p(paint);
        knots += path_knot_count(pen);
        if (!pen || pen_is_elliptical(pen)) knots += path_knot_count(mp_path_p(paint));
        break;
      }
      case mp_start_clip_node_type:
        knots += path_knot_count(mp_path_p((mp_start_clip_node)p));
        break;
      case mp_start_bounds_node_type:
        knots += path_knot_count(mp_path_p((mp_start_bounds_node)p));
        break;
    }
  }
  mp_gr_knot reserved = writer->reserve_picture(writer->context, count, knots);
  mp_gr_knot next = reserved;
  for (mp_node p = mp_link(mp->spec_head); p; p = mp_link(p)) {
    mp_output_graphic command = {0};
    command.type = mp_special_code;
    command.prescript = output_string(value_str(p));
    writer->add_graphic(writer->context, &command);
  }
  mp_flush_token_list(mp, mp_link(mp->spec_head));
  mp_link(mp->spec_head) = NULL;
  mp->last_pending = mp->spec_head;

  for (mp_node p = mp_link(edge_list(h)); p; p = mp_link(p)) {
    mp_output_graphic command = {0};
    mp_dash_object* dash = NULL;
    command.type = (int)(mp_type(p) - mp_fill_node_type + 1);
    if (mp_type(p) == mp_fill_node_type || mp_type(p) == mp_stroked_node_type || mp_type(p) == mp_text_node_type) {
      // MPLib's fill, stroke and text nodes share the color and script fields.
      mp_fill_node paint = (mp_fill_node)p;
      export_color((&command), paint);
      command.prescript = output_string(mp_pre_script(p));
      command.postscript = output_string(mp_post_script(p));
    }
    switch (mp_type(p)) {
      case mp_fill_node_type: {
        mp_fill_node fill = (mp_fill_node)p;
        mp_knot path = mp_path_p(fill), pen = mp_pen_p(fill);
        command.pen = capture_path(mp, pen, &next);
        command.line_join = fill->ljoin;
        command.miter_limit = number_to_double(fill->miterlim);
        if (!pen || pen_is_elliptical(pen)) {
          command.path = capture_path(mp, path, &next);
        } else {
          command.path = capture_envelope(mp, writer, mp_copy_path(mp, path), pen, fill->ljoin, 0, fill->miterlim);
          command.reverse = capture_envelope(mp, writer, mp_htap_ypoc(mp, path), pen, fill->ljoin, 0, fill->miterlim);
        }
        break;
      }
      case mp_stroked_node_type: {
        mp_stroked_node stroke = (mp_stroked_node)p;
        mp_knot path = mp_path_p(stroke), pen = mp_pen_p(stroke);
        command.pen = capture_path(mp, pen, &next);
        command.line_join = stroke->ljoin;
        command.line_cap = stroke->lcap;
        command.miter_limit = number_to_double(stroke->miterlim);
        if (!pen || pen_is_elliptical(pen)) {
          command.path = capture_path(mp, path, &next);
        } else {
          mp_knot copy = mp_copy_path(mp, path);
          quarterword cap = stroke->lcap;
          if (mp_left_type(copy) != mp_endpoint) {
            mp_left_type(mp_insert_knot(mp, copy, copy->x_coord, copy->y_coord)) = mp_endpoint;
            mp_right_type(copy) = mp_endpoint;
            copy = mp_next_knot(copy);
            cap = 1;
          }
          command.path = capture_envelope(mp, writer, copy, pen, stroke->ljoin, cap, stroke->miterlim);
        }
        if (mp_dash_p(stroke)) {
          mp_number width;
          new_number(width);
          mp_get_pen_scale(mp, &width, pen);
          dash = mp_export_dashes(mp, stroke, width);
          free_number(width);
          command.dashes = dash;
        }
        break;
      }
      case mp_text_node_type: {
        mp_text_node label = (mp_text_node)p;
        command.text = output_string(mp_text_p(p));
        command.font_number = (unsigned)mp_font_n(p);
        const char* font = mp->font_name[command.font_number];
        command.font_name = (mp_output_string){font, strlen(font)};
        command.font_size = mp->font_dsize[command.font_number] / 65536.0;
        command.width = number_to_double(label->width);
        command.height = number_to_double(label->height);
        command.depth = number_to_double(label->depth);
        command.tx = number_to_double(label->tx);
        command.ty = number_to_double(label->ty);
        command.txx = number_to_double(label->txx);
        command.txy = number_to_double(label->txy);
        command.tyx = number_to_double(label->tyx);
        command.tyy = number_to_double(label->tyy);
        break;
      }
      case mp_start_clip_node_type:
        command.path = capture_path(mp, mp_path_p((mp_start_clip_node)p), &next);
        break;
      case mp_start_bounds_node_type:
        command.path = capture_path(mp, mp_path_p((mp_start_bounds_node)p), &next);
        break;
    }
    writer->add_graphic(writer->context, &command);
    if (dash) {
      mp_xfree(dash->array);
      mp_xfree(dash);
    }
  }
  assert(next == (knots ? reserved + knots : reserved));
}

static void read_anchors(MP mp, const mp_picture_writer* writer) {
  int count = (int)mp_get_numeric_internal(mp, "number_of_anchors");
  if (count <= 0) return;
  writer->reserve_anchors(writer->context, (size_t)count);
  char* varName = "anchors";
  mp_sym varrSymp = mp_id_lookup(mp, varName, strlen(varName), false);
  mp_node r = mp_get_symbolic_node(mp);
  set_mp_sym_sym(r, varrSymp);
  mp_name_type(r) = 0;

  varName = "anchorname";
  mp_sym anchornameSymp = mp_id_lookup(mp, varName, strlen(varName), false);

  varName = "anctype";
  mp_sym typeSymp = mp_id_lookup(mp, varName, strlen(varName), false);

  varName = "pairvalue";
  mp_sym pairvalueSymp = mp_id_lookup(mp, varName, strlen(varName), false);

  mp_number arg2;
  new_number(arg2);

  for (int anchorIndex = 0; anchorIndex < count; anchorIndex++) {
    mp_output_string anchor_name = {0};
    int type = 0, x = 0, y = 0;
    set_number_from_double(arg2, anchorIndex);
    mp_node s = mp_new_num_tok(mp, arg2);

    mp_link(r) = s;

    mp_node t = mp_get_symbolic_node(mp);
    set_mp_sym_sym(t, anchornameSymp);
    mp_name_type(t) = 0;

    mp_link(s) = t;

    mp_node varnode = mp_find_variable(mp, r);

    if (mp_type(varnode) == mp_string_type) {
      anchor_name = output_string(value_str(varnode));
    }

    mp_flush_token_list(mp, t);

    t = mp_get_symbolic_node(mp);
    set_mp_sym_sym(t, typeSymp);
    mp_name_type(t) = 0;

    mp_link(s) = t;

    varnode = mp_find_variable(mp, r);

    if (mp_type(varnode) == mp_known) {
      type = number_to_double(value_number(varnode));
    }

    mp_flush_token_list(mp, t);

    t = mp_get_symbolic_node(mp);
    set_mp_sym_sym(t, pairvalueSymp);
    mp_name_type(t) = 0;

    mp_link(s) = t;

    varnode = mp_find_variable(mp, r);

    mp_node value = value_node(varnode);
    if (value && mp_type(value) == mp_pair_node_type) {
      if (mp_type(x_part(value)) == mp_known && mp_type(y_part(value)) == mp_known) {
        x = number_to_double(value_number(x_part(value)));
        y = number_to_double(value_number(y_part(value)));
      }
    }

    writer->add_anchor(writer->context, anchor_name, type, x, y);
    mp_flush_token_list(mp, s);
  }

  mp_link(r) = NULL;
  mp_flush_token_list(mp, r);

  free_number(arg2);
}
/* MPLib stores numeric suffixes in sorted order. Visit only the slots on this glyph. */
static void read_parameter_ranges(MP mp, const mp_picture_writer* writer) {
  mp_sym symbol = mp_id_lookup(mp, "glyphParamRange", sizeof("glyphParamRange") - 1, false);
  if (!symbol || (eq_type(symbol) % mp_outer_tag) != mp_tag_token) return;
  mp_node root = equiv_node(symbol);
  if (!root || mp_type(root) != mp_structured) return;
  for (mp_node p = subscr_head(root); mp_name_type(p) == mp_subscr; p = mp_link(p)) {
    if (mp_type(p) != mp_pair_type) continue;
    mp_node pair = value_node(p);
    if (!pair || mp_type(x_part(pair)) != mp_known || mp_type(y_part(pair)) != mp_known) continue;
    double slot = number_to_double(subscript(p));
    double lower = number_to_double(value_number(x_part(pair)));
    double upper = number_to_double(value_number(y_part(pair)));
    if (slot >= 0 && slot <= UINT_MAX && floor(slot) == slot &&
        isfinite(lower) && isfinite(upper) && lower <= upper)
      writer->add_range(writer->context, (unsigned)slot, lower, upper);
  }
}

static mp_output_string glyph_string(MP mp, char* varName) {
  mp_sym symbol = mp_id_lookup(mp, varName, strlen(varName), false);
  return symbol && eq_type(symbol) == mp_internal_quantity
      ? output_string(internal_string(equiv(symbol))) : (mp_output_string){0};
}

void mp_capture_picture(MP mp, void* picture, mp_glyph_metrics* out, mp_glyph_names* names,
                        const mp_picture_writer* writer, bool glyph) {
  write_picture(mp, (mp_edge_header_node)picture, out, writer);
  out->xleftanchor = out->yleftanchor = out->xrightanchor = out->yrightanchor = NAN;
  if (!glyph) return;
  names->glyph = glyph_string(mp, "charname");
  names->original = glyph_string(mp, "originalglyph");
  names->colored = glyph_string(mp, "coloredglyph");
  out->charlt = mp_get_numeric_internal(mp, "charlt");
  out->charrt = mp_get_numeric_internal(mp, "charrt");
  out->lefttatweel = mp_get_numeric_internal(mp, "lefttatweel");
  out->glyphtype = (int)mp_get_numeric_internal(mp, "glyphtype");
  out->unicode = (int)mp_get_numeric_internal(mp, "unicode");
  getMPPairVariable(mp, "leftanchor", &out->xleftanchor, &out->yleftanchor);
  getMPPairVariable(mp, "rightanchor", &out->xrightanchor, &out->yrightanchor);
  mp_sym transform = mp_id_lookup(mp, "tr_", 3, false);
  if (transform) {
    mp_node token = mp_get_symbolic_node(mp);
    set_mp_sym_sym(token, transform);
    mp_name_type(token) = 0;
    mp_node variable = mp_find_variable(mp, token);
    mp_node value = variable ? value_node(variable) : NULL;
    if (value && mp_type(value) == mp_transform_node_type &&
        mp_type(x_part(value)) == mp_known && mp_type(y_part(value)) == mp_known) {
      out->xpart = number_to_double(value_number(x_part(value)));
      out->ypart = number_to_double(value_number(y_part(value)));
    }
    mp_flush_token_list(mp, token);
  }
  read_anchors(mp, writer);
  read_parameter_ranges(mp, writer);
}

static mp_node getTokenList(MP mp, const char* varName) {
  mp_node root = mp_get_symbolic_node(mp);
  mp_node lastNode = root;

  bool firstToken = true;

  int i = 0;
  while (varName[i] != '\0') {
    while (varName[i] == ' ') {
      i++;
    }
    int starti = i;
    while (isalpha(varName[i]) || varName[i] == '_') {
      i++;
    }
    if (starti != i) {
      // alpha
      mp_sym varrSymp = mp_id_lookup(mp, (char*)varName + starti, i - starti, false);
      mp_node t = mp_get_symbolic_node(mp);
      set_mp_sym_sym(t, varrSymp);
      if (firstToken) {
        mp_name_type(t) = 0;
        firstToken = false;
      } else {
        mp_name_type(t) = mp_token;
      }

      mp_link(lastNode) = t;
      lastNode = t;
    } else {
      while (isdigit(varName[i]) || varName[i] == '.') {
        i++;
      }
      if (starti != i) {
        if ((i - starti) == 1 && varName[starti] == '.') continue;  // . separator
        char* eptr;
        double result = strtod(varName + starti, &eptr);
        mp_number arg2;
        new_number(arg2);
        set_number_from_double(arg2, result);
        mp_node t = mp_new_num_tok(mp, arg2);
        free_number(arg2);
        mp_link(lastNode) = t;
        lastNode = t;
      } else {
        break;
      }
    }
  }

  mp_node ret = mp_link(root);
  mp_link(root) = NULL;
  mp_flush_token_list(mp, root);

  return ret;
}
bool getMPPairVariable(MP mp, char* varName, double* x, double* y) {
  bool ret = false;
  mp_node root = getTokenList(mp, varName);

  mp_node varnode = root && root->data.sym ? mp_find_variable(mp, root) : NULL;

  if (varnode != NULL) {
    mp_node value = value_node(varnode);

    if (value && mp_type(value) == mp_pair_node_type) {
      if (mp_type(x_part(value)) == mp_known && mp_type(y_part(value)) == mp_known) {
        *x = number_to_double(value_number(x_part(value)));
        *y = number_to_double(value_number(y_part(value)));
        ret = true;
      }
    }
  }

  mp_flush_token_list(mp, root);

  return ret;
}

bool getMPBoolVariable(MP mp, const char* varName, int* x) {
  bool ret = false;
  mp_node root = getTokenList(mp, varName);

  mp_node varnode = root && root->data.sym ? mp_find_variable(mp, root) : NULL;

  if (varnode && mp_type(varnode) == mp_boolean_type) {
    int value = number_to_boolean(varnode->data.n);
    if (value == mp_true_code) {
      *x = 1;
      ret = true;
    } else if (value == mp_false_code) {
      *x = 0;
      ret = true;
    }
  }

  mp_flush_token_list(mp, root);

  return ret;
}

bool getMPNumVariable(MP mp, const char* varName, double* x) {
  bool ret = false;
  mp_node root = getTokenList(mp, varName);

  mp_node varnode = root && root->data.sym ? mp_find_variable(mp, root) : NULL;

  if (varnode && mp_type(varnode) == mp_known) {
    *x = number_to_double(value_number(varnode));
    ret = true;
  }

  mp_flush_token_list(mp, root);

  return ret;
}

bool getMPStringVariable(MP mp, const char* varName, char** x) {
  bool ret = false;
  mp_node root = getTokenList(mp, varName);

  mp_node varnode = root && root->data.sym ? mp_find_variable(mp, root) : NULL;

  if (varnode && mp_type(varnode) == mp_string_type) {
    *x = (char*)varnode->data.str->str;
    ret = true;
  }

  mp_flush_token_list(mp, root);

  return ret;
}

bool getMPPathVariable(MP mp, const char* varName, mp_knot* h) {
  bool ret = false;
  mp_node root = getTokenList(mp, varName);

  mp_node varnode = root && root->data.sym ? mp_find_variable(mp, root) : NULL;

  if (varnode && mp_type(varnode) == mp_path_type) {
    *h = (mp_knot)varnode->data.p;
    ret = true;
  }

  mp_flush_token_list(mp, root);

  return ret;
}

void* mp_named_picture(MP mp, const char* varName) {
  mp_node root = getTokenList(mp, varName);
  mp_node variable = root && root->data.sym ? mp_find_variable(mp, root) : NULL;
  void* picture = variable && mp_type(variable) == mp_picture_type ? variable->data.node : NULL;
  mp_flush_token_list(mp, root);
  return picture;
}

void getPointParam(MP mp, int index, double* x, double* y) {
  char* varName = "tmp_pair_params_";
  mp_sym varrSymp = mp_id_lookup(mp, varName, strlen(varName), false);
  mp_node r = mp_get_symbolic_node(mp);
  set_mp_sym_sym(r, varrSymp);
  mp_name_type(r) = 0;

  mp_number arg2;
  new_number(arg2);

  set_number_from_double(arg2, index);
  mp_node s = mp_new_num_tok(mp, arg2);

  mp_link(r) = s;

  mp_node varnode = mp_find_variable(mp, r);
  mp_node value = value_node(varnode);

  if (mp_type(value) == mp_pair_node_type) {
    if (mp_type(x_part(value)) == mp_known && mp_type(y_part(value)) == mp_known) {
      *x = number_to_double(value_number(x_part(value)));
      *y = number_to_double(value_number(y_part(value)));
    }
  }

  mp_flush_token_list(mp, r);

  free_number(arg2);
}
/*
AnchorPoint getAnchor(MP mp, int charcode, int anchorIndex) {
  AnchorPoint anchor = { NULL,0,0,0 };

  char* glyphsName = "glyphs";
  mp_sym glyphsNameSymp = mp_id_lookup(mp, glyphsName, strlen(glyphsName), false);
  mp_node p = mp_get_symbolic_node(mp);
  set_mp_sym_sym(p, glyphsNameSymp);
  mp_name_type(p) = 0;

  mp_number arg1;
  new_number(arg1);
  set_number_from_double(arg1, charcode);
  mp_node q = mp_new_num_tok(mp, arg1);
  free_number(arg1);

  mp_link(p) = q;

  char* varName = "anchors";
  mp_sym  varrSymp = mp_id_lookup(mp, varName, strlen(varName), false);
  mp_node r = mp_get_symbolic_node(mp);
  set_mp_sym_sym(r, varrSymp);
  mp_name_type(r) = 0;

  mp_link(q) = r;

  mp_number arg2;
  new_number(arg2);
  set_number_from_double(arg2, anchorIndex);
  mp_node s = mp_new_num_tok(mp, arg2);
  free_number(arg2);

  mp_link(r) = s;

  varName = "name";
  varrSymp = mp_id_lookup(mp, varName, strlen(varName), false);
  mp_node t = mp_get_symbolic_node(mp);
  set_mp_sym_sym(t, varrSymp);
  mp_name_type(t) = 0;

  mp_link(s) = t;

  mp_node varnode = mp_find_variable(mp, p);

  if (mp_type(varnode) == mp_string_type) {
    anchor.anchorName = value_str(varnode)->str;
  }

  mp_flush_token_list(mp, t);

  varName = "type";
  varrSymp = mp_id_lookup(mp, varName, strlen(varName), false);
  t = mp_get_symbolic_node(mp);
  set_mp_sym_sym(t, varrSymp);
  mp_name_type(t) = 0;

  mp_link(s) = t;

  varnode = mp_find_variable(mp, p);

  if (mp_type(varnode) == mp_known) {
    anchor.type = number_to_double(value_number(varnode));
  }

  mp_flush_token_list(mp, t);


  varName = "pairvalue";
  varrSymp = mp_id_lookup(mp, varName, strlen(varName), false);
  t = mp_get_symbolic_node(mp);
  set_mp_sym_sym(t, varrSymp);
  mp_name_type(t) = 0;

  mp_link(s) = t;

  varnode = mp_find_variable(mp, p);

  mp_node value = value_node(varnode);
  if (value && mp_type(value) == mp_pair_node_type) {
    if (mp_type(x_part(value)) == mp_known && mp_type(y_part(value)) == mp_known) {
      anchor.x = number_to_double(value_number(x_part(value)));
      anchor.y = number_to_double(value_number(y_part(value)));
    }

  }

  mp_flush_token_list(mp, p);


  return anchor;
}*/
/*
unsigned int getTotalAnchors(MP mp, int charcode) {

  int totlaAnchors = 0;

  char* glyphsName = "glyphs";
  mp_sym glyphsNameSymp = mp_id_lookup(mp, glyphsName, strlen(glyphsName), false);
  mp_node p = mp_get_symbolic_node(mp);
  set_mp_sym_sym(p, glyphsNameSymp);
  mp_name_type(p) = 0;

  mp_number arg1;
  new_number(arg1);
  set_number_from_double(arg1, charcode);
  mp_node q = mp_new_num_tok(mp, arg1);
  free_number(arg1);

  mp_link(p) = q;

  char* varName = "number_of_anchors";
  mp_sym  varrSymp = mp_id_lookup(mp, varName, strlen(varName), false);
  mp_node r = mp_get_symbolic_node(mp);
  set_mp_sym_sym(r, varrSymp);
  mp_name_type(r) = 0;


  mp_link(q) = r;

  mp_node varnode = mp_find_variable(mp, p);

  if (mp_type(varnode) == mp_known) {
    totlaAnchors = number_to_double(value_number(varnode));
  }

  mp_flush_token_list(mp, p);

  return totlaAnchors;





}*/
/*
Transform getMatrix(MP mp, int charcode) {

  Transform ret;

  char* glyphsName = "glyphs";
  mp_sym glyphsNameSymp = mp_id_lookup(mp, glyphsName, strlen(glyphsName), false);
  mp_node p = mp_get_symbolic_node(mp);
  set_mp_sym_sym(p, glyphsNameSymp);
  mp_name_type(p) = 0;

  mp_number arg1;
  new_number(arg1);
  set_number_from_double(arg1, charcode);
  mp_node q = mp_new_num_tok(mp, arg1);
  free_number(arg1);

  mp_link(p) = q;

  char* varName = "matrix";
  mp_sym  varrSymp = mp_id_lookup(mp, varName, strlen(varName), false);
  mp_node r = mp_get_symbolic_node(mp);
  set_mp_sym_sym(r, varrSymp);
  mp_name_type(r) = 0;


  mp_link(q) = r;

  mp_node varnode = mp_find_variable(mp, p);

  mp_node value = value_node(varnode);
  if (value && mp_type(value) == mp_transform_node_type) {
    if (mp_type(x_part(value)) == mp_known && mp_type(y_part(value)) == mp_known) {
      ret.xpart = number_to_double(value_number(x_part(value)));
      ret.ypart = number_to_double(value_number(y_part(value)));
    }

  }

  mp_flush_token_list(mp, p);

  return ret;

}*/
// From https://ctan.math.washington.edu/tex-archive/systems/doc/metapost/mplibapi.pdf
void mp_dump_solved_path(MP mp, mp_knot h) {
  mp_knot p, q;
  if (h == NULL) return;
  p = h;
  do {
    q = mp_knot_next(mp, p);
    printf("(%g,%g)..controls (%g,%g) and (%g,%g)",
           mp_number_as_double(mp, p->x_coord),
           mp_number_as_double(mp, p->y_coord),
           mp_number_as_double(mp, p->right_x),
           mp_number_as_double(mp, p->right_y),
           mp_number_as_double(mp, q->left_x),
           mp_number_as_double(mp, q->left_y));
    p = q;
    if (p != h || h->data.types.left_type != mp_endpoint) {
      printf("\n ..");
    }
  } while (p != h);
  if (h->data.types.left_type != mp_endpoint)
    printf("cycle");
  printf(";\n");
}
