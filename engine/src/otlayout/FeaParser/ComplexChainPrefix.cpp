// SPDX-License-Identifier: MIT
#include "ComplexChainTDFA.h"
#include <algorithm>

namespace feayy::complex_chain {
namespace {
using Calls = std::vector<unsigned>;

// Project a TDFA run onto one marked input glyph. Each position register
// is a bit, and each history keeps only calls made on that glyph. Only the
// marked transition can append, so the projected state space is finite.
struct State {
  unsigned node;
  bool marked;
  std::vector<bool> positions;
  std::vector<Calls> histories;
  auto operator<=>(const State&) const = default;
};

struct Edge {
  unsigned cls, plain, marked;
};
struct Row {
  Calls calls;
  std::vector<Edge> edges;
};
using Rows = std::vector<Row>;

Rows projectOneGlyph(const Machine& m) {
  std::map<State, unsigned> ids;
  std::vector<const State*> work;
  auto intern = [&](State state) {
    auto [it, added] = ids.try_emplace(std::move(state), ids.size());
    if (added) work.push_back(&it->first);
    return it->second;
  };
  auto empty = [&](unsigned node, bool marked) {
    return State{node, marked, std::vector<bool>(m.positions), std::vector<Calls>(m.histories)};
  };
  intern(empty(m.entry.front(), false));
  Rows rows;
  for (size_t i = 0; i < work.size(); ++i) {
    if (work.size() >= Machine::None) return {};
    const auto& s = *work[i];
    const auto& node = m.nodes[s.node];
    Row row;
    if (node.final) {
      const auto& final = m.finals[node.final];
      if (final.history != Machine::None) row.calls = s.histories[final.history];
      for (auto call : final.calls)
        if (call.lookup != ChainAction::Restart && s.positions[call.position]) row.calls.push_back(call.lookup);
    }
    for (const auto& e : node.edges) {
      auto step = [&](bool mark) {
        auto next = empty(e.node, s.marked || mark);
        for (auto op : m.programs[e.program]) switch (op.opcode) {
          case Machine::SetPosition: next.positions[op.target] = mark; break;
          case Machine::CopyPosition: next.positions[op.target] = s.positions[op.operand]; break;
          case Machine::CopyHistory: next.histories[op.target] = s.histories[op.operand]; break;
          case Machine::AppendHistory: if (mark) next.histories[op.target].push_back(op.operand); break;
          case Machine::EmptyHistory: next.histories[op.target].clear(); break;
          case Machine::ClearPosition: next.positions[op.target] = false; break;
        }
        return intern(std::move(next));
      };
      row.edges.push_back({e.classIndex, step(false), s.marked ? Machine::None : step(true)});
    }
    rows.push_back(std::move(row));
  }
  return rows;
}

// Compare every continuation, marking any one of its glyphs. On a winning
// source path calls are ordered by consuming position, so comparing the
// ordered lists at every possible mark also compares the full call sequence.
// With no reference state, check whether the suffix has any calls at all.
bool sameSuffix(const Rows& rows, unsigned left, unsigned right) {
  using Pair = std::pair<unsigned, unsigned>;
  std::vector<Pair> work{{left, right}};
  std::set<Pair> seen;
  while (!work.empty()) {
    auto pair = work.back();
    work.pop_back();
    if (!seen.insert(pair).second) continue;
    if (seen.size() >= Machine::None) return false;
    const auto& a = rows[pair.first];
    const Row* b = pair.second == Machine::None ? nullptr : &rows[pair.second];
    if (b) {
      if (a.calls != b->calls || a.edges.size() != b->edges.size()) return false;
    } else if (!a.calls.empty()) return false;
    for (size_t i = 0; i < a.edges.size(); ++i) {
      const auto& e = a.edges[i];
      if (b && e.cls != b->edges[i].cls) return false;
      work.emplace_back(e.plain, b ? b->edges[i].plain : Machine::None);
      if (e.marked != Machine::None)
        work.emplace_back(e.marked, b ? b->edges[i].marked : Machine::None);
    }
  }
  return true;
}

// Zero means that stopping here and every possible continuation select the
// same calls. Otherwise compute the maximum lookahead until that is known.
// A cycle of unresolved decisions, or a delay exceeding the draft's progress
// budget, leaves the value at -1.
std::vector<int> decisionDelay(const Rows& rows) {
  std::vector<std::vector<unsigned>> predecessors(rows.size());
  std::vector<unsigned> work;
  for (unsigned i = 0; i < rows.size(); ++i) for (auto e : rows[i].edges) {
    predecessors[e.plain].push_back(i);
    if (rows[i].calls != rows[e.plain].calls) work.push_back(i);
  }
  std::vector<int> delay(rows.size(), 0);
  while (!work.empty()) {
    unsigned i = work.back();
    work.pop_back();
    if (delay[i] < 0) continue;
    delay[i] = -1;
    work.insert(work.end(), predecessors[i].begin(), predecessors[i].end());
  }
  for (int d = 1; d <= 252; ++d) {
    bool changed = false;
    for (size_t i = 0; i < rows.size(); ++i)
      if (delay[i] < 0 && std::all_of(rows[i].edges.begin(), rows[i].edges.end(), [&](Edge e) {
            return delay[e.plain] >= 0 && delay[e.plain] < d;
          })) {
        delay[i] = d;
        changed = true;
      }
    if (!changed) break;
  }
  return delay;
}

// With implicit resume, dropping a prefix must preserve the furthest call.
// A nonempty suffix that is equivalent to a fresh match then has a target
// of its own. The empty suffix resumes immediately after the first glyph.
bool alwaysCallsFirst(const Rows& rows) {
  std::vector<unsigned> work;
  for (auto first : rows.front().edges) work.push_back(first.marked);
  std::vector<bool> seen(rows.size());
  while (!work.empty()) {
    unsigned i = work.back();
    work.pop_back();
    if (seen[i]) continue;
    seen[i] = true;
    if (rows[i].calls.empty()) return false;
    for (auto e : rows[i].edges) work.push_back(e.plain);
  }
  return true;
}
} // namespace

bool lowerPrefixRestarts(const Machine& m, const std::vector<TaggedRule>& rules, ComplexChainSubtable& out) {
  if (!m.histories || m.entry.size() != 1) return false;
  // Every consumed prefix must accept, including at the enabled-span boundary.
  for (const auto& node : m.nodes) for (auto e : node.edges)
    if (!m.nodes[e.node].final) return false;
  const bool finalCaret = std::ranges::all_of(rules, &TaggedRule::endsWithCaret);
  if (!finalCaret) for (const auto& rule : rules) for (const auto& pos : rule.positions) for (const auto& e : pos.edges)
    if (std::ranges::find(e.calls, ChainAction::Restart) != e.calls.end()) return false;

  const auto rows = projectOneGlyph(m);
  if (rows.empty() || (!finalCaret && !alwaysCallsFirst(rows))) return false;
  const auto delay = decisionDelay(rows);
  enum Mode { Split, Head, Tail };
  struct Key {
    unsigned state, depth;
    Mode mode;
    auto operator<=>(const Key&) const = default;
  };
  std::map<Key, unsigned> ids;
  std::vector<Key> work;
  auto intern = [&](Key key) {
    auto [it, added] = ids.try_emplace(key, ids.size() + 1); // Node zero is the entry.
    if (added) work.push_back(key);
    return it->second;
  };
  std::vector<ChainNode> nodes(1);
  unsigned maxLoop = 8;
  for (auto first : rows.front().edges) {
    if (!first.cls) return false;
    Mode mode = finalCaret ? Head : Split; // With only a first-glyph call, implicit resume is here.
    if (delay[first.marked] != 0 || !sameSuffix(rows, first.plain, Machine::None)) {
      if (delay[first.marked] < 0)
        throw std::runtime_error("format 1 cannot bound the lookahead for calls on the first glyph of class " +
                                 std::to_string(first.cls));
      if (!sameSuffix(rows, first.plain, 0))
        throw std::runtime_error("format 1 cannot prove a fresh start preserves the remaining calls and match boundaries after class " +
                                 std::to_string(first.cls));
      mode = Split;
      // A split advances by one, and inspects at most this many later
      // glyphs, plus a failed transition. Recovery cannot skip a start.
      maxLoop = std::max(maxLoop, unsigned(delay[first.marked]) + 3);
    }
    nodes[0].ClassNode.push_back({first.cls, intern({first.marked, 0, mode})});
  }
  for (size_t i = 0; i < work.size(); ++i) {
    if (work.size() + 1 > (UINT16_MAX - 12) / 4) return false; // ClassDef offset.
    const auto [s, depth, mode] = work[i];
    const auto& row = rows[s];
    ChainNode node;
    node.actionid = depth + 1;
    if (mode != Tail) for (unsigned lookup : row.calls)
      node.ChainAction.push_back({node.actionid, depth, lookup});
    node.ChainAction.push_back({node.actionid, depth, ChainAction::Restart});
    // A split selects one accepting depth and calls back to its first glyph.
    // A whole match uses one chain and moves only its caret through the tail.
    if (mode != Split || delay[s] != 0) for (auto e : row.edges) {
      Key next = mode == Split ? Key{e.plain, depth + 1, Split} : Key{e.plain, 0, Tail};
      node.ClassNode.push_back({e.cls, intern(next)});
    }
    nodes.push_back(std::move(node));
  }
  out.backupNode = {0};
  out.minBackup = 0;
  out.maxLoop = maxLoop;
  out.ChainNode = std::move(nodes);
  return true;
}
} // namespace feayy::complex_chain
