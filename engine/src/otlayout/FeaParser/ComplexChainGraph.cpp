// SPDX-License-Identifier: MIT
#include "ComplexChainGraph.h"
#include <algorithm>
#include <stdexcept>

namespace feayy::complex_chain {
namespace {
template<class T> void unique(std::vector<T>& values) {
  std::sort(values.begin(), values.end());
  values.erase(std::unique(values.begin(), values.end()), values.end());
}

ClassSet alphabet(const Graph& graph) {
  ClassSet result;
  for (const auto& pos : graph.positions) result.insert(pos.classes.begin(), pos.classes.end());
  return result;
}

Positions advance(const Graph& graph, const Positions& active, unsigned classIndex) {
  Positions next;
  for (int p : active) {
    if (p == graph.end() || !graph.positions[p].classes.contains(classIndex)) continue;
    const auto& follow = graph.positions[p].next;
    next.insert(next.end(), follow.begin(), follow.end());
  }
  unique(next);
  return next;
}

bool accepts(const Graph& graph, const Positions& active) {
  return !active.empty() && active.back() == graph.end();
}

// Run a finite graph search. States live in the set so their addresses remain stable.
template<class State, class Explore>
bool search(State initial, Explore explore) {
  std::set<State> visited;
  std::vector<const State*> work;
  auto add = [&](State state) {
    auto [it, inserted] = visited.insert(std::move(state));
    if (inserted) {
      if (visited.size() > UINT16_MAX) throw std::runtime_error("complex chain analysis exceeds 65535 states");
      work.push_back(&*it);
    }
  };
  add(std::move(initial));
  while (!work.empty()) {
    const State& state = *work.back();
    work.pop_back();
    if (explore(state, add)) return true;
  }
  return false;
}
}  // namespace

std::vector<Positions> Graph::predecessors() const {
  std::vector<Positions> pred(end() + 1);
  for (int p : entry) pred[p].push_back(-1);
  for (int p = 0; p < end(); ++p)
    for (int q : positions[p].next) pred[q].push_back(p);
  return pred;
}

SiteAnalysis analyzeSite(const Graph& graph, int site) {
  struct Path {
    int count = -1;  // -1 is inactive, 2 means two or more visits on this path.
    bool latest = false, all = true;
    auto operator<=>(const Path&) const = default;
  };
  struct State {
    std::vector<Path> paths;
    bool accepted = false;
    auto operator<=>(const State&) const = default;
  };
  State start{std::vector<Path>(graph.end() + 1)};
  for (int p : graph.entry) start.paths[p].count = 0;
  SiteAnalysis result;
  const auto classes = alphabet(graph);
  search(std::move(start), [&](const State& state, auto add) {
    for (unsigned classIndex : classes) {
      bool found = state.paths[site].count >= 0 && graph.positions[site].classes.contains(classIndex);
      State next{std::vector<Path>(graph.end() + 1), state.accepted};
      bool advanced = false;
      for (int p = 0; p < graph.end(); ++p) {
        Path path = state.paths[p];
        if (path.count < 0 || !graph.positions[p].classes.contains(classIndex)) continue;
        advanced = true;
        if (found) {
          path.latest = p == site;
          path.all &= path.latest;
          if (path.latest) path.count = std::min(2, path.count + 1);
        }
        // The lowest source predecessor wins at a merge, as in fsm.cpp.
        for (int dest : graph.positions[p].next)
          if (next.paths[dest].count < 0) next.paths[dest] = path;
      }
      if (!advanced) continue;
      const auto& end = next.paths.back();
      if (end.count >= 0) {
        result.direct &= end.all;
        result.latest &= end.latest;
        result.atMostOne &= end.count <= 1;
        next.accepted = true;
      } else if (found && state.accepted) {
        // End of input here would retain the previous winner and the extra call.
        result.direct = false;
        result.latest = false;
      }
      add(std::move(next));
    }
    return false;
  });
  return result;
}

bool canAcceptTwice(const Graph& graph) {
  const auto classes = alphabet(graph);
  using State = std::pair<Positions, bool>;
  return search(State{graph.entry, false}, [&](const State& state, auto add) {
    for (unsigned classIndex : classes) {
      auto next = advance(graph, state.first, classIndex);
      if (next.empty()) continue;
      bool final = accepts(graph, next);
      if (final && state.second) return true;
      add(State{std::move(next), state.second || final});
    }
    return false;
  });
}

// Remember only whether the glyph after the winning capture is a legal
// replay entry. The predecessor order is the same as register determinization.
bool winningSiteFollowedBy(const Graph& graph, int site, const ClassSet& followers) {
  enum Status { Inactive, Other, AtSite, Followed };
  std::vector<Status> start(graph.end() + 1, Inactive);
  for (int p : graph.entry) start[p] = Other;
  const auto classes = alphabet(graph);
  return !search(std::move(start), [&](const std::vector<Status>& state, auto add) {
    for (unsigned cls : classes) {
      std::vector<Status> next(state.size(), Inactive);
      for (int p = 0; p < graph.end(); ++p) {
        if (state[p] == Inactive || !graph.positions[p].classes.contains(cls)) continue;
        Status value = state[p];
        if (p == site) value = AtSite;
        else if (value == AtSite) value = followers.contains(cls) ? Followed : Other;
        for (int q : graph.positions[p].next) if (next[q] == Inactive) next[q] = value;
      }
      if (next.back() != Inactive && next.back() != Followed) return true;
      if (std::any_of(next.begin(), next.end(), [](Status s) { return s != Inactive; })) add(std::move(next));
    }
    return false;
  });
}

bool sameLanguage(const Graph& lhs, const Graph& rhs) {
  ClassSet classes = alphabet(lhs);
  classes.merge(alphabet(rhs));
  using Pair = std::pair<Positions, Positions>;
  return !search(Pair{lhs.entry, rhs.entry}, [&](const Pair& state, auto add) {
    if (accepts(lhs, state.first) != accepts(rhs, state.second)) return true;
    for (unsigned classIndex : classes) {
      Pair next{advance(lhs, state.first, classIndex), advance(rhs, state.second, classIndex)};
      if (!next.first.empty() || !next.second.empty()) add(std::move(next));
    }
    return false;
  });
}

namespace {
using Cursor = std::pair<unsigned, int>;
using Frontier = std::vector<Cursor>;

Frontier entry(const std::vector<Pattern>& patterns, unsigned backup) {
  Frontier active;
  for (unsigned i = 0; i < patterns.size(); ++i) {
    const auto& pattern = patterns[i];
    if (pattern.backup == backup)
      for (int p : pattern.graph.entry) active.emplace_back(i, p);
    else if (pattern.backup < backup)
      active.emplace_back(i, int(pattern.backup) - int(backup));
  }
  return active;
}

Frontier step(const std::vector<Pattern>& patterns, const Frontier& active, unsigned classIndex,
              std::vector<ChainAction>* outputs = nullptr, std::vector<unsigned>* sites = nullptr) {
  Frontier next;
  for (auto [i, p] : active) {
    const auto& graph = patterns[i].graph;
    if (p < -1) next.emplace_back(i, p + 1);
    else if (p == -1) for (int q : graph.entry) next.emplace_back(i, q);
    else if (p < graph.end() && graph.positions[p].classes.contains(classIndex)) {
      const auto& pos = graph.positions[p];
      for (int q : pos.next) next.emplace_back(i, q);
      if (pos.writesCapture) {
        if (sites) sites->push_back(i);
      } else if (outputs) outputs->insert(outputs->end(), pos.outputs.begin(), pos.outputs.end());
    }
  }
  unique(next);
  return next;
}

// Earliest source alternative at this endpoint. The reader retains the last
// such endpoint when a longer alternative subsequently fails.
int winner(const std::vector<Pattern>& patterns, const Frontier& active) {
  for (auto [i, p] : active) if (p == patterns[i].graph.end()) return int(i);
  return -1;
}

using SiteCounts = std::map<unsigned, unsigned>;
using Hits = std::vector<unsigned>;

struct Fresh {
  Frontier active;
  SiteCounts sites;
  std::set<unsigned> different;  // Original and fresh runs have different last targets.
  bool accepted = false;
  auto operator<=>(const Fresh&) const = default;
};
struct RestartPoint {
  unsigned slot;
  Fresh fresh;
  auto operator<=>(const RestartPoint&) const = default;
};
struct BackupCursor {
  unsigned pattern, remaining;
  int position;
  bool crossedSite = false;
  auto operator<=>(const BackupCursor&) const = default;
};
struct State {
  Frontier active;
  std::vector<RestartPoint> restarts;
  SiteCounts sites, acceptCount;
  std::vector<BackupCursor> backups;
  unsigned backupLeft = 0, actionid = 0;
  std::vector<ChainAction> outputs;
  auto operator<=>(const State&) const = default;
};

constexpr unsigned SlotBase = 0x10000;

// Track distinct fresh runs beginning after previously read glyphs. Each slot
// queues a restart on that glyph. Only slots selected by an accepting state
// get chain IDs in the font.
struct RestartPlanner {
  const std::vector<Pattern>& patterns;
  const ClassSet& guardedAnchors;
  unsigned nextChain, maxBackup = 0;
  std::vector<bool> watch, endOnly;
  Frontier unbacked;
  std::vector<BackupCursor> backed;
  bool needed = false;
  std::map<std::pair<unsigned, unsigned>, unsigned> extraChains;

