#include "DeclPolicyAdapter.h"
#include "CandidatePool.h"
#include "NativeParameterAttribute.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <hb-ot.h>

#include <digitalkhatt/justify/declpolicy/DeclPolicyJustifier.h>
#include <digitalkhatt/justify/declpolicy/JustificationActionEvaluator.h>
#include <digitalkhatt/justify/declpolicy/JustificationCandidate.h>
#include <digitalkhatt/justify/declpolicy/JustificationStagingBackend.h>
#include <digitalkhatt/justify/declpolicy/FixedSlotDfa.h>

#include "../JustificationShaping.h"

namespace digitalkhatt::justify::decl {

namespace {

using runtime::AppliedResult;
using runtime::FeatureMap;
using runtime::SubstitutionMap;
using runtime::getWordWidth;
using runtime::JustInfo;
using runtime::LineTextInfo;
using runtime::ShapingBuffer;
using runtime::TextFontFeatures;
using std::map;
using std::vector;

struct BaseLocation {
  int wordIndex = -1;
  int subwordIndex = -1;
  int baseIndex = -1;
  // Taken from the real base indexes, never inferred from the glyph name:
  // a glyph whose name lacks .init/.medi/.fina/.isol carries no form fact.
  bool firstInSubword = false;
  bool lastInSubword = false;
};

vector<BaseLocation> prepareBaseLocations(const LineTextInfo& lineTextInfo) {
  vector<BaseLocation> locations(lineTextInfo.lineText.size());
  for (int wordIndex = 0;
       wordIndex < static_cast<int>(lineTextInfo.wordInfos.size());
       ++wordIndex) {
    const auto& word = lineTextInfo.wordInfos[wordIndex];
    for (int subwordIndex = 0;
         subwordIndex < static_cast<int>(word.subwords.size());
         ++subwordIndex) {
      const auto& baseIndexes = word.subwords[subwordIndex].baseIndexes;
      for (int baseIndex = 0;
           baseIndex < static_cast<int>(baseIndexes.size()); ++baseIndex) {
        const auto characterIndex = word.startIndex + baseIndexes[baseIndex];
        if (characterIndex < 0 ||
            characterIndex >= static_cast<int>(locations.size())) {
          throw std::runtime_error(
              "declarative-policy base index is outside the line text");
        }
        locations[characterIndex] = {
            .wordIndex = wordIndex,
            .subwordIndex = subwordIndex,
            .baseIndex = baseIndex,
            .firstInSubword = baseIndex == 0,
            .lastInSubword =
                baseIndex == static_cast<int>(baseIndexes.size()) - 1,
        };
      }
    }
  }

  return locations;
}

std::optional<hb_glyph_info_t> glyphInfoAtCluster(hb_font_t* font, hb_buffer_t* buffer, int cluster) {
  if (buffer == nullptr) return std::nullopt;
  unsigned glyphCount = 0;
  const auto* glyphs = hb_buffer_get_glyph_infos(buffer, &glyphCount);
  auto* face = hb_font_get_face(font);
  std::optional<hb_glyph_info_t> fallback;
  for (unsigned index = 0; index < glyphCount; ++index) {
    if (glyphs[index].cluster != static_cast<unsigned>(cluster)) continue;
    if (!fallback) fallback = glyphs[index];
    if (hb_ot_layout_get_glyph_class(face, glyphs[index].codepoint) != HB_OT_LAYOUT_GLYPH_CLASS_MARK) return glyphs[index];
  }
  return fallback;
}

// Same first-non-mark (otherwise first glyph) choice as glyphInfoAtCluster,
// indexed once when every character in a parameter probe must be compared.
std::vector<const hb_glyph_info_t*> glyphsByCluster(hb_font_t* font, hb_buffer_t* buffer, std::size_t length) {
  std::vector<const hb_glyph_info_t*> result(length, nullptr);
  unsigned count = 0;
  const auto* glyphs = hb_buffer_get_glyph_infos(buffer, &count);
  auto* face = hb_font_get_face(font);
  for (unsigned index = 0; index < count; ++index) {
    const auto& glyph = glyphs[index];
    if (glyph.cluster >= length) continue;
    auto*& selected = result[glyph.cluster];
    if (!selected || (hb_ot_layout_get_glyph_class(face, selected->codepoint) == HB_OT_LAYOUT_GLYPH_CLASS_MARK && hb_ot_layout_get_glyph_class(face, glyph.codepoint) != HB_OT_LAYOUT_GLYPH_CLASS_MARK)) selected = &glyph;
  }
  return result;
}

hb_codepoint_t currentGlyphAtSite(const LineTextInfo& lineTextInfo, const JustInfo& justInfo, const SubstitutionMap& substitutions, JustificationSiteRef site) {
  const auto staged = substitutions.find(site);
  if (staged != substitutions.end()) return staged->second;
  for (std::size_t wordIndex = 0; wordIndex < lineTextInfo.wordInfos.size(); ++wordIndex) {
    const auto& word = lineTextInfo.wordInfos[wordIndex];
    if (site < word.startIndex || site > word.endIndex) continue;
    if (wordIndex < justInfo.acceptedWordBuffers.size() && justInfo.acceptedWordBuffers[wordIndex]) {
      if (const auto glyph = glyphInfoAtCluster(justInfo.font, justInfo.acceptedWordBuffers[wordIndex].get(), site - word.startIndex)) return glyph->codepoint;
    }
    break;
  }
  if (const auto glyph = glyphInfoAtCluster(justInfo.font, justInfo.recognitionBuffer, site)) return glyph->codepoint;
  throw std::runtime_error("action lookup target has no shaped glyph");
}

void ensureNativeBaseline(const LineTextInfo& text, JustInfo& info) {
  if (!info.nativeBaseline) info.nativeBaseline = shapeParameterProbe(text, info);
}

double featureParameterDelta(const LineTextInfo& text, JustInfo& info, std::string_view name, GlyphAxisId axis, int site) {
  if (!info.layout->supportsGlyphParameters()) return 0;
  ensureNativeBaseline(text, info);
  const std::string tag(name.substr(0, 4));
  auto found = info.featureParameterDeltas.find(tag);
  if (found == info.featureParameterDeltas.end()) {
    auto probe = shapeParameterProbe(text, info, tag);
    const auto baselineGlyphs = glyphsByCluster(info.font, info.nativeBaseline.get(), text.lineText.size());
    const auto probeGlyphs = glyphsByCluster(info.font, probe.get(), text.lineText.size());
    map<int, GlyphParameters> deltas;
    for (int cluster = 0; cluster < static_cast<int>(text.lineText.size()); ++cluster) {
      const auto* before = baselineGlyphs[cluster];
      const auto* after = probeGlyphs[cluster];
      // Structural substitutions are not representable by parameter deltas.
      if (!before || !after || before->codepoint != after->codepoint) continue;
      const auto from = info.layout->glyphParameters(*before, 0, 0);
      const auto to = info.layout->glyphParameters(*after, 0, 0);
      GlyphParameters delta;
      for (GlyphAxisId slot = 0; slot < std::max(from.size(), to.size()); ++slot)
        delta.set(slot, to.value(slot) - from.value(slot));
      if (!delta.isDefault()) deltas.emplace(cluster, std::move(delta));
    }
    found = info.featureParameterDeltas.emplace(tag, std::move(deltas)).first;
  }
  const auto delta = found->second.find(site);
  return delta == found->second.end() ? 0 : delta->second.value(axis);
}

struct MeasuredGlyphState {
  hb_codepoint_t codepoint;
  GlyphParameters parameters;
};

std::optional<MeasuredGlyphState> glyphStateAtSite(const JustInfo& justInfo, const FeatureMap& features, const SubstitutionMap& substitutions, JustificationSiteRef site, bool useNativeBaseline = false) {
  auto info = glyphInfoAtCluster(justInfo.font,
      useNativeBaseline && justInfo.nativeBaseline ? justInfo.nativeBaseline.get() : justInfo.recognitionBuffer, site);
  if (!info) return std::nullopt;
  if (const auto substitute = substitutions.find(site); substitute != substitutions.end()) info->codepoint = substitute->second;
  auto parameters = justInfo.layout->glyphParameters(*info, 0, 0);
  if (const auto seed = justInfo.baselineFeatures.find(site); seed != justInfo.baselineFeatures.end()) {
    for (const auto& value : seed->second) parameters.set(value.axis, value.value);
  }
  if (const auto values = features.find(site); values != features.end()) {
    for (const auto& value : values->second)
      if (value.axis != NoGlyphAxis) parameters.set(value.axis, value.value + (value.additive ? parameters.value(value.axis) : 0));
  }
  return MeasuredGlyphState{info->codepoint, std::move(parameters)};
}

std::optional<double> measureGlyphDelta(const JustInfo& justInfo, const FeatureMap& beforeFeatures, const SubstitutionMap& beforeSubstitutions, const FeatureMap& afterFeatures, const SubstitutionMap& afterSubstitutions, const std::set<JustificationSiteRef>& sites) {
  double delta = 0;
  for (const auto site : sites) {
    const auto hasDelta = [&](const auto& features) {
      const auto found = features.find(site);
      return found != features.end() && std::any_of(found->second.begin(), found->second.end(), [](const auto& value) { return value.additive; });
    };
    const bool useNativeBaseline = hasDelta(beforeFeatures) || hasDelta(afterFeatures);
    const auto before = glyphStateAtSite(justInfo, beforeFeatures, beforeSubstitutions, site, useNativeBaseline);
    const auto after = glyphStateAtSite(justInfo, afterFeatures, afterSubstitutions, site, useNativeBaseline);
    if (!before || !after) return std::nullopt;
    const auto beforeAdvance = justInfo.layout->glyphAdvance(justInfo.font, before->codepoint, before->parameters);
    const auto afterAdvance = justInfo.layout->glyphAdvance(justInfo.font, after->codepoint, after->parameters);
    if (!beforeAdvance || !afterAdvance) return std::nullopt;
    delta += *afterAdvance - *beforeAdvance;
  }
  return delta;
}

// Stages lookup applications and optional feature attributes. Accepted trials
// retain the shaped word for current-state recognition; rejected trials do not.
class FeatureStagingBackend final : public JustificationStagingBackend {
 public:
  FeatureStagingBackend(const LineTextInfo& lineTextInfo, JustInfo& justInfo,
                        const CompiledJustificationCatalog& catalog,
                        CandidateWidthMode candidateWidth = CandidateWidthMode::FullShape)
      : lineTextInfo_(lineTextInfo), justInfo_(justInfo), catalog_(catalog), candidateWidth_(candidateWidth) {}

