// SPDX-License-Identifier: MIT
#include "ComplexChainTDFA.h"
#include <algorithm>
#include <bitset>
#include <deque>
#include <stdexcept>

namespace feayy::complex_chain {
namespace {
// A cycle means the scan can read arbitrarily far from its entry.
template <typename Nodes, typename Successors>
std::optional<unsigned> maximumRead(const Nodes& nodes, Successors successors) {
  std::vector<unsigned> incoming(nodes.size()), length(nodes.size());
  for (const auto& node : nodes) successors(node, [&](unsigned dest) { ++incoming[dest]; });
  std::deque<unsigned> pending;
  for (unsigned i = 0; i < incoming.size(); ++i) if (!incoming[i]) pending.push_back(i);
  size_t visited = 0;
  unsigned extent = 0;
  while (!pending.empty()) {
    unsigned i = pending.front();
    pending.pop_front();
    ++visited;
    successors(nodes[i], [&](unsigned dest) {
      length[dest] = std::max(length[dest], length[i] + 1);
      extent = std::max(extent, length[dest]);
      if (!--incoming[dest]) pending.push_back(dest);
    });
  }
  if (visited == nodes.size()) return extent;
  return {};
}

// Specialize a bounded scalar machine by the ages of its register values.
// A chain per accepting depth snapshots exactly the winning calls, including
// an earlier acceptance when a longer continuation subsequently fails.
bool lowerFinite(const Machine& m, ComplexChainSubtable& out) {
  if (m.histories || m.entry.size() > 256) return false;
  auto extent = maximumRead(m.nodes, [](const Machine::Node& node, auto visit) {
    for (const auto& edge : node.edges) visit(edge.node);
  });
  // Leave room for the first failing glyph and the next ordinary start.
  if (!extent || *extent > 253) return false;

  struct State {
    unsigned node, depth;
    std::vector<unsigned> positions;
    auto operator<=>(const State&) const = default;
  };
  std::map<State, unsigned> ids;
  std::vector<const State*> work;
  auto intern = [&](State key) {
    auto [it, added] = ids.try_emplace(std::move(key), ids.size());
    if (added) work.push_back(&it->first);
    return it->second;
  };
  std::vector<unsigned> entries;
  std::vector<ChainNode> nodes;
  for (auto entry : m.entry) entries.push_back(intern({entry, 0, {}}));
  for (size_t i = 0; i < work.size(); ++i) {
    // The draft puts the node-offset array before its 16-bit ClassDef offset.
    if (work.size() > (UINT16_MAX - 10 - entries.size() * 2) / 4) return false;
    const auto& state = *work[i];
    const auto& row = m.nodes[state.node];
    ChainNode node;
    if (row.final) {
      node.actionid = state.depth;
      for (auto call : m.finals[row.final].calls) {
        auto saved = state.positions.at(call.position);
        if (saved) node.ChainAction.push_back({node.actionid, state.depth - saved, call.lookup});
      }
    }
    for (const auto& e : row.edges) {
      State next{e.node, state.depth + 1, {}};
      for (auto op : m.programs[e.program]) {
        if (next.positions.size() <= op.target) next.positions.resize(op.target + 1);
        next.positions[op.target] = op.opcode == Machine::SetPosition ? next.depth :
                                    op.opcode == Machine::CopyPosition ? state.positions.at(op.operand) : 0;
      }
      node.ClassNode.push_back({e.classIndex, intern(std::move(next))});
    }
    nodes.push_back(std::move(node));
  }
  out.backupNode = std::move(entries);
  out.ChainNode = std::move(nodes);
  out.maxLoop = std::max(8u, *extent + 2);
  return true;
}

// Independent branches can have their own winning chain. Split only between
// intervals with no shared consuming position or crossing edge. At the common
// final, every predecessor in the first interval has higher VMF priority.
std::vector<TaggedRule> independentBranches(const TaggedRule& rule) {
  std::vector<int> reach(rule.end());
  for (int p = 0; p < rule.end(); ++p) {
    reach[p] = std::max(reach[p], p);
    for (const auto& e : rule.positions[p].edges) if (e.next != rule.end()) {
      int low = std::min(p, e.next);
      reach[low] = std::max(reach[low], std::max(p, e.next));
    }
  }
  std::vector<TaggedRule> branches;
  for (int first = 0; first < rule.end();) {
    int last = reach[first];
    for (int p = first + 1; p <= last; ++p) last = std::max(last, reach[p]);
    TaggedRule branch{rule.backup};
    for (int p : rule.entry) if (first <= p && p <= last) branch.entry.push_back(p - first);
    if (!branch.entry.empty()) {
      branch.positions.assign(rule.positions.begin() + first, rule.positions.begin() + last + 1);
      for (auto& pos : branch.positions) for (auto& e : pos.edges)
        e.next = e.next == rule.end() ? branch.end() : e.next - first;
      branches.push_back(std::move(branch));
    }
    first = last + 1;
  }
  return branches;
}

// Attach the common final suffix at acceptance. Move a conditional edge
// action to its destination only if every predecessor carries that action.
Pattern draftPattern(TaggedRule rule, unsigned actionid) {
  Pattern pattern{actionid, rule.backup};
  auto& graph = pattern.graph;
  graph.entry = rule.entry;
  std::optional<std::vector<unsigned>> suffix;
  for (const auto& pos : rule.positions) for (const auto& e : pos.edges) if (e.next == rule.end()) {
    if (!suffix) suffix = e.calls;
    else {
      auto same = std::mismatch(suffix->rbegin(), suffix->rend(), e.calls.rbegin(), e.calls.rend());
      suffix->erase(suffix->begin(), same.first.base());
    }
  }
  for (auto lookup : *suffix) pattern.finalActions.push_back({actionid, 0, lookup});
  for (auto& p : rule.positions) {
    auto& pos = graph.positions.emplace_back(Position{p.classes, {}, {}});
    for (auto& e : p.edges) {
      pos.next.push_back(e.next);
      if (e.next == rule.end()) e.calls.resize(e.calls.size() - suffix->size());
    }
    const auto& calls = p.edges.front().calls;
    if (std::all_of(p.edges.begin(), p.edges.end(), [&](const TaggedEdge& e) { return e.calls == calls; })) {
      for (auto lookup : calls) pos.outputs.push_back({actionid, 0, lookup});
      for (auto& e : p.edges) e.calls.clear();
    }
  }
  auto predecessors = graph.predecessors();
  std::map<int, std::vector<unsigned>> remaining;
  for (const auto& p : rule.positions) for (const auto& e : p.edges) if (!e.calls.empty())
    remaining.try_emplace(e.next, e.calls);
  for (const auto& [q, calls] : remaining) {
    for (int prev : predecessors[q]) {
      if (prev < 0) throw std::runtime_error("conditional actions at draft entry");
      const auto& edges = rule.positions[prev].edges;
      auto it = std::find_if(edges.begin(), edges.end(), [&](const TaggedEdge& e) { return e.next == q; });
      if (it->calls != calls)
        throw std::runtime_error("conditional lookup histories enter the same glyph through different edges");
    }
    auto& outputs = q == graph.end() ? pattern.finalActions : graph.positions[q].outputs;
    std::vector<ChainAction> actions;
    for (auto lookup : calls) actions.push_back({actionid, unsigned(q != graph.end()), lookup});
    outputs.insert(outputs.begin(), actions.begin(), actions.end());
  }
  return pattern;
}

// One-in/one-out transitions fix glyph distances. A branch, join or entry
// splits the window. No source quantifier survives to this stage.
std::vector<LookupSite> lookupSites(Graph& graph, const std::vector<Positions>& pred) {
  std::vector<LookupSite> sites;
  for (int first = 0; first < graph.end(); ++first) {
    if (pred[first].size() == 1 && pred[first][0] >= 0 && graph.positions[pred[first][0]].next.size() == 1)
      continue;
    Positions window{first};
    for (;;) {
      const auto& next = graph.positions[window.back()].next;
      if (next.size() != 1 || next[0] == graph.end() || pred[next[0]].size() != 1) break;
      window.push_back(next[0]);
    }
    // Outputs anchored at the start can be queued as soon as the last
    // target is read, without waiting for an unmarked end of the window.
    if (pred[first] == Positions{-1} && graph.positions[window.back()].next != Positions{graph.end()})
      while (window.size() > 1 && graph.positions[window.back()].outputs.empty()) window.pop_back();
    LookupSite site{first, window.back(), unsigned(window.size() - 1), {}};
    for (unsigned i = 0; i < window.size(); ++i) {
      auto& outputs = graph.positions[window[i]].outputs;
      for (auto action : outputs) {
        action.distance += site.distance - i;
        if (action.distance > 255) throw std::runtime_error("action distance exceeds 255 eligible glyphs");
        site.calls.push_back(action);
      }
      outputs.clear();
    }
    if (!site.calls.empty()) sites.push_back(std::move(site));
  }
  return sites;
}

Graph prefixTo(Graph graph, int site) {
  auto cut = [&](Positions& positions) {
    std::erase(positions, graph.end());
    std::replace(positions.begin(), positions.end(), site, graph.end());
    std::sort(positions.begin(), positions.end());
  };
  cut(graph.entry);
  for (auto& pos : graph.positions) cut(pos.next);
  return graph;
}

struct Lowering {
  unsigned nextChain;
  std::optional<Frame> frame;
  const CompilerOptions& options;
  std::span<const Pattern> sourceRules;
  std::vector<Pattern> patterns, replays;
  Graph replayPrefix;
  std::vector<GuardedReplay> guards;
  ClassSet guardedAnchors;

