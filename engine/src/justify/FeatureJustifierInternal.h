#pragma once

// Types shared between the feature justifier and the declarative policy that
// runs on top of it.  Internal to src/justify: nothing here is part of the
// library's public interface.

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <hb.h>

#include <digitalkhatt/core/digitalkahtt_types.h>
#include <digitalkhatt/justify/FeatureJustifier.h>
#include <digitalkhatt/justify/declpolicy/DeclPolicyJustifier.h>
#include <digitalkhatt/justify/declpolicy/JustificationCatalog.h>
#include <digitalkhatt/justify/declpolicy/JustificationCandidate.h>

namespace digitalkhatt::justify::runtime {

using digitalkhatt::TextString;

struct ShapingBufferDeleter {
  void operator()(hb_buffer_t* buffer) const { hb_buffer_destroy(buffer); }
};
using ShapingBuffer = std::unique_ptr<hb_buffer_t, ShapingBufferDeleter>;

enum class SpaceType {
  Simple = 1,
  Aya,
};

enum class StretchType {
  None = 0,
  Beh = 1,
  FinaAscendant = 2,
  OtherKashidas = 3,
  Kaf = 4,
  SecondKashidaNotSameSubWord = 5,
  SecondKashidaSameSubWord = 6,
  BehNonGreedy = 7,
};

enum class AppliedResult {
  NoChange,
  Positive,
  Overflow,
  Forbiden,
};

struct SubWordCharIndex {
  int subWordIndex;
  int characterIndexInSubWord;
};

struct LayoutResult {
  // A word that never reaches a width trial needs no independent shape.
  std::optional<double> acceptedWidth;
  std::map<StretchType, SubWordCharIndex> appliedKashidas;
};

struct StretchWindow {
  int startIndex;
  int endIndex;  // Exclusive.
  std::optional<double> acceptedWidth;
};

struct SubWordInfo {
  std::vector<int> baseIndexes;
  TextString baseText;
};

struct WordInfo {
  TextString text;
  TextString baseText;
  int startIndex;
  int endIndex;
  std::vector<int> baseIndexes;
  std::vector<SubWordInfo> subwords = {{}};
};

struct LineTextInfo {
  TextString lineText;
  std::vector<int> ayaSpaceIndexes;
  std::vector<int> simpleSpaceIndexes;
  std::map<int, SpaceType> spaces;
  std::vector<WordInfo> wordInfos;
};

struct TextFontFeatures {
  std::string name;
  // OpenType feature values are integral. Native glyph parameters retain the
  // fractional values produced by proportional justification.
  double value;
  GlyphAxisId axis = NoGlyphAxis;
  bool additive = false;
  bool operator==(const TextFontFeatures&) const = default;
};

using FeatureMap = std::map<int, std::vector<TextFontFeatures>>;
using SubstitutionMap = std::map<int, hb_codepoint_t>;

struct JustResultByLine {
#ifdef DIGITALKHATT_ENABLE_LEGACY_JUSTIFIERS
  float sclxAxis = 0;
#endif
  std::vector<TextFontFeatures> globalFeatures = {};
  /* FontFeatures by character index in the line */
  FeatureMap fontFeatures = {};
  // Direct glyph replacements selected by native justification actions.
  // Native parameters remain in fontFeatures and compose with these glyphs.
  SubstitutionMap substitutions = {};
  double simpleSpacing;
  double ayaSpacing;
  double xScale;
  bool preserveShapedSpaces = false;
  // For XScale, fit the final advances instead of the measurement pass.
  bool fitRenderedWidth = false;
  // A value asks the renderer to fit equal spaces using the final shaped advances.
  std::optional<int> minimumStretchSpacing;
  // Chosen recipe, independent of later widths and spacing adjustments.
  LineJustificationOperation operation = LineJustificationOperation::None;
  double addedSpaceAfterShrink = 0.0;
};

struct ContinuationGlyphState {
  hb_codepoint_t codepoint;
  GlyphParameters parameters;
  bool operator==(const ContinuationGlyphState&) const = default;
};

struct StageOpportunity {
  JustificationCandidate candidate;
  std::map<int, ContinuationGlyphState> expectedGlyphs;
  // Accepted assignment values, aligned with candidate.parameters. Unrelated
  // axes on a shared glyph may change without taking over this opportunity.
  std::vector<double> expectedAttributes;
};

struct PageShapePlans;

struct JustInfo {
  FeatureMap fontFeatures = {};
  // Initial connection spacing is a separate layer, not an accepted action.
  // Reads/guards observe fontFeatures; shaping applies these defaults first.
  FeatureMap baselineFeatures = {};
  SubstitutionMap substitutions = {};
  std::vector<TextFontFeatures> globalFeatures;
  double desiredWidth;
  double textLineWidth;
  double initialLineWidth = 0;
  std::vector<LayoutResult> layoutResult;
  // Feature stretching includes the neighboring bases and their marks in each measurement.
  std::vector<StretchWindow> stretchWindows;
  // Scratch space for one line. No trial glyphs or features survive a new measurement.
  ShapingBuffer stretchBuffer;
  std::vector<hb_feature_t> stretchFeatures;
  PageShapePlans* stretchPlans = nullptr;
  hb_font_t* font;
  const FeatureJustificationLayout* layout = nullptr;
  const CompiledJustificationCatalog* catalog = nullptr;
  int lineIndex = -1;
  hb_buffer_t* recognitionBuffer = nullptr;
  // Last accepted measurement per word, with word-relative clusters. Used
  // only for recognition; GSUB still replays from the original text in order.
  std::vector<ShapingBuffer> acceptedWordBuffers;
  // GSUB state without external native assignments, plus contextual feature
  // parameter probes. Pure native changes reuse these buffers across candidates.
  ShapingBuffer nativeBaseline;
  std::map<std::string, std::map<int, GlyphParameters>> featureParameterDeltas;
  DeclPolicyExecutionState declPolicyState;
  // Per-line accepted opportunities, keyed by the reusable stage name.
  // Populated only for stages referenced by a continuation in this line recipe.
  // Ordinary invocations retain ownership without changing their allocation.
  std::map<std::string, std::vector<StageOpportunity>> stageOpportunities;
  // Per character index: bit 2*i when the glyph there is in attachment i's
  // find set, bit 2*i+1 when it is in its skip set.  Empty when no attachment
  // matches glyphs.
  std::vector<std::uint64_t> attachmentGlyphs;
};

// Measures a proposed change on the word or its stretch window and applies
// it if the width change fits. Declarative policies can also retain the
// accepted word's glyphs for recognition on their next pass.
// Defined in JustificationShaping.cpp.
AppliedResult tryApplyFeatures(
    int wordIndex, const LineTextInfo& lineTextInfo, JustInfo& justInfo,
    const FeatureMap& newFeatures,
    bool retainGlyphs = false,
    const SubstitutionMap* newSubstitutions = nullptr,
    bool shrinking = false);

}  // namespace digitalkhatt::justify::runtime
