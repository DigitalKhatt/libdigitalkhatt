#include "CandidatePool.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include "DeclPolicyAdapter.h"
#include "SelectionRecords.h"

namespace digitalkhatt::justify::decl {

double fitBaselineRatio(double available, unsigned subdivisions, const std::function<double(double)>& measure) {
  // Quantize the shared ratio once to preserve the proportion between the
  // two halves of a join. Actual advances may change in discrete steps.
  double ratio = 1;
  for (int attempt = 0; available > 0 && ratio > 0 && attempt < 16; ++attempt) {
    const double growth = measure(ratio);
    if (!(growth > 0)) break;
    if (growth < available) return ratio;
    ratio *= std::min(0.95, available / growth * 0.99);
    if (subdivisions) ratio = std::floor(ratio * subdivisions) / subdivisions;
  }
  return 0;
}

double WidthShare::ratio() const {
  return capacity > 0 ? std::clamp(allocated / capacity, 0.0, 1.0) : 0;
}

// Allocate by weight, redistributing any surplus from saturated candidates.
void distributeWidth(std::span<WidthShare> shares, double available) {
  std::vector<std::size_t> active;
  active.reserve(shares.size());
  for (std::size_t i = 0; i < shares.size(); ++i) {
    shares[i].allocated = 0;
    if (shares[i].capacity > 0 && shares[i].weight > 0) active.push_back(i);
  }
  while (available > 0.000001 && !active.empty()) {
    double totalWeight = 0;
    for (const auto i : active) totalWeight += shares[i].weight;
    const double unit = available / totalWeight;
    const auto saturated = std::erase_if(active, [&](auto i) {
      auto& share = shares[i];
      if (share.capacity > unit * share.weight + 0.000001) return false;
      share.allocated = share.capacity;
      available -= share.capacity;
      return true;
    });
    if (!saturated) {
      for (const auto i : active) shares[i].allocated = unit * shares[i].weight;
      break;
    }
  }
}

namespace {

using runtime::FeatureMap;
using runtime::JustInfo;

struct CandidateKey {
  int phase = -1;
  int word = -1;
  int subword = -1;
  JustificationRuleId rule = 0;
  int site = -1;
  auto operator<=>(const CandidateKey&) const = default;
};

CandidateKey candidateKey(const JustificationCandidate& candidate) {
  const auto site = candidate.matchOffset >= 0 && candidate.matchOffset < static_cast<int>(candidate.context.size()) ? candidate.context[candidate.matchOffset].indexInLine : -1;
  return {candidate.priorityBand, candidate.wordIndex, candidate.subwordIndex, candidate.rule, site};
}

SelectionSite candidateSite(const SelectionPolicy& selection, const JustificationCandidate& candidate) {
  return {selection, selectedRule(selection, candidate.rule),
          {candidate.subwordIndex, candidate.context.at(candidate.matchOffset).baseIndex}};
}

void traceCandidateDecision(const JustInfo& justInfo, std::span<const PolicyPhase> phases, const JustificationCandidate& candidate, int pass, std::string_view decision, std::string_view reason, double remainingWidth, double ratio, unsigned parameterQuantization) {
  if (!justInfo.layout->justificationTracingEnabled()) return;
  JustificationDecisionTrace trace;
  trace.lineIndex = justInfo.lineIndex;
  trace.pass = pass;
  trace.priorityBand = candidate.priorityBand;
  if (candidate.priorityBand >= 0 && candidate.priorityBand < static_cast<int>(phases.size())) {
    const auto selectionIndex = phases[candidate.priorityBand].selection;
    if (selectionIndex < justInfo.catalog->selections.size()) trace.selection = justInfo.catalog->selections[selectionIndex].name;
  }
  const auto rule = std::find_if(justInfo.catalog->rules.begin(), justInfo.catalog->rules.end(), [&](const auto& value) { return value.id == candidate.rule; });
  if (rule != justInfo.catalog->rules.end()) trace.rule = rule->name;
  trace.wordIndex = candidate.wordIndex;
  trace.subwordIndex = candidate.subwordIndex;
  trace.site = candidateKey(candidate).site;
  trace.subwordLength = candidate.subwordLength;
  trace.connectionAfter = candidate.connectionAfter;
  trace.occurrence = candidate.occurrence;
  trace.baseWeight = candidate.baseWeight;
  trace.occurrenceAdjustment = candidate.occurrenceAdjustment;
  trace.subwordLengthAdjustment = candidate.subwordLengthAdjustment;
  trace.centralityAdjustment = candidate.centralityAdjustment;
  trace.wordPositionAdjustment = candidate.wordPositionAdjustment;
  trace.score = candidate.weight;
  trace.minimumWidthDelta = candidate.minimumWidthDelta;
  trace.maximumWidthDelta = candidate.maximumWidthDelta;
  trace.remainingWidth = remainingWidth;
  trace.appliedRatio = ratio;
  trace.decision = decision;
  trace.reason = reason;
  const bool applies = trace.decision == "selected" || trace.decision == "applied" || trace.reason.starts_with("commit_");
  for (std::size_t index = 0; index < candidate.parameters.size(); ++index) {
    const auto& parameter = candidate.parameters[index];
    const auto appliedValue = applies ? justificationCandidateParameterValue(candidate, index, ratio, parameterQuantization) : parameter.initialValue;
    trace.parameters.push_back({parameter.site, justInfo.catalog->attributes.at(parameter.attribute), parameter.initialValue, parameter.minimumValue, parameter.maximumValue, appliedValue});
  }
  justInfo.layout->traceJustificationDecision(trace);
}

// Baseline spacing includes adjacent connections, but never replaces a
// previously stretched side. Merge endpoints by site and native axis.
void applyBaselinePool(const PoolShaper& shaper, std::span<const PolicyPhase> phases, unsigned quantization) {
  const auto& info = shaper.info;
  const double available = info.desiredWidth - info.textLineWidth;
  if (available <= 0) return;
  if (!info.layout->supportsGlyphParameters()) throw std::runtime_error("baseline_pool requires native glyph parameters");
  const auto candidates = collectDeclPolicyStageCandidates(shaper.text, shaper.info, phases);
  FeatureMap endpoints;
  std::set<int> words;
  std::vector<const JustificationCandidate*> accepted;
  for (const auto& candidate : candidates) {
    if (!candidate.clearedSites.empty() || !candidate.substitutions.empty()) throw std::runtime_error("baseline_pool actions must not clear or substitute glyphs");
    bool eligible = !candidate.parameters.empty();
    for (const auto& parameter : candidate.parameters) {
      const auto axis = info.catalog->attributeAxes.at(parameter.attribute);
      if (axis == NoGlyphAxis || !std::isfinite(parameter.maximumValue) || parameter.maximumValue <= 0) throw std::runtime_error("baseline_pool requires native vary ranges to a positive finite endpoint");
      if (parameter.minimumValue != 0 || !shaper.supportsBaseline(parameter.site, axis, parameter.maximumValue)) eligible = false;
    }
    if (!eligible) {
      traceCandidateDecision(info, phases, candidate, 0, "rejected", "baseline_unsupported_or_nonzero", available, 0, 0);
      continue;
    }
    for (const auto& parameter : candidate.parameters) {
      auto& values = endpoints[parameter.site];
      const auto axis = info.catalog->attributeAxes.at(parameter.attribute);
      const auto found = std::find_if(values.begin(), values.end(), [&](const auto& value) { return value.axis == axis; });
      if (found == values.end()) values.push_back({info.catalog->attributes.at(parameter.attribute), parameter.maximumValue, axis});
      else if (found->value != parameter.maximumValue) throw std::runtime_error("baseline_pool has conflicting endpoints for the same glyph axis");
    }
    words.insert(candidate.wordIndex);
    accepted.push_back(&candidate);
  }
  if (words.empty()) return;
  const double ratio = shaper.applyBaseline(endpoints, words, available, quantization);
  for (const auto* candidate : accepted)
    traceCandidateDecision(info, phases, *candidate, 0, ratio > 0 ? "applied" : "rejected",
                           ratio > 0 ? "baseline_spacing" : "baseline_does_not_fit", available, ratio, 0);
}

constexpr double candidateWidthReserve = 0.5;

double capCandidateRatioToRemainingWidth(const JustificationCandidate& candidate, double ratio, double remainingWidth, double direction) {
  const auto capacity = direction * (*candidate.maximumWidthDelta - *candidate.minimumWidthDelta);
  if (capacity <= 0) return 0;
  const auto ratioThatFits = std::clamp((remainingWidth - direction * *candidate.minimumWidthDelta - candidateWidthReserve) / capacity, 0.0, 1.0);
  return std::min(ratio, ratioThatFits);
}

// Trial and committed counts obey the same limits. A failed commit consumes
// neither the selection record nor any of these counts.
struct SelectionCounts {
  std::vector<int> phases;
  std::vector<int> words;
  std::map<std::pair<int, int>, int> subwords;

