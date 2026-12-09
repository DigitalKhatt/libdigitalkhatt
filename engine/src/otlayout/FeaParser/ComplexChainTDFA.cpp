// SPDX-License-Identifier: MIT
#include "ComplexChainTDFA.h"
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <tuple>

namespace feayy::complex_chain {
namespace {
// A rule needs an unbounded log only when a cycle can invoke a lookup.
// A bounded output list keeps one scalar position per distinct origin.
bool needsHistory(const TaggedRule& rule) {
  for (int p = 0; p < rule.end(); ++p) for (const auto& edge : rule.positions[p].edges) {
    if (edge.next == rule.end() ||
        std::none_of(edge.calls.begin(), edge.calls.end(), [](unsigned call) { return call != ChainAction::Restart; }))
      continue;
    Positions work{edge.next};
    std::vector<bool> seen(rule.end());
    while (!work.empty()) {
      int q = work.back();
      work.pop_back();
      if (q == p) return true;
      if (q == rule.end() || seen[q]) continue;
      seen[q] = true;
      for (const auto& next : rule.positions[q].edges) work.push_back(next.next);
    }
  }
  return false;
}

template <typename T> struct Pool {
  std::map<T, unsigned> ids;
  std::vector<const T*> values;
  unsigned intern(T value) {
    auto [it, added] = ids.try_emplace(std::move(value), unsigned(ids.size()));
    if (added) {
      if (ids.size() > UINT16_MAX) throw std::runtime_error("register table exceeds 65535 entries");
      values.push_back(&it->first);
    }
    return it->second;
  }
  void appendTo(std::vector<T>& out) const {
    for (const T* value : values) out.push_back(*value);
  }
};
using PositionId = std::pair<unsigned, int>; // Negative positions consume padding before a shorter backtrack.
using Config = std::map<PositionId, Machine::Final>;
struct Transfer {
  Machine::Final value;
  std::vector<unsigned> append;