  unsigned newChain() {
    if (nextChain > 255) throw std::runtime_error("the restart encoding exceeds 255 chain IDs");
    return nextChain++;
  }

  // In a disjoint frame a restart can enter the site itself with one
  // glyph of backup. The new entry must recover every target in order.
  bool addBackupReplay(const Pattern& main, const LookupSite& site, bool requireInterior) {
    if (!frame || site.distance > 255 ||
        std::any_of(site.calls.begin(), site.calls.end(), [&](ChainAction a) { return a.distance > site.distance; }))
      return false;
    const auto& classes = main.graph.positions[site.begin].classes;
    if (requireInterior && (overlap(classes, frame->starts) || overlap(classes, frame->ends))) return false;
    auto prefix = prefixTo(main.graph, site.begin);
    if (!replays.empty() && !sameLanguage(prefix, replayPrefix)) return false;
    Pattern replay = main;
    replay.backup = 1;
    replay.graph.entry = {site.begin};
    if (!analyzeSite(replay.graph, site.observed).direct) return false;
    replayPrefix = std::move(prefix);
    replay.graph.positions[site.observed].outputs = site.calls;
    replays.push_back(std::move(replay));
    return true;
  }

  bool addGuardedReplay(const Pattern& main, const LookupSite& site) {
    auto guard = guardedReplay(sourceRules, main, site);
    if (!guard) return false;
    for (const auto& other : guards)
      if (overlap(other.anchors, guard->anchors) || overlap(other.anchors, guard->followers) ||
          overlap(other.followers, guard->anchors) || overlap(other.starts, guard->anchors) ||
          overlap(other.anchors, guard->starts)) return false;
    guardedAnchors.insert(guard->anchors.begin(), guard->anchors.end());
    guards.push_back(std::move(*guard));
    return true;
  }

