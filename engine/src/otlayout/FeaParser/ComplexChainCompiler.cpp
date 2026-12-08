// SPDX-License-Identifier: MIT
#include "feaast.h"
#include "ComplexChainSubtable.h"
#include <bitset>
#include <tuple>

namespace feayy {
namespace {
using Table = ComplexChainSubtable;
using Action = Table::Action;
using ClassSet = std::set<unsigned>;
constexpr unsigned Restart = Table::Restart;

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
  void partition(Table& table) {
    std::map<uint16_t, std::vector<unsigned>> memberships;
    for (const auto& [glyphs, id] : predicates)
      for (auto glyph : glyphs) memberships[glyph].push_back(id);
    std::map<std::vector<unsigned>, unsigned> numbers;
    classes.resize(predicates.size());
    for (const auto& [glyph, membership] : memberships) {
      auto cls = numbers.try_emplace(membership, numbers.size() + 1).first->second;
      if (cls >= Restart) throw std::runtime_error("too many nonzero glyph classes");
      table.glyphClasses.emplace(glyph, cls);
      for (unsigned pred : membership) classes[pred].insert(cls);
    }
    size = numbers.size();
  }
};

struct Token {
  enum Kind { Glyph, Star, Tag } kind;
  unsigned value;
  auto operator<=>(const Token&) const = default;
};
using Sequence = std::vector<Token>;
using Alternatives = std::vector<Sequence>;

struct Atom {
  unsigned predicate;
  bool star;
  std::vector<unsigned> tags;
};
struct Rule {
  unsigned number, backup;
  std::vector<Atom> atoms;
};

struct Frontend {
  Alphabet alphabet;
  Table& table;
  std::vector<Rule> rules;

  Alternatives expand(RuleRegExp& expr) {
    if (auto* glyph = dynamic_cast<RuleRegExpGlyphSet*>(&expr))
      return {{{Token::Glyph, alphabet.predicate(*glyph)}}};
    if (auto* tag = dynamic_cast<RuleRegExpAction*>(&expr)) {
      unsigned id = Restart;
      if (tag->getType() == RuleRegExpActionType::ACTION)
        throw std::runtime_error("the draft has no named host action");
      if (tag->getType() == RuleRegExpActionType::LOOKUP) {
        auto& names = table.lookupNames;
        auto it = std::find(names.begin(), names.end(), tag->name());
        id = it - names.begin();
        if (id >= Restart) throw std::runtime_error("too many nested lookup names");
        if (it == names.end()) names.push_back(tag->name());
      }
      return {{{Token::Tag, id}}};
    }
    if (auto* repeat = dynamic_cast<RuleRegExpRepeat*>(&expr)) {
      auto paths = expand(repeat->innerExpr());
      if (repeat->repetition() == RuleRegExpRepeatType::OPT) {
        if (std::none_of(paths.begin(), paths.end(), [](const auto& path) { return path.empty(); }))
          paths.emplace_back();
        return paths;
      }
      if (paths.size() != 1 || paths.front().size() != 1 || paths.front().front().kind != Token::Glyph)
        throw std::runtime_error("unbounded repetition requires a single glyph set");
      auto token = paths.front().front();
      if (repeat->repetition() == RuleRegExpRepeatType::STAR) paths.front().clear();
      paths.front().push_back({Token::Star, token.value});
      return paths;
    }
    if (auto* either = dynamic_cast<RuleRegExpOr*>(&expr)) {
      auto left = expand(either->lhs()), right = expand(either->rhs());
      std::set<Sequence> seen(left.begin(), left.end());
      for (auto& path : right)
        if (seen.insert(path).second) left.push_back(std::move(path));
      if (left.size() > 255) throw std::runtime_error("too many rule alternatives");
      return left;
    }
    auto* concat = dynamic_cast<RuleRegExpConcat*>(&expr);
    if (!concat) throw std::runtime_error("unsupported expression in complex chain");
    auto left = expand(concat->lhs()), right = expand(concat->rhs());
    Alternatives result;
    const bool canDuplicate = left.size() > 1 && right.size() > 1;
    std::set<Sequence> seen;
    for (const auto& prefix : left)
      for (const auto& suffix : right) {
        auto path = prefix;
        path.insert(path.end(), suffix.begin(), suffix.end());
        if (canDuplicate && !seen.insert(path).second) continue;
        result.push_back(std::move(path));
        if (result.size() > 255) throw std::runtime_error("too many rule alternatives");
      }
    return result;
  }

