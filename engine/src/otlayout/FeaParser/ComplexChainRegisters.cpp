// SPDX-License-Identifier: MIT
#include "ComplexChainTDFA.h"
#include <algorithm>
#include <climits>
#include <stdexcept>

namespace feayy::complex_chain {
namespace {
constexpr int Inactive = -3, Save = -1;
struct RegisterLimit : std::runtime_error { using std::runtime_error::runtime_error; };

template<class Key> struct States {
  std::map<Key, unsigned> ids;
  std::vector<const Key*> work;

  unsigned intern(Key key) {
    auto [it, added] = ids.try_emplace(std::move(key), ids.size());
    if (added) {
      if (ids.size() > UINT16_MAX) throw RegisterLimit("register determinization exceeds 65535 states");
      work.push_back(&it->first);
    }
    return it->second;
  }
};

// A transition assigns each destination register in parallel from a register
// in the source state or from the glyph at the fixed save distance. Register numbers
// are local to a state. No register instructions are written to the font.
struct Transition {
  unsigned dest;
  std::vector<int> sources;
  auto operator<=>(const Transition&) const = default;
};
struct RegisterState {
  int finalRegister = Inactive;
  std::vector<bool> live;
  std::map<Transition, ClassSet> edges;
};

// Project one winning target from the tagged graph. The draft backend binds the
// resulting TDFA register writes to chain IDs and reuses their last restart.
std::vector<RegisterState> captureStates(const Graph& graph, int tag, bool coalesce, bool lookahead) {
  TaggedRule rule{0, graph.entry, {}};
  unsigned classes = 0;
  for (const auto& p : graph.positions) {
    auto& position = rule.positions.emplace_back(TaggedPosition{p.classes, {}});
    if (!p.classes.empty()) classes = std::max(classes, *p.classes.rbegin());
    for (int q : p.next) position.edges.push_back({q, {}});
  }
  const auto tdfa = compileRegisters({rule}, classes, Capture{tag, lookahead, coalesce});
  std::vector<RegisterState> result(tdfa.nodes.size());
  for (size_t i = 0; i < tdfa.nodes.size(); ++i) {
    const auto& node = tdfa.nodes[i];
    if (node.final) {
      const auto& targets = tdfa.finals[node.final].calls;
      if (targets.empty()) throw std::runtime_error("a winning path omits the replay target");
      if (!node.edges.empty()) throw std::runtime_error("register replay needs terminal accepting states");
      result[i].finalRegister = int(targets.front().position);
    }
    for (const auto& edge : node.edges) {
      std::vector<int> sources;
      for (const auto& op : tdfa.programs[edge.program]) {
        if (op.target != sources.size()) throw std::logic_error("noncanonical capture register");
        sources.push_back(op.opcode == Machine::SetPosition ? Save : int(op.operand));
      }
      result[edge.node].live.resize(sources.size());
      result[i].edges[{edge.node, std::move(sources)}].insert(edge.classIndex);
    }
  }
  return result;
}

// Trace only register contents that some accepting continuation can return.
void markLiveRegisters(std::vector<RegisterState>& states, bool removeDead) {
  for (auto& state : states) {
    if (!removeDead) std::fill(state.live.begin(), state.live.end(), true);
    if (state.finalRegister >= 0) state.live[state.finalRegister] = true;
  }
  if (!removeDead) return;
  bool changed;
  do {
    changed = false;
    for (size_t i = states.size(); i--;) {
      auto& state = states[i];
      for (const auto& [edge, classes] : state.edges) {
        const auto& needed = states[edge.dest].live;
        for (size_t d = 0; d < needed.size(); ++d) {
          int source = edge.sources[d];
          if (needed[d] && source != Save && !state.live[source]) {
            state.live[source] = true;
            changed = true;
          }
        }
      }
    }
  } while (changed);
}

struct Binding {
  unsigned state;
  std::vector<unsigned> chains;
  auto operator<=>(const Binding&) const = default;
};
struct ScanEdge {
  unsigned dest, marker;
  ClassSet classes;
};
struct ScanNode {
  unsigned winner = 0;
  std::vector<ScanEdge> edges;
};

// The last restart queued on a bound chain denotes its register's glyph.
// Read all surviving old bindings before allocating the current glyph a
// chain. Overwriting a chain still needed by a copy would lose an older beh.
std::vector<ScanNode> bindRegisters(const std::vector<RegisterState>& machine) {
  States<Binding> states;
  states.intern({0, {}});
  std::vector<ScanNode> scan;
  for (size_t i = 0; i < states.work.size(); ++i) {
    const auto& binding = *states.work[i];
    const auto& state = machine[binding.state];
    ScanNode node;
    if (state.finalRegister >= 0) node.winner = binding.chains.at(state.finalRegister);
    for (const auto& [edge, classes] : state.edges) {
      const auto& needed = machine[edge.dest].live;
      Binding next{edge.dest, std::vector<unsigned>(needed.size())};
      std::set<unsigned> used;
      unsigned marker = 0;
      for (size_t d = 0; d < needed.size(); ++d) {
        if (!needed[d]) continue;
        if (edge.sources[d] == Save) { marker = 1; continue; }
        next.chains[d] = binding.chains.at(edge.sources[d]);
        used.insert(next.chains[d]);
      }
      if (marker) {
        while (used.contains(marker)) ++marker;
        if (marker > 255) throw RegisterLimit("more than 255 register values are simultaneously live");
        for (size_t d = 0; d < needed.size(); ++d)
          if (needed[d] && edge.sources[d] == Save) next.chains[d] = marker;
      }
      node.edges.push_back({states.intern(std::move(next)), marker, classes});
    }
    scan.push_back(std::move(node));
  }
  return scan;
}

std::set<unsigned> winningChains(const std::vector<ScanNode>& scan) {
  std::set<unsigned> winners;
  for (const auto& node : scan) if (node.winner) winners.insert(node.winner);
  return winners;
}
}  // namespace

std::vector<Pattern> registerScans(const Pattern& source, const LookupSite& site, ReplayEntry entry,
                                   unsigned& nextChain, const CompilerOptions& options) {
  const auto& graph = source.graph;
  const bool backed = entry == ReplayEntry::Backup;
  // Backup needs the first glyph of the window. A fresh run queues calls
  // when the entire window has arrived, so each target is already in reach.
  int tag = backed && !options.useFixedTags ? site.begin : site.observed;
  unsigned saveDistance = backed && options.useFixedTags ? site.distance : 0;
  const auto& next = graph.positions[tag].next;
  const bool distanceFits = backed ? saveDistance < 255 :
      std::none_of(site.calls.begin(), site.calls.end(), [](ChainAction a) { return a.distance == 255; });
  const bool canDelay = distanceFits && !std::binary_search(next.begin(), next.end(), graph.end());
  auto build = [&](bool delay) {
    auto machine = captureStates(graph, tag, options.coalesceRegisters, delay);
    markLiveRegisters(machine, options.removeDeadStores);
    auto scan = bindRegisters(machine);
    return std::pair{std::move(machine), std::move(scan)};
  };
  bool delay = options.lookahead == Lookahead::On && canDelay;
  auto [machine, scan] = build(delay);
  auto winners = winningChains(scan);
  // Chain IDs share an eight-bit field across the whole subtable. Try the
  // extra local construction only when it can free one for another rule.
  if (options.lookahead == Lookahead::IfFewerChains && canDelay && winners.size() > 1) {
    try {
      auto [delayedMachine, delayedScan] = build(true);
      auto delayedWinners = winningChains(delayedScan);
      if (delayedWinners.size() < winners.size() && delayedScan.size() <= scan.size()) {
        machine = std::move(delayedMachine);
        scan = std::move(delayedScan);
        winners = std::move(delayedWinners);
        delay = true;
      }
    } catch (const RegisterLimit&) {
      // The eager construction already fits. A speculative optimization can be discarded.
    }
  }
  if (delay) ++saveDistance;
  if (auto* stats = options.metrics) {
    ++stats->rules;
    for (const auto& state : machine) {
      const unsigned live = std::count(state.live.begin(), state.live.end(), true);
      stats->peakLive = std::max(stats->peakLive, live);
      for (const auto& [edge, classes] : state.edges)
        for (size_t d = 0; d < edge.sources.size(); ++d)
          if (machine[edge.dest].live[d] && edge.sources[d] != int(d)) ++stats->operations;
    }
  }
  std::vector<Positions> outgoing(scan.size());
  int count = 0;
  for (size_t i = 0; i < scan.size(); ++i) {
    if (scan[i].edges.size() > size_t(INT_MAX - count))
      throw RegisterLimit("register scan exceeds the position index range");
    for (size_t j = 0; j < scan[i].edges.size(); ++j) outgoing[i].push_back(count++);
  }
  if (winners.empty()) throw std::runtime_error("register replay has no reachable winner");

  // Give each winning register value a distinct accepting chain. These
  // alternatives occupy the original rule's priority in the shared DFA.
  std::vector<Pattern> patterns;
  for (unsigned winner : winners) {
    unsigned id = source.actionid;
    if (backed || !patterns.empty()) {
      if (nextChain > 255) throw std::runtime_error("register replay exceeds 255 chain IDs");
      id = nextChain++;
    }
    Pattern pattern{id, source.backup};
    if (!backed) {
      pattern.finalActions = source.finalActions;
      pattern.captureActions = site.calls;
      for (auto& call : pattern.captureActions) {
        call.chainid = id;
        call.distance += saveDistance;
      }
    }
    pattern.graph.entry = outgoing.front();
    pattern.graph.positions.reserve(count);
    for (const auto& node : scan) for (const auto& edge : node.edges) {
      auto& pos = pattern.graph.positions.emplace_back(Position{edge.classes, outgoing[edge.dest], {}});
      if (scan[edge.dest].winner == winner) pos.next.push_back(count);
      if (edge.marker == winner) {
        if (backed) pos.outputs.push_back({id, saveDistance, ChainAction::Restart});
        else pos.writesCapture = true;
      }
    }
    patterns.push_back(std::move(pattern));
  }
  return patterns;
}
}  // namespace feayy::complex_chain