  void beginTransaction() override {
    staged_.clear();
    materialized_ = false;
    stagedSubstitutions_ = justInfo_.substitutions;
    touchedSites_.clear();
    canMeasureAdvance_ = true;
    changesGsub_ = false;
  }
  void abortTransaction() override {
    staged_.clear();
    stagedSubstitutions_.clear();
  }

  FixedSlotActionResult commitTransaction(int wordIndex) override {
    materialize();
    switch (tryApplyFeatures(wordIndex, lineTextInfo_, justInfo_, staged_, !usesSourceSlots(candidateWidth_), &stagedSubstitutions_, justInfo_.textLineWidth > justInfo_.desiredWidth)) {
      case AppliedResult::NoChange:
        return FixedSlotActionResult::NoChange;
      case AppliedResult::Positive:
        if (changesGsub_) {
          justInfo_.nativeBaseline.reset();
          justInfo_.featureParameterDeltas.clear();
        }
        return FixedSlotActionResult::Positive;
      case AppliedResult::Overflow:
        return FixedSlotActionResult::Overflow;
      case AppliedResult::Forbiden:
        return FixedSlotActionResult::Forbidden;
    }
    return FixedSlotActionResult::Forbidden;
  }

  bool present(JustificationSiteRef site,
               JustAttributeId attribute) const override {
    if (catalog_.attributeAxes.at(attribute) != NoGlyphAxis && isFeatureParameterQuery(tagOf(attribute)))
      return read(site, attribute) != 0;
    return find(site, attribute) != nullptr;
  }

