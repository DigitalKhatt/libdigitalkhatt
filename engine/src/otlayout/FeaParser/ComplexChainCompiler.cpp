// SPDX-License-Identifier: MIT
#include "feaast.h"
#include "ComplexChainTDFA.h"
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
    if (tag.getType() != RuleRegExpActionType::LOOKUP) throw std::runtime_error("a complex lookup cannot invoke a named host action");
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

  // Expand only explicit backtrack alternatives to select their backup entries.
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
      if (left.size() > UINT16_MAX) throw std::runtime_error("too many backtrack alternatives");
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
        if (result.size() > UINT16_MAX) throw std::runtime_error("too many backtrack alternatives");
      }
      return result;
    }
    Alternatives paths(1);
    emit(expr, paths.front());
    return paths;
  }

  void add(unsigned number, RuleRegExp* back, RuleRegExp& input) {
    auto prefixes = back ? expand(*back) : Alternatives(1);
    Sequence body;
    emit(input, body);
    for (const auto& prefix : prefixes) {
      unsigned backup = 0;
      for (auto t : prefix) {
        if (t.kind == Token::Split || t.kind == Token::Jump)
          throw std::runtime_error("backtrack must have a finite maximum length");
        backup += t.kind == Token::Glyph;
      }
      if (backup > UINT16_MAX) throw std::runtime_error("backtrack exceeds 65535 eligible glyphs");
      Sequence code = prefix;
      code.insert(code.end(), body.begin(), body.end());
      rules.push_back({number, backup, std::move(code)});
    }
  }
};

using Tags = std::vector<unsigned>;
using Edges = std::map<int, Tags>;

// Epsilon closure up to the next consuming positions, retaining the ordered
// lookup/caret list encountered on the way.
Edges successors(const Sequence& code, const Positions& index, int start) {
  struct Visit { int pc; Tags tags; bool leave = false; };
  std::vector<Visit> pending{{start, {}}};
  std::map<int, size_t> active;
  std::set<int> done;
  Edges edges;
  while (!pending.empty()) {
    auto [pc, tags, leave] = std::move(pending.back());
    pending.pop_back();
    if (leave) { active.erase(pc); done.insert(pc); continue; }
    if (auto here = active.find(pc); here != active.end()) {
      if (here->second != tags.size())
        throw std::runtime_error("unbounded actions on an empty path in a repeated group");
      continue;
    }
    if (done.contains(pc)) continue;
    if (pc == int(code.size()) || code[pc].kind == Token::Glyph) {
      edges.try_emplace(index[pc], std::move(tags));
      continue;
    }
    active.emplace(pc, tags.size());
    pending.push_back({pc, {}, true});
    const auto token = code[pc];
    if (token.kind == Token::Split) pending.push_back({pc + token.value, tags});
    if (token.kind == Token::Tag) tags.push_back(token.value);
    pending.push_back({token.kind == Token::Jump ? pc + token.value : pc + 1, std::move(tags)});
  }
  return edges;
}

TaggedRule taggedRule(const SourceRule& rule, const Alphabet& alphabet) {
  const auto& code = rule.program;
  TaggedRule result{rule.backup};
  Positions index(code.size() + 1);
  for (size_t pc = 0; pc < code.size(); ++pc) {
    index[pc] = result.end();
    if (code[pc].kind == Token::Glyph)
      result.positions.push_back({alphabet.classes[code[pc].value], {}});
  }
  index.back() = result.end();
  for (const auto& [p, actions] : successors(code, index, 0)) {
    // A lookup at the initial boundary has no glyph to call. The same
    // tag reached from a consuming position (including a loop) is retained below.
    if (std::find(actions.begin(), actions.end(), ChainAction::Restart) != actions.end())
      throw std::runtime_error("a caret needs a preceding glyph");
    result.entry.push_back(p);
  }
  for (size_t pc = 0; pc < code.size(); ++pc) if (code[pc].kind == Token::Glyph) {
    auto& position = result.positions[index[pc]];
    for (auto& [next, actions] : successors(code, index, pc + 1))
      position.edges.push_back({next, std::move(actions)});
  }
  bool nullable = rule.backup == 0
    ? std::binary_search(result.entry.begin(), result.entry.end(), result.end())
    : std::any_of(result.positions.at(rule.backup - 1).edges.begin(), result.positions.at(rule.backup - 1).edges.end(),
                  [&](const TaggedEdge& e) { return e.next == result.end(); });
  if (nullable) throw std::runtime_error("the input must consume a glyph on every alternative");
  return result;
}

}  // namespace

void Pass::compileComplexChain(OtLayout& layout, ComplexChainSubtable& table) const {
  CompilerOptions options;
  options.format = layout.complexChainFormat;
  compileComplexChain(layout, table, options);
}

void Pass::compileComplexChain(OtLayout& layout, ComplexChainSubtable& table,
                               const CompilerOptions& options) const {
  if (options.metrics) *options.metrics = {};
  Frontend source{{layout}, table, {}};
  unsigned number = 0;
  try {
    for (const auto& rule : rules) {
      ++number;
      if (rule.rhs || !rule.ctx) throw std::runtime_error("use [backtrack $] input in a complex rule");
      source.add(number, rule.lhs.get(), *rule.ctx);
    }
    source.alphabet.partition(table);
    std::vector<TaggedRule> tagged;
    for (const auto& rule : source.rules) {
      number = rule.number;
      tagged.push_back(taggedRule(rule, source.alphabet));
    }
    number = 0;
    if (options.format == OutputFormat::Backlinks) {
      table.SubstFormat = 3;
      table.backlinks = compileBacklinks(tagged, source.alphabet.size);
      return;
    }
    auto machine = compileRegisters(tagged, source.alphabet.size);
    if (options.format == OutputFormat::Draft) {
      table.SubstFormat = 1;
      compileDraft(machine, tagged, source.alphabet.size, options, table);
    } else {
      table.SubstFormat = 2;
      if (options.coalesceRegisters) coalescePositions(machine);
      if (auto* metrics = options.metrics) {
        metrics->rules = tagged.size();
        metrics->peakLive = machine.positions + machine.histories;
        for (const auto& program : machine.programs) metrics->operations += program.size();
      }
      table.registers = std::move(machine);
    }
  } catch (const std::runtime_error& error) {
    auto context = number ? ", complex rule " + std::to_string(number) : ", complex subtable";
    throw std::runtime_error(table.name + context + ": " + error.what());
  }
}
}  // namespace feayy