  void add(unsigned number, RuleRegExp* back, RuleRegExp& input) {
    auto prefixes = back ? expand(*back) : Alternatives(1);
    auto inputs = expand(input);
    if (rules.size() + prefixes.size() * inputs.size() > 255)
      throw std::runtime_error("this compiler needs one chain ID per alternative (maximum 255)");
    for (const auto& prefix : prefixes)
      for (const auto& body : inputs) {
        Rule rule{number, 0, {}};
        for (const Sequence* part : {&prefix, &body}) {
          for (auto token : *part) {
            if (token.kind == Token::Star && part == &prefix)
              throw std::runtime_error("backtrack must have a finite maximum length");
            if (token.kind != Token::Tag)
              rule.atoms.push_back({token.value, token.kind == Token::Star, {}});
            else {
              if (rule.atoms.empty() || rule.atoms.back().star)
                throw std::runtime_error("put the lookup or caret after a fixed glyph position");
              rule.atoms.back().tags.push_back(token.value);
            }
          }
          if (part == &prefix) rule.backup = rule.atoms.size();
        }
        if (rule.backup > 255) throw std::runtime_error("backtrack exceeds 255 eligible glyphs");
        if (rule.backup == rule.atoms.size() ||
            std::all_of(rule.atoms.begin() + rule.backup, rule.atoms.end(), [](const Atom& a) { return a.star; }))
          throw std::runtime_error("the input must consume a glyph on every alternative");
        rules.push_back(std::move(rule));
      }
  }
};

// An instruction consumes one glyph of its predicate. A starred instruction
// also has a forward epsilon edge. Outputs belong to the glyph just consumed.
struct Instruction {
  ClassSet classes;
  bool star = false;
  std::vector<Action> outputs;
};
struct Pattern {
  unsigned chain, backup;
  std::vector<Instruction> code;
  std::vector<Action> finalActions;
};

bool overlap(const ClassSet& a, const ClassSet& b) {
  return std::any_of(a.begin(), a.end(), [&](unsigned c) { return b.contains(c); });
}

// A* A lookup L A. On a third A, restart after the first and slide by
// one glyph. Only the last two-glyph attempt executes its nested calls.
bool compilePenultimate(const Frontend& source, Table& table) {
  if (source.rules.size() != 1) return false;
  const auto& rule = source.rules.front();
  const auto& a = rule.atoms;
  if (rule.backup || a.size() != 3 || !a[0].star || a[1].star || a[2].star ||
      a[0].predicate != a[1].predicate || a[0].predicate != a[2].predicate ||
      a[1].tags.empty() || std::count(a[1].tags.begin(), a[1].tags.end(), Restart) ||
      (!a[2].tags.empty() && a[2].tags != std::vector<unsigned>{Restart}))
    return false;
  table.entries = {0};
  table.nodes.resize(4);
  for (unsigned i = 0; i < 3; ++i)
    for (auto cls : source.alphabet.classes[a[0].predicate]) table.nodes[i].transitions[cls] = i + 1;
  table.nodes[2].accept = 1;
  for (auto tag : a[1].tags) table.nodes[2].actions.push_back({1, 1, tag});
  if (!a[2].tags.empty()) table.nodes[2].actions.push_back({1, 0, Restart});
  table.nodes[3].accept = 2;
  table.nodes[3].actions = {{2, 2, Restart}};
  return true;
}

struct Lowering {
  const Frontend& source;
  unsigned nextChain;
  std::vector<Pattern> patterns, replays;
  ClassSet initials, medials, finals;

  unsigned newChain() {
    if (nextChain > 255) throw std::runtime_error("the restart encoding exceeds 255 chain IDs");
    return nextChain++;
  }
  const ClassSet& classes(const Atom& atom) const { return source.alphabet.classes[atom.predicate]; }

  void collectWordClasses() {
    for (const auto& rule : source.rules) {
      for (size_t i = 0; i < rule.atoms.size(); ++i) {
        auto& set = i == 0 ? initials : i + 1 == rule.atoms.size() ? finals : medials;
        const auto& cls = classes(rule.atoms[i]);
        set.insert(cls.begin(), cls.end());
      }
    }
  }

