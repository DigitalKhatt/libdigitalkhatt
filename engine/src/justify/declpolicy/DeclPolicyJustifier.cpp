#include <digitalkhatt/justify/declpolicy/DeclPolicyJustifier.h>

#include "SelectionRecords.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>

namespace digitalkhatt::justify {
namespace {

// Extents into the word's subword-ordered slot list, so an action can see the
// whole subword without every opportunity copying it.
struct Opportunity {
  JustificationRuleId rule;
  int subwordIndex;
  int firstBaseIndex;
  int secondBaseIndex;
  int subwordFirst;
  int subwordCount;
  int matchOffset;
  int matchCount;
};

struct WordRecognition {
  std::vector<FixedSlotGlyphInput> glyphs;
  std::vector<FixedSlotSlot> slots;
  std::vector<Opportunity> opportunities;
  bool initialized = false;
};

void recognizeWord(int wordIndex, std::vector<FixedSlotGlyphInput> glyphs, const FixedSlotDfa& dfa, std::uint64_t predicateFacts, WordRecognition& state) {
  for (const auto& glyph : glyphs) {
    if (glyph.wordIndex != wordIndex || glyph.subwordIndex < 0 || glyph.baseIndex < 0 || glyph.indexInLine < 0) throw std::runtime_error("declarative-policy glyph has an invalid word or slot");
  }
  // HarfBuzz buffers are visual; policy slots keep stable source/logical order.
  std::stable_sort(glyphs.begin(), glyphs.end(), [](const auto& left, const auto& right) {
    if (left.subwordIndex != right.subwordIndex) return left.subwordIndex < right.subwordIndex;
    return left.baseIndex < right.baseIndex;
  });
  glyphs.erase(std::unique(glyphs.begin(), glyphs.end(), [](const auto& left, const auto& right) { return left.subwordIndex == right.subwordIndex && left.baseIndex == right.baseIndex; }), glyphs.end());

  bool rematch = !state.initialized || glyphs.size() != state.glyphs.size();
  if (!rematch) {
    for (std::size_t i = 0; i < glyphs.size(); ++i) {
      const auto& previous = state.glyphs[i];
      const auto& current = glyphs[i];
      if (previous.subwordIndex != current.subwordIndex || previous.baseIndex != current.baseIndex || previous.indexInLine != current.indexInLine || ((previous.facts ^ current.facts) & predicateFacts) != 0) {
        rematch = true;
        break;
      }
    }
  }
  state.glyphs = std::move(glyphs);
  state.initialized = true;
  // Refresh ALL facts, including guard-only facts not used in DFA predicates.
  state.slots.clear();
  state.slots.reserve(state.glyphs.size());
  for (const auto& glyph : state.glyphs) state.slots.push_back({.baseIndex = glyph.baseIndex, .indexInLine = glyph.indexInLine, .facts = glyph.facts});
  if (!rematch) return;

  state.opportunities.clear();
  const auto& tokens = state.glyphs;
  std::size_t firstToken = 0;
  while (firstToken < tokens.size()) {
    const auto subwordIndex = tokens[firstToken].subwordIndex;
    auto endToken = firstToken + 1;
    while (endToken < tokens.size() && tokens[endToken].subwordIndex == subwordIndex) ++endToken;
    std::vector<std::uint64_t> facts;
    facts.reserve(endToken - firstToken);
    for (auto token = firstToken; token < endToken; ++token) facts.push_back(tokens[token].facts);
    for (const auto& match : dfa.match(facts)) {
      state.opportunities.push_back({
          .rule = match.ruleId,
          .subwordIndex = subwordIndex,
          .firstBaseIndex = tokens[firstToken + match.first].baseIndex,
          .secondBaseIndex = tokens[firstToken + match.last].baseIndex,
          .subwordFirst = static_cast<int>(firstToken),
          .subwordCount = static_cast<int>(endToken - firstToken),
          .matchOffset = static_cast<int>(match.first),
          .matchCount = static_cast<int>(match.last - match.first + 1),
      });
    }
    firstToken = endToken;
  }
}

std::vector<WordRecognition> recognizeLine(std::size_t wordCount, std::span<const FixedSlotGlyphInput> glyphs,
                                           const FixedSlotDfa& dfa) {
  std::vector<WordRecognition> words(wordCount);
  for (const auto& glyph : glyphs) {
    if (glyph.wordIndex < 0 || glyph.wordIndex >= static_cast<int>(wordCount))
      throw std::runtime_error("declarative-policy glyph has an invalid word index");
    words[glyph.wordIndex].glyphs.push_back(glyph);
  }
  for (int index = 0; index < static_cast<int>(wordCount); ++index)
    recognizeWord(index, std::move(words[index].glyphs), dfa, 0, words[index]);
  return words;
}

FixedSlotActionSite actionSite(const JustificationActionBinding& action, int wordIndex,
                               const WordRecognition& word, const Opportunity& opportunity) {
  const auto context = std::span(word.slots).subspan(opportunity.subwordFirst, opportunity.subwordCount);
  return {.definition = action.definition,
          .anchorSlot = std::max(0, action.slot),
          .rule = opportunity.rule,
          .wordIndex = wordIndex,
          .subwordIndex = opportunity.subwordIndex,
          .matchSlots = context.subspan(opportunity.matchOffset, opportunity.matchCount),
          .context = context,
          .matchOffset = opportunity.matchOffset};
}

const JustificationActionBinding* actionFor(JustificationRuleId rule, std::span<const JustificationActionBinding> bindings) {
  const auto found = std::find_if(bindings.begin(), bindings.end(), [rule](const auto& binding) { return binding.rule == rule; });
  return found == bindings.end() ? nullptr : &*found;
}

struct Match {
  const Opportunity* opportunity;
  const RuleSelection* choice;