  RestartPlanner(const std::vector<Pattern>& patterns, unsigned nextChain, const ClassSet& guardedAnchors)
    : patterns(patterns), guardedAnchors(guardedAnchors), nextChain(nextChain) {
    for (unsigned i = 0; i < patterns.size(); ++i) {
      const auto& pattern = patterns[i];
      for (int p : pattern.graph.entry) {
        if (pattern.backup) backed.push_back({i, pattern.backup, p});
        else unbacked.emplace_back(i, p);
      }
      maxBackup = std::max(maxBackup, pattern.backup);
      bool hasCall = std::any_of(pattern.finalActions.begin(), pattern.finalActions.end(),
                                 [](ChainAction a) { return a.lookup != ChainAction::Restart; });
      watch.push_back(hasCall && canAcceptTwice(pattern.graph));
      endOnly.push_back(pattern.captureActions.empty() &&
                        std::none_of(pattern.graph.positions.begin(), pattern.graph.positions.end(),
                                     [](const Position& p) { return !p.outputs.empty(); }));
      needed |= watch.back() || !pattern.captureActions.empty();
    }
  }

  unsigned allocate() {
    if (nextChain > 255) throw std::runtime_error("the restart encoding exceeds 255 chain IDs");
    return nextChain++;
  }

  // A draft chain accumulates lookup calls. Queue them on the first write.
  // A second write to the winning capture requires a fresh attempt that
  // selects the same glyph and queues those calls exactly once.
  void record(SiteCounts& counts, const Hits& hits, std::vector<ChainAction>* outputs = nullptr) const {
    for (unsigned i : hits) {
      unsigned& count = counts[i];
      if (!count && outputs) {
        const auto& calls = patterns[i].captureActions;
        outputs->insert(outputs->end(), calls.begin(), calls.end());
      }
      count = std::min(2u, count + 1);
    }
  }