  void lower(const Rule& rule, unsigned id) {
    const auto& atoms = rule.atoms;
    const size_t end = atoms.size() - 1;
    Pattern main{id, rule.backup, {}, {}};
    std::vector<size_t> stars;
    size_t first = atoms.size(), last = 0;
    for (size_t i = 0; i <= end; ++i) {
      main.code.push_back({classes(atoms[i]), atoms[i].star, {}});
      if (atoms[i].star) stars.push_back(i);
      for (auto tag : atoms[i].tags) {
        if (!stars.empty() && tag == Restart && i == end) continue;
        first = std::min(first, i);
        last = i;
      }
    }

    auto actions = [&](size_t from, size_t through, size_t observed, bool omitFinalReset) {
      std::vector<Action> out;
      for (size_t i = from; i <= through; ++i)
        for (auto tag : atoms[i].tags) {
          if (omitFinalReset && i == end && tag == Restart) continue;
          if (observed - i > 255) throw std::runtime_error("action distance exceeds 255 eligible glyphs");
          out.push_back({id, unsigned(observed - i), tag});
        }
      return out;
    };
    if (stars.empty()) {
      main.finalActions = actions(0, end, end, false);
      patterns.push_back(std::move(main));
      return;
    }
    // A disjoint terminator makes an accepting position unique even with a
    // variable-length prefix. This is what permits queuing calls at acceptance.
    if (atoms.back().star ||
        std::any_of(atoms.begin(), atoms.end() - 1, [&](const Atom& a) { return overlap(classes(a), classes(atoms.back())); }))
      throw std::runtime_error("unbounded input requires a distinct final glyph set");
    const bool reset = std::find(atoms.back().tags.begin(), atoms.back().tags.end(), Restart) != atoms.back().tags.end();
    if (first == atoms.size() || first > stars.back())
      main.finalActions = actions(first, end, end, true);
    else if (last < stars.front())
      main.code[last].outputs = actions(first, last, last, true);
    else {
      // I M* site M* F: queue the last site's restart. After the winning
      // rule is known, a second match reads that site's actual glyphs again.
      if (rule.backup || !reset || stars.size() != 2 || stars[0] != 1 || stars[1] + 1 != end ||
          first < 2 || last >= stars[1] || stars[1] - 2 < 2 ||
          classes(atoms.front()) != initials || classes(atoms.back()) != finals ||
          classes(atoms[1]) != medials || classes(atoms[stars[1]]) != medials)
        throw std::runtime_error("no draft restart encoding for these actions between repetitions");
      const size_t siteEnd = stars[1] - 1;
      if (siteEnd - 2 > 255) throw std::runtime_error("restart distance exceeds 255");
      Pattern replay{id, 1, {main.code.begin() + 2, main.code.end()}, {{id, 0, Restart}}};
      replay.code[siteEnd - 2].outputs = actions(first, last, siteEnd, true);
      replays.push_back(std::move(replay));
      main.chain = newChain();
      main.code[siteEnd].outputs.push_back({main.chain, unsigned(siteEnd - 2), Restart});
    }
    if (reset && main.chain == id) main.finalActions.push_back({id, 0, Restart});
    patterns.push_back(std::move(main));
  }

