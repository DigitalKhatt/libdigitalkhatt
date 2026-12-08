// SPDX-License-Identifier: MIT
#include "ComplexChainGraph.h"
#include <algorithm>
#include <utility>

namespace feayy::complex_chain {
bool overlap(const ClassSet& a, const ClassSet& b) {
  return std::any_of(a.begin(), a.end(), [&](unsigned c) { return b.contains(c); });
}

std::optional<Frame> replayFrame(std::span<const Pattern> rules) {
  Frame frame;
  auto& [starts, body, ends] = frame;
  for (const auto& rule : rules) {
    if (rule.backup || rule.finalActions.empty() || rule.finalActions.back().lookup != ChainAction::Restart)
      return {};
    const auto& graph = rule.graph;
    const auto pred = graph.predecessors();
    for (int p = 0; p < graph.end(); ++p) {
      const auto& pos = graph.positions[p];
      const auto& before = pred[p];
      if (before.front() == -1) starts.insert(pos.classes.begin(), pos.classes.end());
      if (pos.next.back() == graph.end()) ends.insert(pos.classes.begin(), pos.classes.end());
      if (before.back() >= 0 && pos.next.front() != graph.end()) body.insert(pos.classes.begin(), pos.classes.end());
    }
  }
  if (overlap(starts, body) || overlap(starts, ends) || overlap(body, ends)) return {};
  return frame;
}

namespace {
Positions after(const Graph& graph, const Positions& from, const ClassSet& classes) {
  Positions next;
  for (int p : from) if (p != graph.end()) {
    const auto& pos = graph.positions[p];
    if (overlap(pos.classes, classes)) next.insert(next.end(), pos.next.begin(), pos.next.end());
  }
  return next;
}

// All positions reachable through zero or more of the allowed transitions.
template<class Allow>
Positions closure(const Graph& graph, Positions work, Allow allow) {
  std::vector<bool> seen(graph.end() + 1);
  Positions result;
  while (!work.empty()) {
    const int p = work.back();
    work.pop_back();
    if (seen[p]) continue;
    seen[p] = true;
    result.push_back(p);
    if (p == graph.end()) continue;
    const auto& pos = graph.positions[p];
    if (allow(pos)) work.insert(work.end(), pos.next.begin(), pos.next.end());
  }
  return result;
}

bool canEnd(const Graph& graph, const Positions& from) {
  return std::find(from.begin(), from.end(), graph.end()) != from.end();
}

// A failed scan may skip to the last possible ordinary start in its
// interior. Prove that there is no shorter winner inside that run and that
// another anchor kills every attempt started at a previous interior anchor.
bool safeFailureSkip(const Graph& graph, const Frame& frame, const ClassSet& anchors) {
  auto interior = [&](const ClassSet& first) {
    return closure(graph, after(graph, graph.entry, first),
                   [&](const Position& p) { return overlap(p.classes, frame.body); });
  };
  const auto anchored = interior(anchors);
  return !canEnd(graph, anchored) && after(graph, anchored, anchors).empty() &&
         !canEnd(graph, interior(frame.starts));
}

// After an ordinary resume, could the remaining input also complete the
// backed replay (follower, body*, end)? Either suffix may finish first.
// Input following the end of the source match is unconstrained.
bool couldEnterReplay(const Graph& graph, const Positions& suffix, const ClassSet& followers,
                      const Frame& frame) {
  if (canEnd(graph, suffix)) return true;
  const auto inside = closure(graph, after(graph, suffix, followers),
                              [&](const Position& p) { return overlap(p.classes, frame.body); });
  return canEnd(graph, inside) || !after(graph, inside, frame.ends).empty();
}

bool safeOrdinaryResumes(const Pattern& rule, const ClassSet& anchors,
                         const ClassSet& followers, const Frame& frame) {
  const auto& graph = rule.graph;
  if (!rule.finalActions.empty()) {
    // A final caret leaves the closing glyph in backup. A nested lookup
    // on that glyph could change its class or its eligibility.
    for (auto action : rule.finalActions)
      if (action.lookup != ChainAction::Restart || action.distance) return false;
    for (const auto& pos : graph.positions)
      if (pos.next.back() == graph.end() && (overlap(pos.classes, anchors) || !pos.outputs.empty()))
        return false;
    return true;
  }
  for (const auto& pos : graph.positions) {
    if (pos.outputs.empty()) continue;
    for (auto action : pos.outputs)
      if (action.lookup == ChainAction::Restart || action.distance) return false;
    // Any last nested call may leave an anchor glyph in backup, even if
    // the original target belonged to another class.
    if (couldEnterReplay(graph, pos.next, followers, frame)) return false;
  }
  const auto withoutCalls = closure(graph, graph.entry, [](const Position& p) { return p.outputs.empty(); });
  if (canEnd(graph, withoutCalls))
    for (int p : graph.entry) {
      const auto& pos = graph.positions[p];
      if (overlap(pos.classes, anchors) && couldEnterReplay(graph, pos.next, followers, frame)) return false;
    }
  return true;
}
}  // namespace

std::optional<GuardedReplay> guardedReplay(std::span<const Pattern> block, const Pattern& rule,
                                           const LookupSite& site) {
  if (site.begin != site.observed ||
      std::any_of(site.calls.begin(), site.calls.end(), [](ChainAction a) { return a.distance != 0; }))
    return {};
  auto frame = replayFrame(std::span(&rule, 1));
  if (!frame) return {};
  const ClassSet& anchors = rule.graph.positions[site.begin].classes;
  if (overlap(anchors, frame->starts) || overlap(anchors, frame->ends)) return {};
  ClassSet followers = frame->body;
  for (unsigned cls : anchors) followers.erase(cls);
  for (const auto& other : block) {
    if (other.backup) return {};
    for (int p : other.graph.entry)
      if (overlap(followers, other.graph.positions[p].classes)) return {};
  }
  if (followers.empty() || !winningSiteFollowedBy(rule.graph, site.begin, followers)) return {};
  for (const auto& other : block)
    if (!safeOrdinaryResumes(other, anchors, followers, *frame) ||
        !safeFailureSkip(other.graph, *frame, anchors)) return {};

  // The winning chain restarts immediately after its captured glyph. Only
  // its replay can start on this follower with that glyph in backup. The
  // disjoint closing class recovers the exact endpoint of the winning rule.
  Pattern replay{rule.actionid, 1, {{0}, {{anchors, {1}, site.calls}, {followers, {2,3}, {}},
                                         {frame->body, {2,3}, {}}, {frame->ends, {4}, {}}}},
                 rule.finalActions};
  return GuardedReplay{std::move(frame->starts), anchors, std::move(followers), std::move(replay)};
}

Pattern GuardedReplay::skip(unsigned chain) const {
  // Before an interior candidate, skip ordinary nonstarters. Once an
  // anchor arrives, keep its predecessor as the restart, replacing it
  // only on another anchor. A genuine match wins outside the interior.
  ClassSet entry = starts;
  entry.insert(anchors.begin(), anchors.end());
  const ChainAction skip{chain, 0, ChainAction::Restart}, retry{chain, 1, ChainAction::Restart};
  enum { Entry, BeforeAnchor, Anchor, AfterAnchor, End };
  return {chain, 0, {{Entry}, {
      {entry,     {BeforeAnchor, Anchor, End}, {}},
      {followers, {BeforeAnchor, Anchor, End}, {skip}},
      {anchors,   {Anchor, AfterAnchor, End}, {retry}},
      {followers, {Anchor, AfterAnchor, End}, {}}
  }}, {}};
}
}  // namespace feayy::complex_chain