  bool needsLatestReplay(int win, const SiteCounts& counts) const {
    return win >= 0 && counts.contains(win) && counts.at(win) > 1;
  }

  // Continuously match the bounded backtracks. This gives the real entry
  // after this glyph without storing all strings of the last maxBackup classes.
  Fresh freshEntry(const State& state, State& next, unsigned classIndex) const {
    Fresh fresh{unbacked};
    auto read = [&](BackupCursor cursor) {
      const auto& pattern = patterns[cursor.pattern];
      if (cursor.position == pattern.graph.end()) return;
      const auto& pos = pattern.graph.positions[cursor.position];
      if (!pos.classes.contains(classIndex)) return;
      cursor.crossedSite |= pos.writesCapture;
      --cursor.remaining;
      for (int dest : pos.next) {
        if (cursor.remaining) {
          cursor.position = dest;
          next.backups.push_back(cursor);
        } else {
          fresh.active.emplace_back(cursor.pattern, dest);
          if (cursor.crossedSite) fresh.sites[cursor.pattern] = 2;
        }
      }
    };
    for (auto cursor : backed) read(cursor);
    for (auto cursor : state.backups) read(cursor);
    unique(next.backups);
    unique(fresh.active);
    for (const auto& site : next.sites) fresh.different.insert(site.first);
    for (const auto& site : fresh.sites) fresh.different.insert(site.first);
    return fresh;
  }