  void finish() {
    if (replays.empty()) return;
    if (overlap(initials, medials) || overlap(initials, finals) || overlap(medials, finals))
      throw std::runtime_error("the replay encoding requires disjoint initial, medial and final classes");
    for (const auto& rule : source.rules)
      if (rule.backup || rule.atoms.front().star || rule.atoms.back().tags.empty() ||
          rule.atoms.back().tags.back() != Restart)
        throw std::runtime_error("rules sharing a replay pass must start at an initial and end with a caret");
    patterns.insert(patterns.end(), replays.begin(), replays.end());
    // A normal attempt on stray medials consumes that fragment. Only a
    // confirmed restart can begin in the middle of a pair in the same word.
    const unsigned skip = newChain();
    Instruction first{medials, false, {{skip, 0, Restart}}};
    Instruction rest{medials, true, {{skip, 0, Restart}}};
    patterns.push_back({skip, 0, {first, rest}, {}});
    patterns.push_back({skip, 0, {first, rest, {finals, false, {{skip, 0, Restart}}}}, {}});
  }
};

using Cursor = std::pair<unsigned, int>;  // Negative positions pad shorter backtracks.
struct State {
  std::vector<Cursor> active;
  unsigned accept = 0;
  std::vector<Action> outputs;
  auto operator<=>(const State&) const = default;
};

void addCursor(const std::vector<Pattern>& patterns, State& state, unsigned p, int pos) {
  const auto& code = patterns[p].code;
  state.active.emplace_back(p, pos);
  while (pos >= 0 && size_t(pos) < code.size() && code[pos].star)
    state.active.emplace_back(p, ++pos);
}

void determinize(const std::vector<Pattern>& patterns, unsigned classes, Table& table) {
  std::map<State, unsigned> ids;
  std::vector<const State*> work;
  auto intern = [&](State state) {
    auto& active = state.active;
    std::sort(active.begin(), active.end());
    active.erase(std::unique(active.begin(), active.end()), active.end());
    // Source order breaks ties at a given length. The reader remembers the
    // last acceptance when a longer alternative is still viable.
    for (auto [p, pos] : active)
      if (pos == int(patterns[p].code.size())) {
        state.accept = patterns[p].chain;
        const auto& actions = patterns[p].finalActions;
        state.outputs.insert(state.outputs.end(), actions.begin(), actions.end());
        break;
      }
    auto [it, inserted] = ids.try_emplace(std::move(state), ids.size());
    if (inserted) {
      if (ids.size() > UINT16_MAX) throw std::runtime_error("complex chain exceeds 65535 states before minimization");
      work.push_back(&it->first);
    }
    return it->second;
  };
  unsigned maxBackup = 0;
  for (const auto& pattern : patterns) maxBackup = std::max(maxBackup, pattern.backup);
  // Insufficient history selects a nonaccepting entry. Even if the first
  // glyph belongs to a backtrack class, later starts must still get a trial.
  for (unsigned b = 0; b <= maxBackup; ++b) {
    State start;
    for (unsigned p = 0; p < patterns.size(); ++p)
      if (patterns[p].backup <= b) addCursor(patterns, start, p, int(patterns[p].backup) - int(b));
    table.entries.push_back(intern(std::move(start)));
  }
  for (size_t i = 0; i < work.size(); ++i) {
    const State& state = *work[i];
    Table::Node node{state.accept, state.outputs, {}};
    for (unsigned cls = 0; cls <= classes; ++cls) {
      State next;
      for (auto [p, pos] : state.active) {
        const auto& code = patterns[p].code;
        if (pos < 0) addCursor(patterns, next, p, pos + 1);
        else if (size_t(pos) < code.size() && code[pos].classes.contains(cls)) {
          const auto& inst = code[pos];
          addCursor(patterns, next, p, pos + !inst.star);
          next.outputs.insert(next.outputs.end(), inst.outputs.begin(), inst.outputs.end());
        }
      }
      if (!next.active.empty()) node.transitions[cls] = intern(std::move(next));
    }
    table.nodes.push_back(std::move(node));
  }
}

void minimize(Table& table) {
  auto& nodes = table.nodes;
  std::vector<std::bitset<256>> reachable(nodes.size());
  for (size_t i = 0; i < nodes.size(); ++i) reachable[i].set(nodes[i].accept);
  bool changed;
  do {
    changed = false;
    for (size_t i = nodes.size(); i--;) {
      auto previous = reachable[i];
      for (auto [cls, dest] : nodes[i].transitions) reachable[i] |= reachable[dest];
      changed |= previous != reachable[i];
    }
  } while (changed);
  for (size_t i = 0; i < nodes.size(); ++i)
    std::erase_if(nodes[i].actions, [&](Action a) { return !reachable[i][a.chain]; });

  using Signature = std::tuple<unsigned, std::vector<Action>, std::map<unsigned, unsigned>>;
  std::vector<unsigned> groups(nodes.size());
  std::vector<Table::Node> compact;
  for (;;) {
    std::map<Signature, unsigned> ids;
    std::vector<unsigned> next;
    compact.clear();
    for (auto node : nodes) {
      for (auto& [cls, dest] : node.transitions) dest = groups[dest];
      auto [it, inserted] = ids.try_emplace({node.accept, node.actions, node.transitions}, ids.size());
      next.push_back(it->second);
      if (inserted) compact.push_back(std::move(node));
    }
    if (groups == next) break;
    groups = std::move(next);
  }
  for (auto& entry : table.entries) entry = groups[entry];
  nodes = std::move(compact);
}

void useDefaultTransitions(Table& table, unsigned classCount) {
  // Class 0 and the numbered classes exhaust the ClassDef. For a complete
  // row, the most frequent destination can be encoded as the draft fallback.
  for (auto& node : table.nodes) {
    auto& edges = node.transitions;
    if (edges.size() != classCount + 1) continue;
    std::map<unsigned, unsigned> counts;
    for (auto [cls, to] : edges) ++counts[to];
    auto best = std::max_element(counts.begin(), counts.end(),
                                 [](auto a, auto b) { return a.second < b.second; });
    if (best->second < 2) continue;
    std::erase_if(edges, [&](auto edge) { return edge.second == best->first; });
    edges.emplace(0xffff, best->first);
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
    if (compilePenultimate(source, table)) return;
    Lowering lowering{source, unsigned(source.rules.size()) + 1};
    lowering.collectWordClasses();
    for (unsigned i = 0; i < source.rules.size(); ++i) {
      number = source.rules[i].number;
      lowering.lower(source.rules[i], i + 1);
    }
    lowering.finish();
    determinize(lowering.patterns, source.alphabet.size, table);
    minimize(table);
    useDefaultTransitions(table, source.alphabet.size);
  } catch (const std::runtime_error& error) {
    throw std::runtime_error(table.name + ", complex rule " + std::to_string(number) + ": " + error.what());
  }
}
}  // namespace feayy
