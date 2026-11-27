/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 * SPDX-License-Identifier: MIT
 * See LICENSE in the repository root for the full license text.
 */

#pragma once

#include <unordered_map>
#include <vector>

enum class StartEndLig {
  StartEnd,
  Start,
  End,
  EndKashida
};

struct GlyphExpansion {
  double MinLeftTatweel = 0.0;
  double MaxLeftTatweel = 0.0;
  double MinRightTatweel = 0.0;
  double MaxRightTatweel = 0.0;
  int weight = 1;
  int level = 0;
  StartEndLig startEndLig;
  bool shrinkIsAbsolute = false;
  bool stretchIsAbsolute = false;
};

class JustificationContext {
 public:
  std::vector<unsigned int> GlyphsToExtend;
  std::vector<unsigned int> Substitutes;
  std::unordered_map<unsigned int, GlyphExpansion> Expansions;
  int totalWeight = 0;

  void clear() {
    GlyphsToExtend.clear();
    Substitutes.clear();
    Expansions.clear();
    totalWeight = 0;
  }
};