  void record(const std::vector<unsigned>& actions, bool useHistory) {
    for (unsigned action : actions) {
      if (action == ChainAction::Restart) {
        // Only the winning path's last caret controls the next attempt.
        std::erase_if(value.calls, [](const Machine::Call& call) { return call.lookup == ChainAction::Restart; });
      } else if (useHistory) {
        append.push_back(action);
        continue;
      }
      value.calls.push_back({action, Machine::None});
    }
  }
};
using Transfers = std::map<PositionId, Transfer>;
constexpr unsigned Pending = UINT_MAX; // Delayed capture, materialized at the next glyph.

// Two positions with the same residual language accept on exactly the same
// future endpoints. A lower-priority rule at such a position can never win.
// Keep all paths within a rule: their predecessor order determines its tags.
using Languages = std::vector<std::vector<unsigned>>;
Languages residualLanguages(const std::vector<TaggedRule>& rules) {
  if (rules.size() < 2) return {};
  Languages groups;
  for (const auto& rule : rules) groups.emplace_back(rule.end(), 0);
  for (;;) {
    std::map<std::pair<ClassSet, ClassSet>, unsigned> ids;
    auto next = groups;
    for (size_t r = 0; r < rules.size(); ++r) {
      const auto& rule = rules[r];
      for (int p = 0; p < rule.end(); ++p) {
        ClassSet follows;
        for (const auto& e : rule.positions[p].edges)
          follows.insert(e.next == rule.end() ? UINT_MAX : groups[r][e.next]);
        next[r][p] = ids.try_emplace(std::make_pair(rule.positions[p].classes, std::move(follows)), ids.size()).first->second;
      }
    }
    if (next == groups) return groups;
    groups = std::move(next);
  }
}

void pruneLowerPriority(Transfers& moves, const Languages& languages) {
  if (languages.empty()) return;
  std::map<unsigned, unsigned> firstRule;
  std::erase_if(moves, [&](const auto& item) {
    auto [r, p] = item.first;
    if (p < 0) return false;
    unsigned lang = unsigned(p) == languages[r].size() ? UINT_MAX : languages[r][p];
    return firstRule.try_emplace(lang, r).first->second < r;
  });
}

// Destinations read the old register bank in parallel. Assign canonical local
// slot numbers before interning the next state; equal origins share a slot.
Machine::Program allocate(Transfers& moves, Config& next, Machine& machine, bool coalesce) {
  std::map<unsigned, unsigned> positions;
  std::map<std::pair<unsigned, std::vector<unsigned>>, unsigned> histories;
  Machine::Program program;
  unsigned slotCount = 0;
  for (auto& [id, move] : moves) {
    auto& value = move.value;
    for (auto& call : value.calls) {
      unsigned src = call.position;
      if (src == Pending) continue;
      unsigned dst = slotCount;
      if (coalesce) dst = positions.try_emplace(src, dst).first->second;
      call.position = dst;
      if (dst == slotCount) {
        ++slotCount;
        program.push_back({src == Machine::None ? Machine::SetPosition : Machine::CopyPosition,
                           dst, src == Machine::None ? 0 : src});
      }
    }
    if (value.history != Machine::None || !move.append.empty()) {
      unsigned src = value.history;
      auto [it, added] = histories.try_emplace(std::make_pair(src, move.append), histories.size());
      value.history = it->second;
      if (added) {
        program.push_back({src == Machine::None ? Machine::EmptyHistory : Machine::CopyHistory,
                           value.history, src == Machine::None ? 0 : src});
        for (unsigned action : move.append) program.push_back({Machine::AppendHistory, value.history, action});
      }
    }
    next.emplace(id, std::move(value));
  }
  machine.positions = std::max(machine.positions, slotCount);
  machine.histories = std::max(machine.histories, unsigned(histories.size()));
  if (std::max(machine.positions, machine.histories) > UINT16_MAX)
    throw std::runtime_error("too many live TDFA registers");
  return program;
}
}

Machine compileRegisters(const std::vector<TaggedRule>& rules, unsigned classes, std::optional<Capture> capture) {
  Machine machine;
  Pool<Config> states;
  Pool<Machine::Program> programs;
  Pool<Machine::Final> finals;
  programs.intern({});
  // Entry zero in the final array is reserved for a non-final state.
  machine.finals.emplace_back();
  const auto languages = residualLanguages(rules);
  std::vector<bool> history;
  unsigned maxBackup = 0;
  for (const auto& rule : rules) {
    maxBackup = std::max(maxBackup, rule.backup);
    history.push_back(!capture && needsHistory(rule));
  }
  for (unsigned backup = 0; backup <= maxBackup; ++backup) {
    Config entry;
    for (unsigned i = 0; i < rules.size(); ++i) {
      const auto& rule = rules[i];
      if (rule.backup == backup) for (int p : rule.entry) entry[{i,p}] = {};
      if (rule.backup < backup) entry[{i,int(rule.backup)-int(backup)}] = {};
    }
    machine.entry.push_back(states.intern(std::move(entry)));
  }
  for (size_t i = 0; i < states.values.size(); ++i) {
    const auto& state = *states.values[i];
    Machine::Node node;
    for (const auto& [id, value] : state) if (id.second == rules[id.first].end()) {
      node.final = 1 + finals.intern(value);
      if (node.final >= UINT16_MAX) throw std::runtime_error("too many distinct TDFA finals");
      break; // First source rule at the longest accepting endpoint.
    }
    for (unsigned cls = 0; cls <= classes; ++cls) {
      Transfers moves;
      for (const auto& [id, value] : state) {
        auto [r, p] = id;
        const auto& rule = rules[r];
        if (p < 0) {
          if (p == -1) for (int q : rule.entry) moves.try_emplace({r,q});
          else moves.try_emplace({r,p+1});
          continue;
        }
        if (p == rule.end() || !rule.positions[p].classes.contains(cls)) continue;
        for (const auto& e : rule.positions[p].edges) {
          auto [it, first] = moves.try_emplace({r,e.next});
          if (!first) continue; // VMF chooses the lowest source predecessor on a merge.
          auto& move = it->second;
          move.value = value;
          if (capture) {
            if (p == capture->position)
              move.value.calls = {{0, capture->delayed ? Pending : Machine::None}};
            else if (!move.value.calls.empty() && move.value.calls.front().position == Pending)
              move.value.calls.front().position = Machine::None;
          } else move.record(e.calls, history[r]);
        }
      }
      if (moves.empty()) continue;
      pruneLowerPriority(moves, languages);
      Config next;
      auto program = programs.intern(allocate(moves, next, machine, capture && capture->coalesce));
      node.edges.push_back({cls, states.intern(std::move(next)), program});
    }
    machine.nodes.push_back(std::move(node));
  }
  finals.appendTo(machine.finals);
  programs.appendTo(machine.programs);
  return machine;
}

// Each transition starts with a zeroed destination bank. Two scalar slots
// can share storage if their writes agree on every incoming program.
void coalescePositions(Machine& machine) {
  if (machine.positions < 2) return;
  std::vector<unsigned> copySourceWidth(machine.programs.size());
  for (size_t p = 0; p < machine.programs.size(); ++p)
    for (const auto& op : machine.programs[p])
      if (op.opcode == Machine::CopyPosition)
        copySourceWidth[p] = std::max(copySourceWidth[p], op.operand + 1);

  std::vector<std::set<unsigned>> incoming(machine.nodes.size());
  for (const auto& node : machine.nodes)
    for (const auto& edge : node.edges) incoming[edge.node].insert(edge.program);

  struct Slot { unsigned index; bool representative; };
  std::vector<std::vector<Slot>> slots(machine.nodes.size());
  Machine compact;
  bool shared = false;
  for (size_t i = 0; i < incoming.size(); ++i) {
    // An unwritten slot can still be read by a final or copied by an edge.
    const auto& node = machine.nodes[i];
    unsigned readWidth = 0;
    for (const auto& call : machine.finals[node.final].calls)
      readWidth = std::max(readWidth, call.position + 1);
    for (const auto& edge : node.edges)
      readWidth = std::max(readWidth, copySourceWidth[edge.program]);
    using Source = std::tuple<unsigned, Machine::Opcode, unsigned>;
    std::vector<std::vector<Source>> sources(readWidth);
    for (unsigned program : incoming[i]) {
      for (const auto& op : machine.programs[program]) {
        if (op.opcode > Machine::ClearPosition) continue;
        if (op.target >= sources.size()) sources.resize(op.target + 1);
        sources[op.target].emplace_back(program, op.opcode, op.operand);
      }
    }
    std::map<std::vector<Source>, unsigned> ids;
    for (auto& source : sources) {
      auto [it, first] = ids.try_emplace(std::move(source), ids.size());
      slots[i].push_back({it->second, first});
    }
    shared |= ids.size() < sources.size();
    compact.positions = std::max(compact.positions, unsigned(ids.size()));
  }
  if (!shared) return;

  compact.nodes = machine.nodes;
  compact.finals.emplace_back(); // Final zero means non-accepting, even for a rule with no calls.
  Pool<Machine::Final> finals;
  Pool<Machine::Program> programs;
  programs.intern({});
  for (size_t i = 0; i < compact.nodes.size(); ++i) {
    auto& node = compact.nodes[i];
    if (node.final) {
      auto final = machine.finals[node.final];
      for (auto& call : final.calls) call.position = slots[i][call.position].index;
      node.final = 1 + finals.intern(std::move(final));
      if (node.final >= UINT16_MAX) return;
    }
    for (auto& edge : node.edges) {
      Machine::Program program;
      for (auto op : machine.programs[edge.program]) {
        if (op.opcode <= Machine::ClearPosition) {
          const auto slot = slots[edge.node][op.target];
          if (!slot.representative) continue;
          op.target = slot.index;
          if (op.opcode == Machine::CopyPosition) op.operand = slots[i][op.operand].index;
        }
        program.push_back(op);
      }
      if (programs.values.size() == UINT16_MAX && !programs.ids.contains(program)) return;
      edge.program = programs.intern(std::move(program));
    }
  }
  finals.appendTo(compact.finals);
  programs.appendTo(compact.programs);
  // Remapping a program or final shared by two states can create two versions.
  // Only these two directories and their payloads can change serialized size.
  auto bytes = [](const Machine& m) {
    uint64_t n = 0;
    for (const auto& p : m.programs) n += 6ull * (1 + p.size());
    for (const auto& f : m.finals) n += 8 + 4ull * f.calls.size();
    return n;
  };
  if (bytes(compact) > bytes(machine)) return;
  compact.histories = machine.histories;
  compact.entry = std::move(machine.entry);
  machine = std::move(compact);
}
} // namespace feayy::complex_chain
