// SPDX-License-Identifier: MIT
#pragma once

#include "ComplexChainSubtable.h"
#include <set>

namespace feayy::complex_chain {
using digitalkhatt::opentype::ChainAction;
using digitalkhatt::opentype::ChainNode;
using digitalkhatt::opentype::ClassNode;
using ClassSet = std::set<unsigned>;
using Positions = std::vector<int>;

// Position numbers follow source order. A transition consumes the glyph at
// its source. The position just past the vector is the accepting position.
struct Position {
  ClassSet classes;
  Positions next;
  std::vector<ChainAction> outputs;
};

struct Graph {
  Positions entry;
  std::vector<Position> positions;

  int end() const { return int(positions.size()); }
  std::vector<Positions> predecessors() const;
};

struct Pattern {
  unsigned actionid, backup;
  Graph graph;
  std::vector<ChainAction> finalActions;
  int latestSite = -1;  // A fresh attempt must recover this site's last occurrence.
};

struct SiteAnalysis {
  bool direct = true;       // Every queued occurrence belongs to the winning path.
  bool latest = true;       // Its last occurrence is the latest one queued.
  bool atMostOne = true;    // The winning path uses this position at most once.
};

SiteAnalysis analyzeSite(const Graph& graph, int site);
bool canAcceptTwice(const Graph& graph);
bool sameLanguage(const Graph& lhs, const Graph& rhs);
void determinize(const std::vector<Pattern>& patterns, unsigned classes, unsigned nextChain, ComplexChainSubtable& table);
}  // namespace feayy::complex_chain
