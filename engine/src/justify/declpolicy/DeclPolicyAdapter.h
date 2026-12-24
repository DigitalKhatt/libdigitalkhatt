#pragma once

#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <vector>

#include <digitalkhatt/justify/declpolicy/JustificationCandidate.h>

#include "../FeatureJustifierInternal.h"

namespace digitalkhatt::justify::decl {

// Runs the declarative policy catalog over one line: converts the shaped
// glyphs to facts, asks the policy engine for candidate sites, and lets the
// declared action for each one stage and commit lookups/feature changes.
// Accepted measurement buffers refresh that word's recognition before the
// next action. Rejected trials leave glyph facts and attachments untouched.
//
// Returns true when a candidate overflowed the line, which abandons it.
bool applyDeclPolicyStage(const runtime::LineTextInfo& lineTextInfo, runtime::JustInfo& justInfo, std::span<const PolicyPhase> phases, unsigned parameterQuantization, CandidateWidthMode candidateWidth, std::string_view retainedStage = {}, StageContinuation continuation = {});

// Reuse recognized glyphs across candidate pools until an action is accepted.
// Collecting candidates never commits features or records a selection.
std::vector<JustificationCandidate> collectDeclPolicyStageCandidates(const runtime::LineTextInfo& lineTextInfo, runtime::JustInfo& justInfo, std::span<const PolicyPhase> phases);

// The allocator requests actual glyph measurements and commits through this
// adapter. Buffers, feature replay and glyph parameters stay on this side.
struct PoolShaper {
  const runtime::LineTextInfo& text;
  runtime::JustInfo& info;

  bool measure(JustificationCandidate& candidate, CandidateWidthMode mode) const;
  FixedSlotActionResult commit(const JustificationCandidate& candidate, double ratio, unsigned quantization) const;

  bool supportsBaseline(int site, GlyphAxisId axis, double maximum) const;
  double applyBaseline(const runtime::FeatureMap& endpoints, const std::set<int>& words, double available, unsigned quantization) const;

  bool canResume(const runtime::StageOpportunity& opportunity) const;
  std::optional<runtime::StageOpportunity> capture(const JustificationCandidate& candidate) const;
};

}  // namespace digitalkhatt::justify::decl