  JustificationLineMetrics lineMetrics() const override {
    return {justInfo_.desiredWidth, justInfo_.textLineWidth, justInfo_.initialLineWidth};
  }

  double read(JustificationSiteRef site,
              JustAttributeId attribute) const override {
    const auto axis = catalog_.attributeAxes.at(attribute);
    if (axis != NoGlyphAxis && isFeatureParameterQuery(tagOf(attribute)))
      return featureParameterDelta(lineTextInfo_, justInfo_, tagOf(attribute), axis, site);
    const auto* feature = find(site, attribute);
    return feature == nullptr ? 0 : feature->value;
  }

  void update(JustificationSiteRef site, JustAttributeId attribute,
              double value) override {
    auto [entry, inserted] = staged_.try_emplace(site);
    if (inserted && !materialized_) {
      if (const auto current = justInfo_.fontFeatures.find(site); current != justInfo_.fontFeatures.end()) entry->second = current->second;
    }
    auto& features = entry->second;
    const auto& tag = tagOf(attribute);
    const auto axis = catalog_.attributeAxes.at(attribute);
    // A policy may pair a native axis with an OpenType compatibility feature
    // (for example third + cv04). Static providers ignore the native write and
    // retain the feature write; a native-only action still measures no change.
    if (axis != NoGlyphAxis && !justInfo_.layout->supportsGlyphParameters())
      return;
    touchedSites_.insert(site);
    if (axis == NoGlyphAxis) { canMeasureAdvance_ = false; changesGsub_ = true; }
    if (axis != NoGlyphAxis && isFeatureParameterQuery(tag)) throw std::runtime_error("feature parameter queries are read-only");
    const bool additive = axis != NoGlyphAxis && isParameterDelta(tag);
    if (additive) ensureNativeBaseline(lineTextInfo_, justInfo_);
    if (axis == NoGlyphAxis && value != std::trunc(value))
      throw std::runtime_error("OpenType justification feature values must be integers");
    // In place when the attribute is already there, so the order HarfBuzz sees
    // the features in does not depend on the order they were written.
    for (auto& feature : features) {
      if (feature.name == tag) {
        feature.value = value;
        return;
      }
    }
    features.push_back({.name = tag, .value = static_cast<double>(value), .axis = axis, .additive = additive});
  }