  decl::SelectionSite site(const SelectionPolicy& selection) const {
    return {selection, choice, {opportunity->subwordIndex, opportunity->firstBaseIndex}};
  }
};

std::vector<Match> candidatesFor(const SelectionPolicy& selection, const WordRecognition& recognition,
                                 const decl::PositionRecords* records) {
  std::vector<Match> candidates;
  for (const auto& opportunity : recognition.opportunities) {
    const auto* choice = decl::selectedRule(selection, opportunity.rule);
    if (!choice) continue;
    const Match match{&opportunity, choice};
    if (!records || match.site(selection).allowed(*records)) candidates.push_back(match);
  }
  std::stable_sort(candidates.begin(), candidates.end(), [&](const Match& left, const Match& right) {
    const auto& a = *left.opportunity;
    const auto& b = *right.opportunity;
    if (a.subwordIndex != b.subwordIndex)
      return selection.lastSubwordFirst ? a.subwordIndex > b.subwordIndex : a.subwordIndex < b.subwordIndex;
    // Both choices point into selection.rules, in declared priority order.
    if (left.choice != right.choice) return left.choice < right.choice;
    if (left.choice->direction == MatchDirection::LogicalFirst) return a.firstBaseIndex < b.firstBaseIndex;
    return a.firstBaseIndex > b.firstBaseIndex;
  });

  // Matches of one choice in a subword are consecutive and ordered by start.
  // An overlap with an earlier retained interval also overlaps the last one.
  auto out = candidates.begin();
  for (const auto& match : candidates) {
    if (out != candidates.begin() && (out - 1)->choice == match.choice) {
      const auto& previous = *(out - 1)->opportunity;
      const auto& next = *match.opportunity;
      if (previous.subwordIndex == next.subwordIndex) {
        if (match.choice->multiplicity == MatchMultiplicity::SelectedOnly) continue;
        if (match.choice->multiplicity == MatchMultiplicity::AllNonOverlapping &&
            next.firstBaseIndex <= previous.secondBaseIndex && previous.firstBaseIndex <= next.secondBaseIndex) continue;
      }
    }
    *out++ = match;
  }
  candidates.erase(out, candidates.end());
  return candidates;
}

}  // namespace

bool DeclPolicyJustifier::applyStage(std::size_t wordCount, std::span<const FixedSlotGlyphInput> glyphs, std::span<const PolicyPhase> phases, DeclPolicyExecutionState& state, const FixedSlotActionCallback& applyAction, const FixedSlotRecognitionCallback& recognizeAcceptedWord, CandidateWidthMode widthMode, const std::function<double()>& remainingWidth) const {
  if (!catalog_.dfa) throw std::runtime_error("compiled justification catalog has no DFA");
  if (state.stopped) return true;
  if (state.currentGlyphs.empty()) state.currentGlyphs.assign(glyphs.begin(), glyphs.end());
  const bool preselect = usesSourceSlots(widthMode);
  const bool refresh = !preselect && recognizeAcceptedWord;
  std::uint64_t predicateFacts = 0;
  if (refresh) {
    for (const auto& rule : catalog_.rules)
      for (const auto& slot : rule.pattern) predicateFacts |= slot.allOf | slot.anyOf | slot.noneOf;
  }
  auto recognition = recognizeLine(wordCount, state.currentGlyphs, *catalog_.dfa);

  if (state.recordsByWord.empty()) state.recordsByWord.resize(wordCount);
  if (state.recordsByWord.size() != wordCount) throw std::runtime_error("declarative-policy execution state has the wrong word count");
  auto& recordsByWord = state.recordsByWord;

  // Source matching chooses a site before testing records. Excluding a used
  // site must not expose a different pair. Shaped matches are filtered in
  // candidatesFor against the current records on each attempt.
  const auto runOpportunity = [&](const SelectionPolicy& selection, int wordIndex, const Match& match, const JustificationActionBinding& action) {
    auto& records = recordsByWord[wordIndex];
    const auto site = match.site(selection);
    if (preselect && !site.allowed(records)) return FixedSlotActionResult::Forbidden;
    const auto result = applyAction(actionSite(action, wordIndex, recognition[wordIndex], *match.opportunity));
    if (result == FixedSlotActionResult::Positive) site.record(records);
    if (result == FixedSlotActionResult::Positive && refresh) {
      auto currentWord = recognizeAcceptedWord(wordIndex);
      std::erase_if(state.currentGlyphs, [&](const auto& glyph) { return glyph.wordIndex == wordIndex; });
      state.currentGlyphs.insert(state.currentGlyphs.end(), currentWord.begin(), currentWord.end());
      recognizeWord(wordIndex, std::move(currentWord), *catalog_.dfa, predicateFacts, recognition[wordIndex]);
    }
    return result;
  };

  enum class PhaseResult { Complete, Cutoff, Stop };
  const auto runFixedPhase = [&](const PolicyPhase& phase) {
    if (phase.selection >= catalog_.selections.size()) {
      throw std::runtime_error("compiled justification phase is invalid");
    }
    const auto& selection = catalog_.selections[phase.selection];
    std::vector<std::vector<Match>> matches;
    if (preselect) {
      matches.reserve(wordCount);
      for (const auto& word : recognition) matches.push_back(candidatesFor(selection, word, nullptr));
    }
    for (int level = 0; level < phase.levels; ++level) {
      for (int ordinal = 0; ordinal < static_cast<int>(wordCount); ++ordinal) {
        const int wordIndex = selection.reverseBest ? static_cast<int>(wordCount) - 1 - ordinal : ordinal;
        std::vector<Match> current;
        if (!preselect) current = candidatesFor(selection, recognition[wordIndex], &recordsByWord[wordIndex]);
        for (const auto& match : preselect ? matches[wordIndex] : current) {
          const auto* action = actionFor(match.opportunity->rule, catalog_.actions);
          if (!action) break;
          const auto result = runOpportunity(selection, wordIndex, match, *action);
          if (result == FixedSlotActionResult::Overflow) {
            if (!action->continueMinimum) return PhaseResult::Stop;
            if (*action->continueMinimum > 0) {
              if (!remainingWidth) throw std::logic_error("conditional overflow requires remaining line width");
              if (remainingWidth() < *action->continueMinimum) return PhaseResult::Cutoff;
            }
            break;
          }
          if (result == FixedSlotActionResult::Forbidden && !selection.reverseBest) continue;
          break;
        }
      }
    }
    return PhaseResult::Complete;
  };

  auto result = PhaseResult::Complete;
  for (const auto& phase : phases) {
    if (phase.allocator != PolicyPhase::Allocator::FixedSteps) throw std::runtime_error("candidate_pool phases require the line-wide candidate planner");
    // A cutoff skips ordinary phases. A smaller step can still fit, using
    // the same recognition and accepted word records. Explicit stop wins.
    if (phase.resumeMinimum > 0) {
      if (!remainingWidth) throw std::logic_error("resume_minimum requires remaining line width");
      if (remainingWidth() < phase.resumeMinimum) continue;
    } else if (result == PhaseResult::Cutoff) continue;
    result = runFixedPhase(phase);
    if (result == PhaseResult::Stop) break;
  }
  state.stopped = result != PhaseResult::Complete;
  return state.stopped;
}

void DeclPolicyJustifier::collectStageCandidates(std::size_t wordCount, std::span<const FixedSlotGlyphInput> glyphs, std::span<const PolicyPhase> phases, const DeclPolicyExecutionState& state, const FixedSlotCandidateCallback& collectCandidate) const {
  if (!catalog_.dfa) throw std::runtime_error("compiled justification catalog has no DFA");
  if (!collectCandidate || state.stopped) return;
  if (!state.recordsByWord.empty() && state.recordsByWord.size() != wordCount) throw std::runtime_error("declarative-policy execution state has the wrong word count");

  const auto current = state.currentGlyphs.empty() ? glyphs : std::span<const FixedSlotGlyphInput>(state.currentGlyphs);
  const auto recognition = recognizeLine(wordCount, current, *catalog_.dfa);
  const decl::PositionRecords noRecords;
  for (std::size_t phaseIndex = 0; phaseIndex < phases.size(); ++phaseIndex) {
    const auto& phase = phases[phaseIndex];
    if (phase.selection >= catalog_.selections.size()) throw std::runtime_error("compiled justification phase is invalid");
    const auto& selection = catalog_.selections[phase.selection];
    std::map<JustificationRuleId, std::size_t> occurrences;
    std::map<std::string_view, std::size_t> groupedOccurrences;
    for (int wordIndex = 0; wordIndex < static_cast<int>(wordCount); ++wordIndex) {
      const auto& records = state.recordsByWord.empty() ? noRecords : state.recordsByWord[wordIndex];
      for (const auto& [opportunity, choice] : candidatesFor(selection, recognition[wordIndex], &records)) {
        const auto* action = actionFor(opportunity->rule, catalog_.actions);
        if (action == nullptr) continue;
        const auto occurrence = choice->decayGroup.empty() ? occurrences[opportunity->rule]++ : groupedOccurrences[choice->decayGroup]++;
        FixedSlotCandidateScore score;
        score.occurrence = static_cast<int>(occurrence);
        score.baseWeight = phase.weight * choice->weight;
        score.occurrenceAdjustment = score.baseWeight * (std::pow(choice->decay, static_cast<double>(occurrence)) - 1);
        score.subwordLengthAdjustment = phase.longerSubword * std::max(0, opportunity->subwordCount - 1);
        if (opportunity->matchCount == 2 && opportunity->subwordCount > 1) {
          const auto connection = opportunity->matchOffset + 1;
          const auto centrality = 1 - std::abs(2.0 * connection - opportunity->subwordCount) / opportunity->subwordCount;
          score.centralityAdjustment = phase.centralConnection * centrality;
        }
        const auto logicalPosition = wordCount > 1 ? 2.0 * wordIndex / (wordCount - 1) - 1 : 0;
        score.wordPositionAdjustment = phase.wordPosition * logicalPosition;
        score.total = std::max(0.000001, score.baseWeight + score.occurrenceAdjustment + score.subwordLengthAdjustment + score.centralityAdjustment + score.wordPositionAdjustment);
        collectCandidate(actionSite(*action, wordIndex, recognition[wordIndex], *opportunity), phaseIndex, score);
      }
    }
  }
}

bool DeclPolicyJustifier::apply(std::size_t wordCount, std::span<const FixedSlotGlyphInput> glyphs, const FixedSlotActionCallback& applyAction, const FixedSlotRecognitionCallback& recognizeAcceptedWord, const std::function<double()>& remainingWidth) const {
  DeclPolicyExecutionState state;
  const auto& policy = catalog_.stretchPolicy(stretchPolicy_);
  for (const auto& step : policy.steps) {
    if (step.operation != LineStepOp::Stage) continue;
    if (applyStage(wordCount, glyphs, step.phases, state, applyAction, recognizeAcceptedWord, policy.candidateWidth, remainingWidth)) return true;
  }
  return false;
}

}  // namespace digitalkhatt::justify