  unsigned transition(const State& state, State& next, unsigned classIndex, int win, const Hits& hits) {
    next.sites = state.sites;
    record(next.sites, hits, &next.outputs);
    next.acceptCount = state.acceptCount;
    const bool repeated = win >= 0 && watch[win] && next.acceptCount[next.actionid]++ > 0;
    const bool latest = needsLatestReplay(win, next.sites);
    std::set<Fresh> distinct;
    for (const auto& point : state.restarts) {
      Fresh fresh = point.fresh;
      Hits freshHits;
      fresh.active = step(patterns, fresh.active, classIndex, nullptr, &freshHits);
      if (fresh.active.empty()) continue;
      record(fresh.sites, freshHits);
      for (unsigned i : hits) fresh.different.insert(i);
      for (unsigned i : freshHits) {
        if (std::binary_search(hits.begin(), hits.end(), i)) fresh.different.erase(i);
        else fresh.different.insert(i);
      }
      int freshWin = winner(patterns, fresh.active);
      if (needsLatestReplay(freshWin, fresh.sites)) continue;
      // The common accepting endpoint supersedes any earlier winner. Equal
      // frontiers preserve all longer matches and tie breaks. Calls must be
      // recoverable from the endpoint or the very same last target.
      if ((repeated || latest) && fresh.active == next.active &&
          std::all_of(next.active.begin(), next.active.end(), [&](Cursor c) {
            return endOnly[c.first] || (!patterns[c.first].captureActions.empty() && !fresh.different.contains(c.first));
          })) return SlotBase + point.slot;

      // A run used for replay must reach the common endpoint before it can
      // itself restart. A second watched acceptance could end it sooner.
      if (freshWin >= 0 && watch[freshWin]) {
        if (fresh.accepted) continue;
        fresh.accepted = true;
      }
      if (distinct.insert(fresh).second) next.restarts.push_back({point.slot, std::move(fresh)});
    }
    if (latest)
      throw std::runtime_error("no fresh start preserves the winning lookup target and competing continuations");
    if (repeated) {
      if (!endOnly[win]) throw std::runtime_error("repeated endpoint has unresolved interior lookups");
      // Finite overlapping endpoints can use different chains until two
      // runs converge. Older endpoint calls stay unselected.
      auto [it, inserted] = extraChains.try_emplace({next.actionid, next.acceptCount.at(next.actionid)});
      if (inserted) it->second = allocate();
      next.actionid = it->second;
    }

    auto fresh = freshEntry(state, next, classIndex);
    if (state.backupLeft) {
      next.backupLeft = state.backupLeft - 1;
      return 0;
    }
    // A guarded anchor reserves the following boundary for its winning register.
    if (!fresh.active.empty() && !guardedAnchors.contains(classIndex) && distinct.insert(fresh).second) {
      unsigned slot = 0;
      for (const auto& point : next.restarts) {
        if (point.slot != slot) break;
        ++slot;
      }
      RestartPoint point{slot, std::move(fresh)};
      auto place = std::lower_bound(next.restarts.begin(), next.restarts.end(), point);
      next.restarts.insert(place, std::move(point));
      next.outputs.push_back({SlotBase + slot, 0, ChainAction::Restart});
    }
    return 0;
  }
};
}  // namespace

void determinize(const std::vector<Pattern>& patterns, unsigned classes, unsigned nextChain,
                 const ClassSet& guardedAnchors, ComplexChainSubtable& table) {
  RestartPlanner planner(patterns, nextChain, guardedAnchors);
  std::map<State, unsigned> ids;
  std::vector<const State*> work;
  auto intern = [&](State state) {
    auto [it, inserted] = ids.try_emplace(std::move(state), ids.size());
    if (inserted) {
      if (ids.size() > UINT16_MAX) throw std::runtime_error("complex chain exceeds 65535 states before minimization");
      work.push_back(&it->first);
    }
    return it->second;
  };
  for (unsigned b = 0; b <= planner.maxBackup; ++b) {
    State start{entry(patterns, b)};
    if (planner.needed) start.backupLeft = b;
    table.backupNode.push_back(intern(std::move(start)));
  }

  for (size_t i = 0; i < work.size(); ++i) {
    const State& state = *work[i];
    ChainNode node{.actionid = state.actionid, .ChainAction = state.outputs};
    for (unsigned classIndex = 0; !state.active.empty() && classIndex <= classes; ++classIndex) {
      State next;
      Hits hits;
      next.active = step(patterns, state.active, classIndex, &next.outputs, &hits);
      if (next.active.empty()) continue;
      int win = winner(patterns, next.active);
      if (win >= 0) next.actionid = patterns[win].actionid;

      if (planner.needed) {
        if (unsigned actionid = planner.transition(state, next, classIndex, win, hits)) {
          State retry;
          retry.actionid = actionid;
          node.ClassNode.push_back({.classIndex = classIndex, .chainNode = intern(std::move(retry))});
          continue;
        }
      }
      if (win >= 0)
        for (auto action : patterns[win].finalActions) {
          action.chainid = next.actionid;
          next.outputs.push_back(action);
        }
      node.ClassNode.push_back({.classIndex = classIndex, .chainNode = intern(std::move(next))});
    }
    table.ChainNode.push_back(std::move(node));
  }

  if (!planner.needed) return;
  std::map<unsigned, unsigned> used;
  for (auto& node : table.ChainNode) if (node.actionid >= SlotBase) {
    auto [it, inserted] = used.try_emplace(node.actionid);
    if (inserted) it->second = planner.allocate();
    node.actionid = it->second;
  }
  for (auto& node : table.ChainNode) {
    std::erase_if(node.ChainAction, [&](ChainAction a) { return a.chainid >= SlotBase && !used.contains(a.chainid); });
    for (auto& a : node.ChainAction) if (a.chainid >= SlotBase) a.chainid = used.at(a.chainid);
  }
}
}  // namespace feayy::complex_chain
