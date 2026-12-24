#pragma once

// Line analysis, shaping and measurement shared by the feature justifier and
// the DeclPolicy justifier. These are the parts that have nothing to do with
// which justification policy is running: they split a line into words and
// subwords, shape it, measure it, and turn a finished justification result
// into a laid-out line.

#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <hb.h>

#include "FeatureJustifierInternal.h"

namespace digitalkhatt::justify::runtime {

inline constexpr int kFontSize = 1000;

inline bool contains(std::u16string_view text, char16_t character) {
  return text.find(character) != std::u16string_view::npos;
}

// "sk01" .. "sk20": the shrink features, applied whole-line in order.
inline constexpr int kShrinkFeatureCount = 20;
std::string shrinkFeatureName(int index);
bool isShrinkFeature(std::string_view tag);
bool hasShrinkFeatures(hb_face_t* face);
std::vector<StretchWindow> stretchWindows(const std::vector<WordInfo>& words);

// Reuse plans for contextual trials on one page. The page owns the font
// and outlives these references. No text, assignments or widths are cached.
struct PageShapePlans {
  struct Destroy {
    void operator()(hb_shape_plan_t* plan) const { hb_shape_plan_destroy(plan); }
  };
  using Plan = std::unique_ptr<hb_shape_plan_t, Destroy>;
  using Key = std::vector<hb_feature_t>;
  struct Less {
    bool operator()(const Key& a, const Key& b) const;
  };

  Plan& slot(hb_font_t* font, const Key& key);

 private:
  hb_font_t* font_ = nullptr;
  unsigned serial_ = 0;
  std::map<Key, Plan, Less> plans_;
};

// Splits the line into words at spaces and words into joining subwords,
// recording where the bases are.  Every policy addresses glyphs through the
// indexes this produces. Word tokens classify a verse by its first character
// and end a joining run after a standalone hamza, as in tokenized text.
LineTextInfo analyzeLineForJust(TextString lineText, bool wordTokens = false);

struct GlyphParameterAssignment {
  unsigned cluster;
  GlyphAxisId axis;
  double value;
  hb_codepoint_t substitute = static_cast<hb_codepoint_t>(-1);
  bool additive = false;
};

// The caller owns the returned HarfBuzz buffer.
hb_buffer_t* shape(TextView text, hb_font_t* font, std::span<const hb_feature_t> features,
                    const FeatureJustificationLayout* layout = nullptr,
                    const std::vector<GlyphParameterAssignment>& parameters = {},
                    bool dependentMarks = true, LineJustificationOperation operation = LineJustificationOperation::None);
// Width measurement and glyph recognition use the provider's feature exclusions.
// Final shaping always uses the full feature set.
ShapingBuffer shapeForMeasurement(TextView text, hb_font_t* font, std::vector<hb_feature_t> features,
                                  const FeatureJustificationLayout* layout = nullptr,
                                  const std::vector<GlyphParameterAssignment>& parameters = {});
double getBufferWidth(hb_buffer_t* buffer);
double getWidth(TextView text, hb_font_t* font, std::vector<hb_feature_t> features,
                const FeatureJustificationLayout* layout = nullptr);
double acceptedWordWidth(const LineTextInfo& line, JustInfo& info, int wordIndex);
// shapedWord optionally receives the measurement buffer; this avoids
// reshaping solely to recognize an accepted candidate.
double getWordWidth(const WordInfo& word, const FeatureMap& assigned, hb_font_t* font,
                    ShapingBuffer* shapedWord = nullptr, const FeatureJustificationLayout* layout = nullptr,
                    std::span<const TextFontFeatures> globals = {}, const SubstitutionMap& substitutions = {},
                    const FeatureMap& baseline = {});

FeatureMap resolvedJustificationFeatures(const JustInfo& info);
double measureLineWidth(TextView text, const JustInfo& info, std::span<const TextFontFeatures> globals);

// Probe the GSUB result before applying native axis assignments.
ShapingBuffer shapeParameterProbe(const LineTextInfo& text, const JustInfo& info, std::string_view probe = {});

// font must use scale 1; fontScale is the whole-line rendering transform.
LineLayoutInfo shapeLine(FeatureJustificationLayout& layout, int lineWidth,
                         const LineTextInfo& lineTextInfo,
                         const JustResultByLine& justResult, bool tajweedColor,
                         double fontScale, hb_font_t* font,
                         int& currentyPos,
                         digitalkhatt::TajweedMap& tajweedResult);

}  // namespace digitalkhatt::justify::runtime
