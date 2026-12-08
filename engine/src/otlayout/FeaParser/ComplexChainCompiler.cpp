// SPDX-License-Identifier: MIT
#include "feaast.h"
#include "ComplexChainGraph.h"
#include <bitset>
#include <optional>
#include <utility>

namespace feayy {
namespace {
using namespace complex_chain;

// Number disjoint classes by their membership in the source predicates.
// Different spellings of the same glyph set get the same predicate.
struct Alphabet {
  OtLayout& layout;
  std::map<std::vector<uint16_t>, unsigned> predicates;
  std::vector<ClassSet> classes;
  unsigned size = 0;

  unsigned predicate(RuleRegExpGlyphSet& expr) {
    const auto& codes = expr.getGlyphSet()->getCachedCodes(&layout);
    std::vector<uint16_t> sorted(codes.begin(), codes.end());
    std::sort(sorted.begin(), sorted.end());
    return predicates.try_emplace(std::move(sorted), predicates.size()).first->second;
  }
  void partition(ComplexChainSubtable& table) {
    std::map<uint16_t, std::vector<unsigned>> memberships;
    for (const auto& [glyphs, id] : predicates)
      for (auto glyph : glyphs) memberships[glyph].push_back(id);
    std::map<std::vector<unsigned>, unsigned> numbers;
    classes.resize(predicates.size());
    for (const auto& [glyph, membership] : memberships) {
      auto classIndex = numbers.try_emplace(membership, numbers.size() + 1).first->second;
      if (classIndex >= ClassNode::DefaultClass) throw std::runtime_error("too many nonzero glyph classes");
      table.ClassDef.emplace(glyph, classIndex);
      for (unsigned pred : membership) classes[pred].insert(classIndex);
    }
    size = numbers.size();
  }
};

struct Token {
  enum Kind { Glyph, Tag, Split, Jump } kind;
  int value;  // Branch offsets are relative to this instruction.
  auto operator<=>(const Token&) const = default;
};
using Sequence = std::vector<Token>;
using Alternatives = std::vector<Sequence>;

struct SourceRule {
  unsigned number, backup;
  Sequence program;
};

struct Frontend {
  Alphabet alphabet;
  ComplexChainSubtable& table;
  std::vector<SourceRule> rules;

  int lookup(RuleRegExpAction& tag) {
    if (tag.getType() == RuleRegExpActionType::STARTNEWMATCH) return ChainAction::Restart;
    if (tag.getType() != RuleRegExpActionType::LOOKUP) throw std::runtime_error("the draft has no named host action");
    auto& names = table.lookupNames;
    auto it = std::find(names.begin(), names.end(), tag.name());
    auto id = it - names.begin();
    if (id >= ChainAction::Restart) throw std::runtime_error("too many nested lookup names");
    if (it == names.end()) names.push_back(tag.name());
    return int(id);
  }

  // Thompson branches are local to the font compiler. A group loop goes
  // back to its first instruction, including any choices and nested loops.
  void emit(RuleRegExp& expr, Sequence& code) {
    if (auto* glyph = dynamic_cast<RuleRegExpGlyphSet*>(&expr))
      code.push_back({Token::Glyph, int(alphabet.predicate(*glyph))});
    else if (auto* tag = dynamic_cast<RuleRegExpAction*>(&expr))
      code.push_back({Token::Tag, lookup(*tag)});
    else if (auto* concat = dynamic_cast<RuleRegExpConcat*>(&expr)) {
      emit(concat->lhs(), code);
      emit(concat->rhs(), code);
    } else if (auto* either = dynamic_cast<RuleRegExpOr*>(&expr)) {
      int split = code.size();
      code.push_back({Token::Split, 0});
      emit(either->lhs(), code);
      int jump = code.size();
      code.push_back({Token::Jump, 0});
      code[split].value = int(code.size()) - split;
      emit(either->rhs(), code);
      code[jump].value = int(code.size()) - jump;
    } else if (auto* repeat = dynamic_cast<RuleRegExpRepeat*>(&expr)) {
      int start = code.size();
      auto kind = repeat->repetition();
      if (kind != RuleRegExpRepeatType::PLUS) code.push_back({Token::Split, 0});
      emit(repeat->innerExpr(), code);
      if (kind == RuleRegExpRepeatType::PLUS) code.push_back({Token::Split, start - int(code.size())});
      if (kind == RuleRegExpRepeatType::STAR) code.push_back({Token::Jump, start - int(code.size())});
      if (kind != RuleRegExpRepeatType::PLUS) code[start].value = int(code.size()) - start;
    } else throw std::runtime_error("unsupported expression in complex chain");
    if (code.size() > UINT16_MAX) throw std::runtime_error("complex expression exceeds 65535 instructions");
  }

