/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 * SPDX-License-Identifier: MIT
 * See LICENSE in the repository root for the full license text.
 */

#pragma once
#include <mplibps.h>
#include <stdbool.h>
typedef struct MP_instance* MP;
void mymplib_shipout_backend(MP mp, void* voidh);
mp_edge_object* convert_to_edge(MP mp, void* voidh);

typedef struct mp_edge_object mp_edge_object;

typedef struct Transform {
  double xpart;
  double ypart;
} Transform;

void setAnchors(MP mp, mp_edge_object* hh);

void mp_gr_toss_objects_extended(mp_edge_object* hh);

// AnchorPoint getAnchor(MP mp, int charcode, int anchorIndex);
// unsigned int getTotalAnchors(MP mp, int charcode);
// Transform getMatrix(MP mp, int charcode);

void getPointParam(MP mp, int index, double* x, double* y);

bool getMPPairVariable(MP mp, char* varName, double* x, double* y);
bool getMPNumVariable(MP mp, const char* varName, double* x);
bool getMPStringVariable(MP mp, const char* varName, char** x);
double mp_get_numeric_internal(MP mp, char* n);
bool getMPBoolVariable(MP mp, const char* varName, int* x);
bool getMPPathVariable(MP mp, const char* varName, mp_knot* h);
bool getMPPictureVariable(MP mp, const char* varName, mp_edge_object** edge);
void mp_dump_solved_path(MP mp, mp_knot h);
