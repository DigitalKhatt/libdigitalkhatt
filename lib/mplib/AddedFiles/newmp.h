/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 * SPDX-License-Identifier: MIT
 * See LICENSE in the repository root for the full license text.
 */

#pragma once
#include "glyphoutput.h"
#include <stdbool.h>
typedef struct MP_instance* MP;
int mp_shipout_charcode(MP mp);
void mp_capture_picture(MP mp, void* picture, mp_glyph_metrics* out, mp_glyph_names* names,
                        const mp_picture_writer* writer, bool glyph);
void* mp_named_picture(MP mp, const char* varName);

typedef struct Transform {
  double xpart;
  double ypart;
} Transform;

void getPointParam(MP mp, int index, double* x, double* y);

bool getMPPairVariable(MP mp, char* varName, double* x, double* y);
bool getMPNumVariable(MP mp, const char* varName, double* x);
bool mp_has_macro(MP mp, const char* macro_name, size_t length);
bool getMPStringVariable(MP mp, const char* varName, char** x);
double mp_get_numeric_internal(MP mp, char* n);
bool getMPBoolVariable(MP mp, const char* varName, int* x);
bool getMPPathVariable(MP mp, const char* varName, mp_knot* h);
void mp_dump_solved_path(MP mp, mp_knot h);