  // Keep the existing source priorities and chain IDs for bounded alternatives.
  // Choices inside an unbounded group stay on the graph and can change on
  // every iteration without expanding any part of the loop.
  Alternatives expand(RuleRegExp& expr) {
    if (auto* repeat = dynamic_cast<RuleRegExpRepeat*>(&expr);
        repeat && repeat->repetition() == RuleRegExpRepeatType::OPT) {
      auto paths = expand(repeat->innerExpr());
      if (std::none_of(paths.begin(), paths.end(), [](const auto& s) { return s.empty(); })) paths.emplace_back();
      return paths;
    }
    if (auto* either = dynamic_cast<RuleRegExpOr*>(&expr)) {
      auto left = expand(either->lhs()), right = expand(either->rhs());
      std::set<Sequence> seen(left.begin(), left.end());
      for (auto& path : right) if (seen.insert(path).second) left.push_back(std::move(path));
      if (left.size() > 255) throw std::runtime_error("too many rule alternatives");
      return left;
    }
    if (auto* concat = dynamic_cast<RuleRegExpConcat*>(&expr)) {
      auto left = expand(concat->lhs()), right = expand(concat->rhs());
      Alternatives result;
      std::set<Sequence> seen;
      for (const auto& prefix : left) for (const auto& suffix : right) {
        auto path = prefix;
        path.insert(path.end(), suffix.begin(), suffix.end());
        if (left.size() > 1 && right.size() > 1 && !seen.insert(path).second) continue;
        result.push_back(std::move(path));
        if (result.size() > 255) throw std::runtime_error("too many rule alternatives");
      }
      return result;
    }
    Alternatives paths(1);
    emit(expr, paths.front());
    return paths;
  }