  void clear(JustificationSiteRef site) override {
    touchedSites_.insert(site);
    if (const auto* values = featuresAt(site)) {
      const bool hasFeature = std::any_of(values->begin(), values->end(), [](const auto& feature) { return feature.axis == NoGlyphAxis; });
      canMeasureAdvance_ = canMeasureAdvance_ && !hasFeature;
      changesGsub_ = changesGsub_ || hasFeature;
    }
    changesGsub_ = changesGsub_ || stagedSubstitutions_.contains(site);
    staged_[site].clear();
    stagedSubstitutions_.erase(site);
  }

  void applyLookup(JustificationSiteRef site, std::string_view lookup) override {
    touchedSites_.insert(site);
    const auto glyph = currentGlyphAtSite(lineTextInfo_, justInfo_, stagedSubstitutions_, site);
    const auto substitute = justInfo_.layout->resolveJustificationLookup(glyph, lookup);
    if (substitute && *substitute != glyph) {
      stagedSubstitutions_[site] = *substitute;
      changesGsub_ = true;
    }
  }

  std::optional<std::uint32_t> glyph(
      JustificationSiteRef site) const override {
    return currentGlyphAtSite(lineTextInfo_, justInfo_,
                              stagedSubstitutions_, site);
  }

  std::optional<double> measureStagedWidthDelta(int wordIndex) override {
    materialize();
    if (candidateWidth_ == CandidateWidthMode::Advance && canMeasureAdvance_) {
      const auto delta = measureGlyphDelta(justInfo_, justInfo_.fontFeatures, justInfo_.substitutions, staged_, stagedSubstitutions_, touchedSites_);
      if (delta) return delta;
    }
    const auto& word = lineTextInfo_.wordInfos.at(wordIndex);
    const auto width = getWordWidth(word, staged_, justInfo_.font, nullptr, justInfo_.layout, justInfo_.globalFeatures, stagedSubstitutions_, justInfo_.baselineFeatures);
    return width - acceptedWordWidth(lineTextInfo_, justInfo_, wordIndex);
  }

  JustificationSiteRef attachment(JustificationSiteRef anchor,
                                  JustAttachmentId attachment) const override {
    if (attachment >= catalog_.attachments.size()) return kNoSite;
    const auto& spec = catalog_.attachments[attachment];
    const auto& lineText = lineTextInfo_.lineText;
    // Character-only attachments need no bits in the glyph mask.
    const auto findBit = spec.matchesFindGlyphs() ? std::uint64_t{1} << (2 * attachment) : 0;
    const auto skipBit = spec.matchesSkipGlyphs() ? std::uint64_t{1} << (2 * attachment + 1) : 0;
    const auto& attachmentGlyphs = justInfo_.attachmentGlyphs;
    for (int offset = 1; offset <= spec.within; ++offset) {
      const auto index = anchor + offset;
      if (index < 0 || index >= static_cast<int>(lineText.size()))
        return kNoSite;
      const auto character = static_cast<int>(lineText[index]);
      const auto glyphBits =
          index < static_cast<int>(attachmentGlyphs.size())
              ? attachmentGlyphs[index]
              : std::uint64_t{0};
      const auto matches = [&](bool byGlyph, std::uint64_t bit,
                               const std::vector<int>& characters) {
        return byGlyph ? (glyphBits & bit) != 0
                       : std::find(characters.begin(), characters.end(),
                                   character) != characters.end();
      };
      if (matches(spec.matchesFindGlyphs(), findBit, spec.find)) return index;
      if (matches(spec.matchesSkipGlyphs(), skipBit, spec.skip)) continue;
      return kNoSite;
    }
    return kNoSite;
  }

 private:
  // Candidate collection is a dry run. Keep only changed sites until an
  // actual width measurement/commit needs the complete replay state.
  void materialize() {
    if (materialized_) return;
    // insert leaves the updated sites in staged_ untouched.
    staged_.insert(justInfo_.fontFeatures.begin(), justInfo_.fontFeatures.end());
    materialized_ = true;
  }