  void lower(Pattern main) {
    auto& graph = main.graph;
    const auto pred = graph.predecessors();
    auto sites = lookupSites(graph, pred);
    for (const auto& site : sites) {
      auto history = analyzeSite(graph, site.observed);
      if (pred[graph.end()] == Positions{site.observed} && history.atMostOne) {
        main.finalActions.insert(main.finalActions.begin(), site.calls.begin(), site.calls.end());
      } else if (history.direct) {
        graph.positions[site.observed].outputs = site.calls;
      } else {
        if (!history.atMostOne)
          throw std::runtime_error("format 1 cannot encode this repeated lookup history");
        if (sites.size() != 1)
          throw std::runtime_error("repeated and separated lookup sites need independent histories");
        const bool backed = addBackupReplay(main, site, true) ||
                            (!frame && !history.latest && addGuardedReplay(main, site));
        auto scans = registerScans(main, site, backed ? ReplayEntry::Backup : ReplayEntry::FreshStart,
                                   nextChain, options);
        for (auto& scan : scans) patterns.push_back(std::move(scan));
        return;
      }
    }
    patterns.push_back(std::move(main));
  }

  void finish() {
    for (auto& guard : guards) {
      patterns.push_back(std::move(guard.replay));
      patterns.push_back(guard.skip(newChain()));
    }
    if (replays.empty()) return;
    const auto& [starts, body, ends] = *frame;
    patterns.insert(patterns.end(), replays.begin(), replays.end());
    // A new unanchored fragment must pass as a unit. Only a confirmed restart
    // enters the replay with the first glyph of its site already in backup.
    const unsigned skip = newChain();
    std::vector<ChainAction> mark{{skip, 0, ChainAction::Restart}};
    patterns.push_back({skip, 0, {{0}, {{body, {1,2}, mark}, {body, {1,2}, mark}}}, {}});
    patterns.push_back({skip, 0, {{0}, {{body, {1,2}, mark}, {body, {1,2}, mark}, {ends, {3}, mark}}}, {}});
  }
};

void minimize(ComplexChainSubtable& table) {
  auto& nodes = table.ChainNode;
  std::vector<std::bitset<256>> reachable(nodes.size());
  for (size_t i = 0; i < nodes.size(); ++i) reachable[i].set(nodes[i].actionid);
  bool changed;
  do {
    changed = false;
    for (size_t i = nodes.size(); i--;) {
      auto previous = reachable[i];
      for (const auto& transition : nodes[i].ClassNode) reachable[i] |= reachable[transition.chainNode];
      changed |= previous != reachable[i];
    }
  } while (changed);
  for (size_t i = 0; i < nodes.size(); ++i)
    std::erase_if(nodes[i].ChainAction, [&](ChainAction action) { return !reachable[i][action.chainid]; });

  std::vector<unsigned> groups(nodes.size());
  std::vector<ChainNode> compact;
  for (;;) {
    std::map<ChainNode, unsigned> ids;
    std::vector<unsigned> next;
    compact.clear();
    for (auto node : nodes) {
      for (auto& transition : node.ClassNode) transition.chainNode = groups[transition.chainNode];
      auto [it, inserted] = ids.try_emplace(node, ids.size());
      next.push_back(it->second);
      if (inserted) compact.push_back(std::move(node));
    }
    if (groups == next) break;
    groups = std::move(next);
  }
  for (auto& nodeIndex : table.backupNode) nodeIndex = groups[nodeIndex];
  nodes = std::move(compact);
}

void useDefaultTransitions(ComplexChainSubtable& table, unsigned classCount) {
  // Class 0 and the numbered classes exhaust the ClassDef. For a complete
  // row, the most frequent destination can be encoded as the draft fallback.
  for (auto& node : table.ChainNode) {
    if (node.ClassNode.size() != classCount + 1 || node.ClassNode.back().classIndex == ClassNode::DefaultClass) continue;
    std::map<unsigned, unsigned> counts;
    for (const auto& transition : node.ClassNode) ++counts[transition.chainNode];
    auto best = std::max_element(counts.begin(), counts.end(),
                                 [](auto a, auto b) { return a.second < b.second; });
    if (best->second < 2) continue;
    std::erase_if(node.ClassNode, [&](const ClassNode& transition) { return transition.chainNode == best->first; });
    node.ClassNode.push_back({ClassNode::DefaultClass, best->first});
  }
}
// A lookup after the final caret can make a glyph beyond the resume point
// ineligible. If that glyph was the last one in the span, later scans cannot
// reach the old high-water mark. Track the order on each accepting path.
bool mayChangeAheadOfResume(const TaggedRule& rule) {
  enum Status { NoCaret, CaretAtLastAction, CallAfterCaret };
  std::vector<std::pair<int, Status>> work;
  std::vector<std::bitset<3>> seen(rule.end());
  for (int entry : rule.entry) work.emplace_back(entry, NoCaret);
  while (!work.empty()) {
    auto [p, status] = work.back();
    work.pop_back();
    if (p == rule.end()) {
      if (status == CallAfterCaret) return true;
      continue;
    }
    if (seen[p].test(status) || rule.positions[p].classes.empty()) continue;
    seen[p].set(status);
    for (const auto& edge : rule.positions[p].edges) {
      Status next = status;
      if (std::find(edge.calls.begin(), edge.calls.end(), ChainAction::Restart) != edge.calls.end())
        next = CaretAtLastAction; // All calls on this edge target the same glyph.
      else if (status != NoCaret && !edge.calls.empty())
        next = CallAfterCaret;
      work.emplace_back(edge.next, next);
    }
  }
  return false;
}

// After a speculative scan ends, this actionless suffix preserves the last
// winner and reaches the span end. Each subsequent attempt can reach the
// same high-water mark. The eight-bit maxLoop cannot skip an ordinary match.
void finishAtSpanEnd(ComplexChainSubtable& table, unsigned classes) {
  auto& nodes = table.ChainNode;
  unsigned sink = nodes.size();
  for (auto& n : nodes) if (n.ClassNode.size() < classes + 1)
    n.ClassNode.push_back({ClassNode::DefaultClass, sink});
  nodes.push_back({0, {}, {{ClassNode::DefaultClass, sink}}});
}

void lowerPatterns(const std::vector<TaggedRule>& rules, unsigned classes,
                   const CompilerOptions& options, ComplexChainSubtable& table) {
  std::vector<Pattern> patterns;
  for (const auto& rule : rules) for (auto& branch : independentBranches(rule)) {
    if (patterns.size() == 255) throw std::runtime_error("format 1 exceeds 255 chain IDs");
    patterns.push_back(draftPattern(std::move(branch), patterns.size() + 1));
  }
  Lowering lowering{unsigned(patterns.size()) + 1, replayFrame(patterns), options, patterns};
  for (const auto& pattern : patterns) lowering.lower(pattern);
  lowering.finish();
  determinize(lowering.patterns, classes, lowering.nextChain, lowering.guardedAnchors, table);
  // A framed scan cannot cross another source start before its disjoint
  // closing glyph. Its interior holds no ordinary match that recovery could
  // skip. Unframed scans may pass arbitrarily many other source starts.
  if (!lowering.frame) {
    auto extent = maximumRead(table.ChainNode, [](const ChainNode& node, auto visit) {
      for (const auto& e : node.ClassNode) visit(e.chainNode);
    });
    if (table.backupNode.size() == 1 && extent && *extent <= 253)
      table.maxLoop = std::max(8u, *extent + 2);
    else {
      if (std::any_of(rules.begin(), rules.end(), mayChangeAheadOfResume))
        throw std::runtime_error("format 1 cannot prove progress when a lookup follows the final caret");
      finishAtSpanEnd(table, classes);
    }
  }
}
} // namespace

void compileDraft(const Machine& machine, const std::vector<TaggedRule>& rules, unsigned classes,
                  const CompilerOptions& options, ComplexChainSubtable& table) {
  if (machine.entry.size() > 256) throw std::runtime_error("format 1 backtrack exceeds 255 eligible glyphs");
  // A bounded scan may call a lookup in backtrack when its final caret
  // always resumes after input. Replaying a backtrack action needs a
  // separate progress proof.
  bool actsInBacktrack = false;
  for (const auto& rule : rules) {
    auto back = std::span(rule.positions).first(rule.backup);
    if (std::ranges::none_of(back, [](const TaggedPosition& p) {
          return std::ranges::any_of(p.edges, [](const TaggedEdge& e) { return !e.calls.empty(); });
        })) continue;
    if (!rule.endsWithCaret())
      throw std::runtime_error("format 1 cannot prove progress for an action in backtrack");
    actsInBacktrack = true;
  }
  if (!lowerFinite(machine, table)) {
    if (actsInBacktrack) throw std::runtime_error("format 1 cannot prove progress for an action in backtrack");
    try {
      lowerPatterns(rules, classes, options, table);
    } catch (const std::runtime_error&) {
      if (!lowerPrefixRestarts(machine, rules, table)) throw;
    }
  }
  minimize(table);
  useDefaultTransitions(table, classes);
}
} // namespace feayy::complex_chain