  void add(unsigned number, RuleRegExp* back, RuleRegExp& input) {
    auto prefixes = back ? expand(*back) : Alternatives(1);
    auto inputs = expand(input);
    if (rules.size() + prefixes.size() * inputs.size() > 255)
      throw std::runtime_error("this compiler needs one chain ID per alternative (maximum 255)");
    for (const auto& prefix : prefixes) {
      unsigned backup = 0;
      for (auto t : prefix) {
        if (t.kind == Token::Split || t.kind == Token::Jump)
          throw std::runtime_error("backtrack must have a finite maximum length");
        backup += t.kind == Token::Glyph;
      }
      if (backup > 255) throw std::runtime_error("backtrack exceeds 255 eligible glyphs");
      for (const auto& body : inputs) {
        Sequence code = prefix;
        code.insert(code.end(), body.begin(), body.end());
        rules.push_back({number, backup, std::move(code)});
      }
    }
  }
};

using Tags = std::vector<unsigned>;
using Edges = std::map<int, Tags>;

// Epsilon closure up to the next consuming positions, retaining the ordered
// lookup/caret list encountered on the way.
Edges successors(const Sequence& code, const Positions& index, int start) {
  std::vector<std::pair<int, Tags>> pending{{start, {}}};
  Edges seen, edges;
  while (!pending.empty()) {
    auto [pc, tags] = std::move(pending.back());
    pending.pop_back();
    auto [it, inserted] = seen.try_emplace(pc, tags);
    if (!inserted) {
      if (it->second != tags) throw std::runtime_error("ambiguous actions on an empty path in a repeated group");
      continue;
    }
    if (pc == int(code.size()) || code[pc].kind == Token::Glyph) {
      edges.emplace(index[pc], std::move(tags));
      continue;
    }
    const auto token = code[pc];
    if (token.kind == Token::Split) pending.emplace_back(pc + token.value, tags);
    if (token.kind == Token::Tag) tags.push_back(token.value);
    pending.emplace_back(token.kind == Token::Jump ? pc + token.value : pc + 1, std::move(tags));
  }
  return edges;
}

Pattern makePattern(const SourceRule& rule, const Alphabet& alphabet, unsigned actionid) {
  Pattern pattern{actionid, rule.backup};
  auto& graph = pattern.graph;
  auto code = rule.program;
  Tags final;
  while (!code.empty() && code.back().kind == Token::Tag) {
    final.push_back(code.back().value);
    code.pop_back();
  }
  Positions index(code.size() + 1), glyphs;
  for (size_t i = 0; i < code.size(); ++i) {
    index[i] = graph.end();
    if (code[i].kind == Token::Glyph) {
      glyphs.push_back(i);
      graph.positions.push_back({alphabet.classes[code[i].value], {}, {}});
    }
  }
  index.back() = graph.end();
  auto first = successors(code, index, 0);
  for (const auto& [p, tags] : first) {
    if (!tags.empty()) throw std::runtime_error("a lookup or caret needs a preceding glyph");
    graph.entry.push_back(p);
  }
  std::vector<Edges> remaining;
  for (int pc : glyphs) {
    auto edges = successors(code, index, pc + 1);
    auto& pos = graph.positions[index[pc]];
    for (const auto& [q, tags] : edges) pos.next.push_back(q);
    const auto& tags = edges.begin()->second;
    if (std::all_of(edges.begin(), edges.end(), [&](const auto& e) { return e.second == tags; })) {
      for (unsigned lookup : tags)
        pos.outputs.push_back({.chainid = actionid, .distance = 0, .lookup = lookup});
      for (auto& e : edges) e.second.clear();
    }
    remaining.push_back(std::move(edges));
  }

  // A tag on just the exit of a loop can be placed on the following glyph
  // at distance one if all paths entering that glyph carry the same tags.
  const auto pred = graph.predecessors();
  for (int q = 0; q <= graph.end(); ++q) {
    Tags tags;
    for (int p : pred[q]) if (p >= 0 && !remaining[p].at(q).empty()) { tags = remaining[p].at(q); break; }
    if (tags.empty()) continue;
    for (int p : pred[q])
      if (p < 0 || remaining[p].at(q) != tags)
        throw std::runtime_error("conditional lookup histories enter the same glyph through different edges");
    auto& output = q == graph.end() ? pattern.finalActions : graph.positions[q].outputs;
    std::vector<ChainAction> actions;
    for (unsigned lookup : tags)
      actions.push_back({.chainid = actionid, .distance = unsigned(q != graph.end()), .lookup = lookup});
    output.insert(output.begin(), actions.begin(), actions.end());
  }
  for (auto it = final.rbegin(); it != final.rend(); ++it)
    pattern.finalActions.push_back({.chainid = actionid, .distance = 0, .lookup = *it});
  const auto& bodyEntry = rule.backup ? graph.positions[rule.backup - 1].next : graph.entry;
  if (std::binary_search(bodyEntry.begin(), bodyEntry.end(), graph.end()))
    throw std::runtime_error("the input must consume a glyph on every alternative");
  return pattern;
}

bool overlap(const ClassSet& a, const ClassSet& b) {
  return std::any_of(a.begin(), a.end(), [&](unsigned c) { return b.contains(c); });
}

struct Site {
  int begin, observed;
  unsigned distance;
  std::vector<ChainAction> calls;
};

// One-in/one-out transitions fix glyph distances. A branch, join or entry
// splits the window. No source quantifier survives to this stage.
std::vector<Site> lookupSites(Graph& graph, const std::vector<Positions>& pred) {
  std::vector<Site> sites;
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
    Site site{first, window.back(), unsigned(window.size() - 1), {}};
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

struct Frame { ClassSet starts, body, ends; };

std::optional<Frame> replayFrame(const std::vector<Pattern>& source) {
  Frame frame;
  auto& [starts, body, ends] = frame;
  for (const auto& rule : source) {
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
  if (overlap(starts, body) || overlap(starts, ends) || overlap(body, ends))
    return {};
  return frame;
}

struct Lowering {
  unsigned nextChain;
  std::optional<Frame> frame;
  std::vector<Pattern> patterns, replays;
  Graph replayPrefix;

  unsigned newChain() {
    if (nextChain > 255) throw std::runtime_error("the restart encoding exceeds 255 chain IDs");
    return nextChain++;
  }

  // In a disjoint frame a restart can enter the site itself with one
  // glyph of backup. The new entry must recover every target in order.
  bool emitBackupReplay(Pattern& main, const Site& site) {
    if (!frame || site.distance > 255 ||
        std::any_of(site.calls.begin(), site.calls.end(), [&](ChainAction a) { return a.distance > site.distance; }))
      return false;
    auto prefix = prefixTo(main.graph, site.begin);
    if (!replays.empty() && !sameLanguage(prefix, replayPrefix)) return false;
    Pattern replay = main;
    replay.backup = 1;
    replay.graph.entry = {site.begin};
    if (!analyzeSite(replay.graph, site.observed).direct) return false;
    replayPrefix = std::move(prefix);
    replay.graph.positions[site.observed].outputs = site.calls;
    replays.push_back(std::move(replay));
    main.finalActions.clear();
    main.actionid = newChain();
    main.graph.positions[site.observed].outputs.push_back({main.actionid, site.distance, ChainAction::Restart});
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
        if (!history.latest || !history.atMostOne)
          throw std::runtime_error("the winning path can select an earlier lookup site; replaying the latest is unsafe");
        if (sites.size() != 1)
          throw std::runtime_error("repeated and separated lookup sites need independent histories");
        if (!emitBackupReplay(main, site)) {
          main.latestSite = site.observed;
          graph.positions[site.observed].outputs = site.calls;
        }
      }
    }
    patterns.push_back(std::move(main));
  }

  void finish() {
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
    if (node.ClassNode.size() != classCount + 1) continue;
    std::map<unsigned, unsigned> counts;
    for (const auto& transition : node.ClassNode) ++counts[transition.chainNode];
    auto best = std::max_element(counts.begin(), counts.end(),
                                 [](auto a, auto b) { return a.second < b.second; });
    if (best->second < 2) continue;
    std::erase_if(node.ClassNode, [&](const ClassNode& transition) { return transition.chainNode == best->first; });
    node.ClassNode.push_back({ClassNode::DefaultClass, best->first});
  }
}
}  // namespace

void Pass::compileComplexChain(OtLayout& layout, ComplexChainSubtable& table) const {
  Frontend source{{layout}, table, {}};
  unsigned number = 0;
  try {
    for (const auto& rule : rules) {
      ++number;
      if (rule.rhs || !rule.ctx) throw std::runtime_error("use [backtrack $] input in a complex rule");
      source.add(number, rule.lhs.get(), *rule.ctx);
    }
    source.alphabet.partition(table);
    std::vector<Pattern> rules;
    for (const auto& rule : source.rules) {
      number = rule.number;
      rules.push_back(makePattern(rule, source.alphabet, rules.size() + 1));
    }
    Lowering lowering{unsigned(rules.size()) + 1, replayFrame(rules)};
    for (size_t i = 0; i < rules.size(); ++i) {
      number = source.rules[i].number;
      lowering.lower(rules[i]);
    }
    number = 0;  // Determinization and field limits apply to the whole subtable.
    lowering.finish();
    determinize(lowering.patterns, source.alphabet.size, lowering.nextChain, table);
    minimize(table);
    useDefaultTransitions(table, source.alphabet.size);
  } catch (const std::runtime_error& error) {
    auto context = number ? ", complex rule " + std::to_string(number) : ", complex subtable";
    throw std::runtime_error(table.name + context + ": " + error.what());
  }
}
}  // namespace feayy