  const vector<TextFontFeatures>* featuresAt(JustificationSiteRef site) const {
    const auto found = staged_.find(site);
    if (found != staged_.end()) return &found->second;
    if (!materialized_) {
      const auto current = justInfo_.fontFeatures.find(site);
      if (current != justInfo_.fontFeatures.end()) return &current->second;
    }
    return nullptr;
  }

  const std::string& tagOf(JustAttributeId attribute) const {
    if (attribute >= catalog_.attributes.size()) {
      throw std::runtime_error("justification attribute is out of range");
    }
    return catalog_.attributes[attribute];
  }

  const TextFontFeatures* find(JustificationSiteRef site,
                               JustAttributeId attribute) const {
    const auto* values = featuresAt(site);
    if (!values) return nullptr;
    const auto& tag = tagOf(attribute);
    for (const auto& feature : *values) {
      if (feature.name == tag) return &feature;
    }
    return nullptr;
  }

  const LineTextInfo& lineTextInfo_;
  JustInfo& justInfo_;
  const CompiledJustificationCatalog& catalog_;
  CandidateWidthMode candidateWidth_;
  FeatureMap staged_;
  SubstitutionMap stagedSubstitutions_;
  std::set<JustificationSiteRef> touchedSites_;
  bool materialized_ = false;
  bool canMeasureAdvance_ = true;
  bool changesGsub_ = false;
};

// Source policies keep one immutable slot per original base. Any alternative
// can need the natural glyph, even if the first branch only tests characters.
vector<FixedSlotGlyphInput> sourceGlyphs(const LineTextInfo& text, const JustInfo& info,
                                        std::span<const BaseLocation> locations) {
  const auto usesGlyph = [](const auto& branch) { return !branch.form.empty() || !branch.glyphNames.empty(); };
  const bool needsGlyph = std::ranges::any_of(info.catalog->facts, [&](const auto& fact) {
    return usesGlyph(fact) || std::ranges::any_of(fact.alternatives, usesGlyph);
  });
  vector<const hb_glyph_info_t*> shaped;
  if (needsGlyph) {
    if (!info.recognitionBuffer) throw std::runtime_error("source glyph facts require a measured line");
    shaped = glyphsByCluster(info.font, info.recognitionBuffer, locations.size());
  }
  vector<FixedSlotGlyphInput> glyphs;
  glyphs.reserve(locations.size());
  for (int i = 0; i < static_cast<int>(locations.size()); ++i) {
    const auto& loc = locations[i];
    if (loc.wordIndex < 0) continue;
    const auto name = needsGlyph && shaped[i] ? info.layout->recognitionGlyphName(info.font, shaped[i]->codepoint) : std::string{};
    glyphs.push_back({glyphFacts({name, text.lineText[i], loc.firstInSubword, loc.lastInSubword}, *info.catalog),
                      loc.wordIndex, loc.subwordIndex, loc.baseIndex, i});
  }
  return glyphs;
}

// For glyph policies, recognize base facts and attachment masks from the same
// buffer. An accepted word replaces its original range, including removed marks.
vector<FixedSlotGlyphInput> shapedGlyphs(const LineTextInfo& text, JustInfo& info,
                                        std::span<const BaseLocation> locations, int refreshWord = -1) {
  const auto& attachments = info.catalog->attachments;
  const bool matchMarks = std::ranges::any_of(attachments, [](const auto& attachment) {
    return attachment.matchesFindGlyphs() || attachment.matchesSkipGlyphs();
  });
  if (matchMarks && attachments.size() > 32)
    throw std::runtime_error("at most 32 justification attachments can match glyphs");
  info.attachmentGlyphs.resize(matchMarks ? locations.size() : 0);

  vector<FixedSlotGlyphInput> glyphs;
  const auto append = [&](hb_buffer_t* buffer, int start, int end) {
    if (matchMarks)
      std::fill(info.attachmentGlyphs.begin() + start, info.attachmentGlyphs.begin() + end, 0);
    unsigned count = 0;
    const auto* items = hb_buffer_get_glyph_infos(buffer, &count);
    auto* face = hb_font_get_face(info.font);
    for (unsigned i = 0; i < count; ++i) {
      const auto& glyph = items[i];
      if (glyph.cluster >= static_cast<unsigned>(end - start)) continue;
      const int site = start + static_cast<int>(glyph.cluster);
      const auto& loc = locations[site];
      const auto sub = info.substitutions.find(site);
      const auto code = sub == info.substitutions.end() ? glyph.codepoint : sub->second;
      const auto type = hb_ot_layout_get_glyph_class(face, code);
      const bool base = loc.wordIndex >= 0 && (type == HB_OT_LAYOUT_GLYPH_CLASS_BASE_GLYPH || type == HB_OT_LAYOUT_GLYPH_CLASS_LIGATURE);
      if (!base && !matchMarks) continue;
      const auto name = info.layout->recognitionGlyphName(info.font, code);
      if (name.empty()) continue;
      if (base)
        glyphs.push_back({glyphFacts({name, text.lineText[site], loc.firstInSubword, loc.lastInSubword}, *info.catalog),
                          loc.wordIndex, loc.subwordIndex, loc.baseIndex, site});
      if (!matchMarks) continue;
      auto& bits = info.attachmentGlyphs[site];
      for (std::size_t index = 0; index < attachments.size(); ++index) {
        const auto& attachment = attachments[index];
        if (attachment.matchesFindGlyphs() && std::binary_search(attachment.findGlyphNames.begin(), attachment.findGlyphNames.end(), name))
          bits |= std::uint64_t{1} << (2 * index);
        if (attachment.matchesSkipGlyphs() && std::binary_search(attachment.skipGlyphNames.begin(), attachment.skipGlyphNames.end(), name))
          bits |= std::uint64_t{1} << (2 * index + 1);
      }
    }
  };

  const auto appendWord = [&](int index) {
    const auto& word = text.wordInfos.at(index);
    append(info.acceptedWordBuffers.at(index).get(), word.startIndex, word.endIndex + 1);
  };
  if (refreshWord >= 0) {
    appendWord(refreshWord);
  } else {
    glyphs.reserve(locations.size());
    append(info.recognitionBuffer, 0, static_cast<int>(locations.size()));
    if (!info.acceptedWordBuffers.empty()) {
      std::erase_if(glyphs, [&](const auto& glyph) {
        return glyph.wordIndex < static_cast<int>(info.acceptedWordBuffers.size()) && info.acceptedWordBuffers[glyph.wordIndex];
      });
      for (int index = 0; index < static_cast<int>(info.acceptedWordBuffers.size()); ++index)
        if (info.acceptedWordBuffers[index]) appendWord(index);
    }
  }
  return glyphs;
}

}  // namespace

std::vector<JustificationCandidate> collectDeclPolicyStageCandidates(const LineTextInfo& lineTextInfo, JustInfo& justInfo, std::span<const PolicyPhase> phases) {
  if (justInfo.catalog == nullptr) throw std::runtime_error("declarative-policy justification requires table(justdfa)");
  if (justInfo.recognitionBuffer == nullptr) throw std::runtime_error("declarative-policy justification requires a prepared glyph buffer");
  if (justInfo.layout == nullptr) throw std::runtime_error("declarative-policy justification requires a glyph-name provider");

  // Reuse the natural recognition across stages with no accepted changes.
  auto& state = justInfo.declPolicyState;
  if (state.currentGlyphs.empty())
    state.currentGlyphs = shapedGlyphs(lineTextInfo, justInfo, prepareBaseLocations(lineTextInfo));

  std::vector<JustificationCandidate> candidates;
  const DeclPolicyJustifier policyEngine(*justInfo.catalog);
  policyEngine.collectStageCandidates(lineTextInfo.wordInfos.size(), state.currentGlyphs, phases, state, [&](const FixedSlotActionSite& site, std::size_t phaseIndex, const FixedSlotCandidateScore& score) {
    FeatureStagingBackend backend(lineTextInfo, justInfo, *justInfo.catalog);
    auto candidate = collectJustificationCandidate(*justInfo.catalog, justInfo.catalog->actionDefinitions.at(site.definition), site, backend, score.total, static_cast<int>(phaseIndex), CandidateWidthMeasurement::Deferred);
    if (candidate) {
      candidate->occurrence = score.occurrence;
      candidate->baseWeight = score.baseWeight;
      candidate->occurrenceAdjustment = score.occurrenceAdjustment;
      candidate->subwordLengthAdjustment = score.subwordLengthAdjustment;
      candidate->centralityAdjustment = score.centralityAdjustment;
      candidate->wordPositionAdjustment = score.wordPositionAdjustment;
      candidates.push_back(std::move(*candidate));
    }
  });
  return candidates;
}

FixedSlotActionResult PoolShaper::commit(const JustificationCandidate& candidate, double ratio, unsigned parameterQuantization) const {
  FeatureStagingBackend backend(text, info, *info.catalog);
  backend.beginTransaction();
  for (const auto site : candidate.clearedSites) backend.clear(site);
  for (const auto& substitution : candidate.substitutions) backend.applyLookup(substitution.site, substitution.lookup);
  for (std::size_t index = 0; index < candidate.parameters.size(); ++index) {
    const auto& parameter = candidate.parameters[index];
    const auto value = justificationCandidateParameterValue(candidate, index, ratio, parameterQuantization);
    backend.update(parameter.site, parameter.attribute, value);
  }
  return backend.commitTransaction(candidate.wordIndex);
}

namespace {

std::optional<runtime::ContinuationGlyphState> continuationGlyphState(const LineTextInfo& text, const JustInfo& info, int word, int site) {
  hb_buffer_t* buffer = info.recognitionBuffer;
  int cluster = site;
  if (word < static_cast<int>(info.acceptedWordBuffers.size()) && info.acceptedWordBuffers[word]) {
    buffer = info.acceptedWordBuffers[word].get();
    cluster -= text.wordInfos.at(word).startIndex;
  }
  const auto glyph = glyphInfoAtCluster(info.font, buffer, cluster);
  if (!glyph) return std::nullopt;
  return runtime::ContinuationGlyphState{glyph->codepoint, info.layout->glyphParameters(*glyph, 0, 0)};
}

}  // namespace

bool PoolShaper::canResume(const runtime::StageOpportunity& opportunity) const {
  for (const auto& [site, expected] : opportunity.expectedGlyphs) {
    const auto current = continuationGlyphState(text, info, opportunity.candidate.wordIndex, site);
    if (!current || current->codepoint != expected.codepoint) return false;
    // Adjacent connections share a glyph, but own different axes. A baseline
    // righttatweel must not invalidate this site's accepted lefttatweel.
    for (const auto& parameter : opportunity.candidate.parameters) {
      if (parameter.site != site) continue;
      const auto axis = info.catalog->attributeAxes.at(parameter.attribute);
      if (axis != NoGlyphAxis && current->parameters.value(axis) != expected.parameters.value(axis)) return false;
    }
  }
  for (std::size_t index = 0; index < opportunity.candidate.parameters.size(); ++index) {
    const auto& parameter = opportunity.candidate.parameters[index];
    const auto found = info.fontFeatures.find(parameter.site);
    if (found == info.fontFeatures.end() || std::none_of(found->second.begin(), found->second.end(), [&](const auto& value) { return value.name == info.catalog->attributes.at(parameter.attribute) && value.value == opportunity.expectedAttributes.at(index); })) return false;
  }
  // Reuse the original rule, but recognize its current prepared glyphs.
  std::vector<std::uint64_t> facts;
  for (const auto& slot : opportunity.candidate.context) {
    const auto glyph = continuationGlyphState(text, info, opportunity.candidate.wordIndex, slot.indexInLine);
    if (!glyph) return false;
    const auto name = info.layout->recognitionGlyphName(info.font, glyph->codepoint);
    facts.push_back(glyphFacts({.glyphName = name, .sourceCharacter = text.lineText.at(slot.indexInLine), .firstInSubword = slot.baseIndex == 0, .lastInSubword = slot.baseIndex == opportunity.candidate.context.back().baseIndex}, *info.catalog));
  }
  const auto matches = info.catalog->dfa->match(facts);
  return std::any_of(matches.begin(), matches.end(), [&](const auto& match) { return match.ruleId == opportunity.candidate.rule && match.first == static_cast<std::size_t>(opportunity.candidate.matchOffset); });
}

std::optional<runtime::StageOpportunity> PoolShaper::capture(const JustificationCandidate& fullCandidate) const {
  runtime::StageOpportunity saved{fullCandidate, {}, {}};
  // The next stage will measure its own endpoints against the accepted word.
  saved.candidate.minimumWidthDelta.reset();
  saved.candidate.maximumWidthDelta.reset();
  for (const auto& parameter : fullCandidate.parameters) {
    const auto glyph = continuationGlyphState(text, info, fullCandidate.wordIndex, parameter.site);
    if (!glyph) return std::nullopt;
    saved.expectedGlyphs.insert_or_assign(parameter.site, *glyph);
    const auto found = info.fontFeatures.find(parameter.site);
    if (found == info.fontFeatures.end()) return std::nullopt;
    const auto attribute = std::find_if(found->second.begin(), found->second.end(), [&](const auto& value) { return value.name == info.catalog->attributes.at(parameter.attribute); });
    if (attribute == found->second.end()) return std::nullopt;
    saved.expectedAttributes.push_back(attribute->value);
  }
  return saved;
}

bool PoolShaper::measure(JustificationCandidate& candidate, CandidateWidthMode mode) const {
  FeatureStagingBackend backend(text, info, *info.catalog, mode);
  return measureJustificationCandidate(candidate, backend);
}

bool PoolShaper::supportsBaseline(int site, GlyphAxisId axis, double maximum) const {
  const auto glyph = glyphStateAtSite(info, info.fontFeatures, info.substitutions, site);
  if (!glyph || glyph->parameters.value(axis) != 0) return false;
  const auto limit = info.layout->glyphParameterMaximum(glyph->codepoint, axis);
  return limit && *limit >= maximum;
}

// Shape whole words. Independent deltas cannot account for both sides of
// a shared glyph changing together. Only install the buffers of a fitting trial.
double PoolShaper::applyBaseline(const FeatureMap& endpoints, const std::set<int>& words, double available, unsigned quantization) const {
  vector<ShapingBuffer> buffers(text.wordInfos.size());
  vector<double> widths(text.wordInfos.size());
  FeatureMap baseline;
  double delta = 0;
  const double ratio = fitBaselineRatio(available, quantization, [&](double scale) {
    baseline = info.baselineFeatures;
    for (const auto& [site, values] : endpoints) {
      for (auto value : values) {
        value.value *= scale;
        baseline[site].push_back(std::move(value));
      }
    }
    delta = 0;
    for (const auto word : words) {
      widths[word] = getWordWidth(text.wordInfos[word], info.fontFeatures, info.font, &buffers[word],
                                  info.layout, info.globalFeatures, info.substitutions, baseline);
      const double growth = widths[word] - acceptedWordWidth(text, info, word);
      if (growth < 0) return 0.0;
      delta += growth;
    }
    return delta;
  });
  if (ratio > 0) {
    info.baselineFeatures = std::move(baseline);
    info.textLineWidth += delta;
    info.acceptedWordBuffers.resize(text.wordInfos.size());
    for (const auto word : words) {
      info.layoutResult[word].acceptedWidth = widths[word];
      info.acceptedWordBuffers[word] = std::move(buffers[word]);
    }
    info.declPolicyState.currentGlyphs.clear();
  }
  return ratio;
}

bool applyDeclPolicyStage(const LineTextInfo& lineTextInfo, JustInfo& justInfo, std::span<const PolicyPhase> phases, unsigned parameterQuantization, CandidateWidthMode candidateWidth, std::string_view retainedStage, StageContinuation continuation) {
  if (justInfo.declPolicyState.stopped) return true;
  if (justInfo.catalog == nullptr) {
    throw std::runtime_error("declarative-policy justification requires table(justdfa)");
  }
  if (!usesSourceSlots(candidateWidth) && justInfo.recognitionBuffer == nullptr) {
    throw std::runtime_error(
        "declarative-policy justification requires a prepared glyph buffer");
  }
  if (justInfo.layout == nullptr) {
    throw std::runtime_error(
        "declarative-policy justification requires a glyph-name provider");
  }
  if (continuation.mode != StageContinuation::Mode::None ||
      (!phases.empty() && phases.front().allocator != PolicyPhase::Allocator::FixedSteps)) {
    applyCandidatePool({lineTextInfo, justInfo}, phases, parameterQuantization, candidateWidth, retainedStage, continuation);
    return false;
  }
  const bool source = usesSourceSlots(candidateWidth);
  const bool initial = justInfo.declPolicyState.currentGlyphs.empty();
  vector<BaseLocation> locations;
  if (initial || !source) locations = prepareBaseLocations(lineTextInfo);
  vector<FixedSlotGlyphInput> glyphs;
  if (initial)
    glyphs = source ? sourceGlyphs(lineTextInfo, justInfo, locations) : shapedGlyphs(lineTextInfo, justInfo, locations);
  const auto recognizeAcceptedWord = [&](int wordIndex) {
    return shapedGlyphs(lineTextInfo, justInfo, locations, wordIndex);
  };
  const DeclPolicyJustifier policyEngine(*justInfo.catalog);
  return policyEngine.applyStage(
      lineTextInfo.wordInfos.size(), glyphs, phases, justInfo.declPolicyState,
      [&](const FixedSlotActionSite& site) {
        FeatureStagingBackend backend(lineTextInfo, justInfo, *justInfo.catalog, source ? candidateWidth : CandidateWidthMode::FullShape);
        return evaluateJustificationAction(
            *justInfo.catalog,
            justInfo.catalog->actionDefinitions[site.definition],
            site.context, site.matchOffset, site.anchorSlot, site.wordIndex,
            backend);
      },
      recognizeAcceptedWord, candidateWidth, [&] { return justInfo.desiredWidth - justInfo.textLineWidth; });
}

}  // namespace digitalkhatt::justify::decl