  std::string_view limit(const PolicyPhase& phase, const JustificationCandidate& candidate) const {
    if (phase.limit && phases[candidate.priorityBand] >= phase.limit) return "phase_limit";
    if (phase.perWord && words[candidate.wordIndex] >= phase.perWord) return "word_limit";
    if (phase.perSubword) {
      const auto it = subwords.find({candidate.wordIndex, candidate.subwordIndex});
      if (it != subwords.end() && it->second >= phase.perSubword) return "subword_limit";
    }
    return {};
  }

  void record(const JustificationCandidate& candidate) {
    ++phases[candidate.priorityBand];
    ++words[candidate.wordIndex];
    ++subwords[{candidate.wordIndex, candidate.subwordIndex}];
  }
};

struct Continuations {
  std::map<CandidateKey, JustificationCandidate> originals;
  std::set<CandidateKey> resumed;

  void prepare(const PoolShaper& shaper, std::vector<JustificationCandidate>& candidates,
               std::vector<runtime::StageOpportunity>& saved, StageContinuation continuation,
               const auto& reject) {
    originals.clear();
    resumed.clear();
    std::erase_if(saved, [&](const auto& entry) {
      if (shaper.canResume(entry)) return false;
      reject(entry.candidate, "continuation_state_changed");
      return true;
    });
    // Keep the full definition for the next stage. Only the variable axes
    // continue, starting at the values verified by canResume.
    for (const auto& entry : saved) {
      const auto key = candidateKey(entry.candidate);
      originals.emplace(key, entry.candidate);
      resumed.insert(key);
    }
    std::erase_if(candidates, [&](const auto& candidate) { return resumed.contains(candidateKey(candidate)); });
    for (const auto& entry : saved) {
      auto candidate = entry.candidate;
      candidate.clearedSites.clear();
      candidate.substitutions.clear();
      for (std::size_t i = 0; i < candidate.parameters.size(); ++i) {
        auto& parameter = candidate.parameters[i];
        if (!parameter.continuationMaximum) continue;
        const double value = entry.expectedAttributes.at(i);
        parameter.initialValue = parameter.minimumValue = value;
        parameter.maximumValue = std::max(value, *parameter.continuationMaximum);
      }
      std::erase_if(candidate.parameters, [](const auto& parameter) { return !parameter.continuationMaximum; });
      candidates.push_back(std::move(candidate));
    }
    std::erase_if(candidates, [&](auto& candidate) {
      originals.try_emplace(candidateKey(candidate), candidate);
      if (limitJustificationCandidateContinuation(candidate, continuation)) return false;
      reject(candidate, "continuation_saturated_or_below_minimum");
      return true;
    });
  }
};

void applyWeightedPool(const PoolShaper& shaper, std::span<const PolicyPhase> phases, unsigned parameterQuantization,
                       CandidateWidthMode candidateWidth, StageContinuation continuation,
                       std::vector<runtime::StageOpportunity>* opportunities) {
  const auto& lineTextInfo = shaper.text;
  auto& justInfo = shaper.info;
  std::map<CandidateKey, int> repetitions;
  std::set<CandidateKey> blocked;
  SelectionCounts totals{std::vector<int>(phases.size()), std::vector<int>(lineTextInfo.wordInfos.size()), {}};
  int pass = 0;
  // Work in positive amounts of the requested change; retain signed deltas
  // in candidates and traces so native shrinking ranges remain decreasing.
  const double direction = justInfo.desiredWidth >= justInfo.textLineWidth ? 1 : -1;
  const auto remaining = [&] { return direction * (justInfo.desiredWidth - justInfo.textLineWidth); };
  std::vector<JustificationCandidate> candidates;
  bool refreshCandidates = true;
  Continuations continuations;
  const bool resuming = continuation.mode != StageContinuation::Mode::None;

  while (remaining() > 0.000001) {
    ++pass;
    if (refreshCandidates) {
      candidates = collectDeclPolicyStageCandidates(lineTextInfo, justInfo, phases);
      if (resuming) {
        continuations.prepare(shaper, candidates, *opportunities, continuation, [&](const auto& candidate, auto reason) {
          traceCandidateDecision(justInfo, phases, candidate, pass, "rejected", reason, remaining(), 0, parameterQuantization);
        });
      }
      std::stable_sort(candidates.begin(), candidates.end(), [](const auto& left, const auto& right) {
        if (left.priorityBand != right.priorityBand) return left.priorityBand < right.priorityBand;
        return left.weight > right.weight;
      });
    }

    int activeBand = -1;
    std::vector<const JustificationCandidate*> accepted;
    std::vector<WidthShare> shares;
    std::vector<JustificationSiteRef> candidateSites;
    std::set<JustificationSiteRef> touchedSites;
    auto trialRecords = justInfo.declPolicyState.recordsByWord;
    if (trialRecords.empty()) trialRecords.resize(lineTextInfo.wordInfos.size());
    auto trialTotals = totals;
    double mandatoryWidth = 0;
    const auto availableWidth = remaining();

    for (auto& candidate : candidates) {
      const auto reject = [&](std::string_view reason) { traceCandidateDecision(justInfo, phases, candidate, pass, "rejected", reason, availableWidth - mandatoryWidth, 0, parameterQuantization); };
      if (candidate.priorityBand < 0 || candidate.priorityBand >= static_cast<int>(phases.size())) {
        reject("invalid_priority_band");
        continue;
      }
      const auto& phase = phases[candidate.priorityBand];
      const auto& selection = justInfo.catalog->selections.at(phase.selection);
      const auto key = candidateKey(candidate);
      if (blocked.contains(key)) {
        reject("blocked_after_failed_commit");
        continue;
      }
      if (repetitions[key] >= phase.levels) {
        reject("repetition_limit");
        continue;
      }
      if (const auto reason = trialTotals.limit(phase, candidate); !reason.empty()) {
        reject(reason);
        continue;
      }
      const auto selected = candidateSite(selection, candidate);
      if (!selected.allowed(trialRecords[candidate.wordIndex], continuations.resumed.contains(key))) {
        reject("record_constraint");
        continue;
      }
      if (activeBand != -1 && candidate.priorityBand != activeBand) {
        reject("lower_priority_band");
        continue;
      }

      candidateSites = candidate.clearedSites;
      for (const auto& parameter : candidate.parameters) candidateSites.push_back(parameter.site);
      for (const auto& substitution : candidate.substitutions) candidateSites.push_back(substitution.site);
      if (std::any_of(candidateSites.begin(), candidateSites.end(), [&](const auto site) { return touchedSites.contains(site); })) {
        reject("site_conflict");
        continue;
      }
      if ((!candidate.minimumWidthDelta || !candidate.maximumWidthDelta) && !shaper.measure(candidate, candidateWidth)) {
        reject("unmeasured_width");
        continue;
      }
      if (!std::isfinite(*candidate.minimumWidthDelta) || !std::isfinite(*candidate.maximumWidthDelta) ||
          direction * *candidate.maximumWidthDelta <= 0 ||
          (direction < 0 && (direction * *candidate.minimumWidthDelta < 0 ||
                            direction * (*candidate.maximumWidthDelta - *candidate.minimumWidthDelta) < 0))) {
        reject(direction > 0 ? "non_expanding" : "non_shrinking");
        continue;
      }
      const double mandatoryTotal = mandatoryWidth + direction * *candidate.minimumWidthDelta;
      if (direction < 0 ? mandatoryTotal > availableWidth : mandatoryTotal > availableWidth - 0.000001) {
        reject("mandatory_width_does_not_fit");
        continue;
      }
      if (activeBand == -1) activeBand = candidate.priorityBand;

      accepted.push_back(&candidate);
      shares.push_back({direction * (*candidate.maximumWidthDelta - *candidate.minimumWidthDelta), candidate.weight});
      touchedSites.insert(candidateSites.begin(), candidateSites.end());
      mandatoryWidth = mandatoryTotal;
      trialTotals.record(candidate);
      selected.record(trialRecords[candidate.wordIndex]);
    }

    if (accepted.empty()) break;
    distributeWidth(shares, availableWidth - mandatoryWidth - candidateWidthReserve);
    bool changed = false;
    bool blockedNewCandidate = false;
    for (std::size_t index = 0; index < accepted.size(); ++index) {
      const auto& candidate = *accepted[index];
      const double allocatedRatio = shares[index].ratio();
      const auto ratio = capCandidateRatioToRemainingWidth(candidate, allocatedRatio, remaining(), direction);
      const auto reason = ratio + 0.000000000001 < allocatedRatio ? "candidate_pool_width_cap" : "candidate_pool";
      traceCandidateDecision(justInfo, phases, candidate, pass, "selected", reason, remaining(), ratio, parameterQuantization);
      const auto result = shaper.commit(candidate, ratio, parameterQuantization);
      const auto key = candidateKey(candidate);
      if (result != FixedSlotActionResult::Positive) {
        const auto reason = result == FixedSlotActionResult::Overflow ? "commit_overflow" :
                            result == FixedSlotActionResult::Forbidden ? "commit_forbidden" : "commit_no_change";
        traceCandidateDecision(justInfo, phases, candidate, pass, "rejected", reason, remaining(), ratio, parameterQuantization);
        blockedNewCandidate = blocked.insert(key).second || blockedNewCandidate;
        continue;
      }
      const auto appliedReason = resuming ? (continuations.resumed.contains(key) ? "continued" : "continuation_started") : "accepted";
      traceCandidateDecision(justInfo, phases, candidate, pass, "applied", appliedReason, remaining(), ratio, parameterQuantization);
      changed = true;
      ++repetitions[key];
      totals.record(candidate);
      const auto& selection = justInfo.catalog->selections.at(phases[candidate.priorityBand].selection);
      if (justInfo.declPolicyState.recordsByWord.empty()) justInfo.declPolicyState.recordsByWord.resize(lineTextInfo.wordInfos.size());
      candidateSite(selection, candidate).record(justInfo.declPolicyState.recordsByWord[candidate.wordIndex]);
      if (opportunities) {
        if (auto saved = shaper.capture(resuming ? continuations.originals.at(key) : candidate)) {
          const auto found = std::ranges::find_if(*opportunities, [&](const auto& entry) { return candidateKey(entry.candidate) == key; });
          if (found == opportunities->end()) opportunities->push_back(std::move(*saved));
          else *found = std::move(*saved);
        }
      }
      justInfo.declPolicyState.currentGlyphs.clear();
    }
    // Failed commits release tentative width and records. Reselect before
    // falling back; every unchanged retry excludes at least one new candidate.
    if (!changed && !blockedNewCandidate) break;
    // With no committed change, recognition, scores and measured endpoints
    // remain valid. Rebuild them only after a successful commit.
    refreshCandidates = changed;
  }
}

}  // namespace

void applyCandidatePool(const PoolShaper& shaper, std::span<const PolicyPhase> phases, unsigned quantization,
                        CandidateWidthMode mode, std::string_view retainedStage, StageContinuation continuation) {
  auto& info = shaper.info;
  const bool native = info.layout->supportsGlyphParameters();
  if (continuation.mode != StageContinuation::Mode::None &&
      (retainedStage.empty() || !native || info.desiredWidth < info.textLineWidth || phases.empty() ||
       std::ranges::any_of(phases, [](const auto& phase) { return phase.allocator != PolicyPhase::Allocator::CandidatePool; })))
    throw std::runtime_error("stage continuation requires a named native stretch candidate_pool stage");
  if (phases.empty()) return;
  if (phases.front().allocator == PolicyPhase::Allocator::BaselinePool) {
    applyBaselinePool(shaper, phases, quantization);
    return;
  }
  auto* opportunities = native && !retainedStage.empty() ? &info.stageOpportunities[std::string(retainedStage)] : nullptr;
  applyWeightedPool(shaper, phases, quantization, mode, continuation, opportunities);
}

}  // namespace digitalkhatt::justify::decl
