// SPDX-License-Identifier: MIT
#pragma once

#include "ComplexChainSubtable.h"
#include "ComplexChainOptions.h"
#include <optional>
#include <set>
#include <span>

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
  bool writesCapture = false;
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
  // A fresh attempt must reproduce the last write and issue these calls once.
  std::vector<ChainAction> captureActions;
};

struct LookupSite {
  int begin, observed;
  unsigned distance;
  std::vector<ChainAction> calls;
};

enum class ReplayEntry { Backup, FreshStart };

struct SiteAnalysis {
  bool direct = true;       // Every queued occurrence belongs to the winning path.
  bool latest = true;       // Its last occurrence is the latest one queued.
  bool atMostOne = true;    // The winning path uses this position at most once.
};

struct Frame { ClassSet starts, body, ends; };
bool overlap(const ClassSet& a, const ClassSet& b);
std::optional<Frame> replayFrame(std::span<const Pattern> rules);

struct GuardedReplay {
  ClassSet starts, anchors, followers;
  Pattern replay;
  Pattern skip(unsigned chain) const;
};
std::optional<GuardedReplay> guardedReplay(std::span<const Pattern> block, const Pattern& rule,
                                           const LookupSite& site);
bool winningSiteFollowedBy(const Graph& graph, int site, const ClassSet& followers);
SiteAnalysis analyzeSite(const Graph& graph, int site);
bool canAcceptTwice(const Graph& graph);
bool sameLanguage(const Graph& lhs, const Graph& rhs);
std::vector<Pattern> registerScans(const Pattern& source, const LookupSite& site, ReplayEntry entry,
                                   unsigned& nextChain, const CompilerOptions& options);
void determinize(const std::vector<Pattern>& patterns, unsigned classes, unsigned nextChain,
                 const ClassSet& guardedAnchors, ComplexChainSubtable& table);
}  // namespace feayy::complex_chain
