#include "JustificationShaping.h"
#include <digitalkhatt/justify/declpolicy/DependentMarkWidth.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <iomanip>
#include <limits>
#include <sstream>
#include <tuple>
#include <utility>

#include "hb-buffer.hh"
#include "hb-font.hh"
#include <hb-ot.h>

namespace digitalkhatt::justify::runtime {
namespace {

using std::vector;

constexpr TextView rightNoJoinLetters = u"آاٱأإدذرزوؤءة";
constexpr TextView dualJoinLetters = u"بتثجحخسشصضطظعغفقكلمنهيئى";

const hb_segment_properties_t savedprops{
    HB_DIRECTION_RTL,
    HB_SCRIPT_ARABIC,
    hb_language_from_string("ar", strlen("ar")),
    0,
    0};
const std::map<std::string, std::uint32_t> tajweedNameToColor = {
    {"green", 0x00A650FF}, {"tafkim", 0x006694FF}, {"lgray", 0xB4B4B4FF}, {"lkalkala", 0x00ADEFFF}, {"red1", 0xC38A08FF}, {"red2", 0xF47216FF}, {"red3", 0xEC008CFF}, {"red4", 0x8C0000FF}};
}  // namespace

std::string shrinkFeatureName(int index) {
  std::ostringstream stream;
  stream << "sk" << std::setw(2) << std::setfill('0') << index;
  return stream.str();
}

bool isShrinkFeature(std::string_view tag) {
  if (tag.size() != 4 || !tag.starts_with("sk") || tag[2] < '0' || tag[2] > '9' || tag[3] < '0' || tag[3] > '9') return false;
  const int index = 10 * (tag[2] - '0') + (tag[3] - '0');
  return index >= 1 && index <= kShrinkFeatureCount;
}

bool hasShrinkFeatures(hb_face_t* face) {
  // Fonts at different scales share the face. Reloading the features creates
  // a new face, so its answer cannot be inherited from the previous layout.
  static hb_user_data_key_t key{};
  static bool present = true, absent = false;
  if (auto* cached = hb_face_get_user_data(face, &key))
    return *static_cast<const bool*>(cached);

  for (hb_tag_t table : {HB_OT_TAG_GSUB, HB_OT_TAG_GPOS}) {
    unsigned count = hb_ot_layout_table_get_feature_tags(face, table, 0, nullptr, nullptr);
    if (!count) continue;
    vector<hb_tag_t> tags(count);
    hb_ot_layout_table_get_feature_tags(face, table, 0, &count, tags.data());
    for (const auto tag : tags) {
      char name[4];
      hb_tag_to_string(tag, name);
      if (isShrinkFeature({name, sizeof(name)})) {
        hb_face_set_user_data(face, &key, &present, nullptr, false);
        return true;
      }
    }
  }
  hb_face_set_user_data(face, &key, &absent, nullptr, false);
  return false;
}

LineTextInfo analyzeLineForJust(TextString text, bool wordTokens) {
  LineTextInfo lineTextInfo{.lineText = std::move(text)};
  const auto& lineText = lineTextInfo.lineText;
  lineTextInfo.wordInfos.push_back({});
  WordInfo* currentWord = &lineTextInfo.wordInfos.back();
  currentWord->startIndex = 0;
  currentWord->endIndex = -1;

  for (int i = 0; i < static_cast<int>(lineText.size()); i++) {
    char16_t qchar = lineText.at(i);
    if (qchar == ' ') {
      // A verse token can end with a pause sign after its digits.
      const bool afterVerse = wordTokens ? currentWord->startIndex < i && lineText[currentWord->startIndex] == 0x06DD
                                         : i > 0 && lineText.at(i - 1) >= 0x0660 && lineText.at(i - 1) <= 0x0669;
      if (afterVerse || (i + 1 < static_cast<int>(lineText.size()) && lineText.at(i + 1) == 0x06DD)) {
        lineTextInfo.ayaSpaceIndexes.push_back(i);
        lineTextInfo.spaces.insert({i, SpaceType::Aya});
      } else {
        lineTextInfo.simpleSpaceIndexes.push_back(i);
        lineTextInfo.spaces.insert({i, SpaceType::Simple});
      }
      lineTextInfo.wordInfos.push_back({});
      currentWord = &lineTextInfo.wordInfos.back();
      currentWord->startIndex = i + 1;
      currentWord->endIndex = i;
    } else {
      currentWord->text += qchar;
      const bool endsJoin = contains(rightNoJoinLetters, qchar);
      if (endsJoin || contains(dualJoinLetters, qchar)) {
        currentWord->baseText += qchar;
        currentWord->baseIndexes.push_back(i - currentWord->startIndex);
        // In tokenized text hamza terminates the run. In continuous text
        // the historical analyzer starts a new run at hamza instead.
        if (!wordTokens && qchar == U'ء') {
          currentWord->subwords.push_back({.baseIndexes = {}, .baseText = u""});
        }
        auto& subWord = currentWord->subwords.back();
        subWord.baseText += qchar;
        subWord.baseIndexes.push_back(i - currentWord->startIndex);
        if (i < static_cast<int>(lineText.size()) - 1 && (wordTokens || qchar != U'ء') && endsJoin) {
          currentWord->subwords.push_back({.baseIndexes = {}, .baseText = u""});
        }
      }
      currentWord->endIndex++;
    }
  }

  return lineTextInfo;
}

static void substituteAttachment(hb_glyph_info_t& mark, GlyphAxisId changedAxis, const FeatureJustificationLayout& layout, std::span<const ResolvedAttachmentSubstitution> substitutions) {
  for (const auto& substitution : substitutions) {
    if (substitution.axis != changedAxis || !substitution.matches(mark.codepoint)) continue;
    mark.codepoint = substitution.select(layout.glyphParameters(mark, 0, 0));
    break;
  }
}

// Attachments are resolved in logical character order, not buffer order (RTL
// and mark reordering may reverse it). Stop at an undeclared intervening glyph;
// never borrow a Fatha from the next base or across a word boundary.
static void applyAttachments(std::u16string_view text, hb_font_t* font, hb_buffer_t* buffer, const vector<hb_codepoint_t>& originals, const vector<GlyphParameters>& baselineParameters, const FeatureJustificationLayout& layout, LineJustificationOperation operation) {
  const auto* catalog = layout.justificationCatalog();
  if (!catalog) return;
  const auto substitutions = layout.attachmentSubstitutions();
  vector<int> nextBases;
  if (std::any_of(catalog->attachments.begin(), catalog->attachments.end(), [&](const auto& attachment) { return attachment.appliesDuring(operation) && !attachment.growthConnection.empty(); })) {
    // Arabic GSUB is still in logical order here; HB reverses RTL glyphs
    // after GPOS. Use adjacency, not cluster sorting, so GSUB splits with
    // equal clusters retain their order. Marks/format controls are skipped.
    // Reuse the policy's joining-subword analysis: a neighboring base in the
    // same word is not necessarily joined (e.g. a base following Reh/Waw).
    vector<int> subwords(text.size(), -1);
    const auto analyzed = analyzeLineForJust(TextString(text));
    int subwordId = 0;
    for (const auto& word : analyzed.wordInfos) {
      for (const auto& subword : word.subwords) {
        for (const auto position : subword.baseIndexes) subwords[word.startIndex + position] = subwordId;
        ++subwordId;
      }
    }
    nextBases.resize(buffer->len, -1);
    int next = -1;
    for (unsigned index = buffer->len; index-- > 0;) {
      const auto& glyph = buffer->info[index];
      const auto character = glyph.cluster < text.size() ? text[glyph.cluster] : 0;
      const auto category = hb_unicode_general_category(hb_buffer_get_unicode_funcs(buffer), character);
      if (category == HB_UNICODE_GENERAL_CATEGORY_SPACE_SEPARATOR || category == HB_UNICODE_GENERAL_CATEGORY_LINE_SEPARATOR || category == HB_UNICODE_GENERAL_CATEGORY_PARAGRAPH_SEPARATOR || category == HB_UNICODE_GENERAL_CATEGORY_CONTROL || character == 0x200C || character == 0x06DD) { next = -1; continue; }
      if (hb_ot_layout_get_glyph_class(hb_font_get_face(font), glyph.codepoint) == HB_OT_LAYOUT_GLYPH_CLASS_MARK || category == HB_UNICODE_GENERAL_CATEGORY_FORMAT || character == 0x034F) continue;
      if (next >= 0 && glyph.cluster < subwords.size() && buffer->info[next].cluster < subwords.size() && subwords[glyph.cluster] >= 0 && subwords[glyph.cluster] == subwords[buffer->info[next].cluster]) nextBases[index] = next;
      next = static_cast<int>(index);
    }
  }
  for (unsigned base = 0; base < buffer->len; ++base) {
    auto& info = buffer->info[base];
    // A contextual GSUB extension is not a justification response. Keep its
    // original identity unless an attachment actually changes its width axis.
    if (hb_ot_layout_get_glyph_class(hb_font_get_face(font), info.codepoint) == HB_OT_LAYOUT_GLYPH_CLASS_MARK) continue;
    const auto parameters = layout.glyphParameters(info, 0, 0);
    const auto baseName = layout.recognitionGlyphName(font, info.codepoint);
    for (const auto& attachment : catalog->attachments) {
      if (!attachment.appliesDuring(operation)) continue;
      if (attachment.widthAxis == NoGlyphAxis && attachment.responses.empty()) continue;
      if (!attachment.excludeMarkGlyphNames.empty()) {
        bool excluded = false;
        // The blocker may be after Fatha/Shadda or several format controls:
        // inspect this base's entire mark run, not only attachment.within.
        for (unsigned index = base + 1; index < buffer->len; ++index) {
          const auto& mark = buffer->info[index];
          if (hb_ot_layout_get_glyph_class(hb_font_get_face(font), mark.codepoint) != HB_OT_LAYOUT_GLYPH_CLASS_MARK) {
            const auto character = mark.cluster < text.size() ? text[mark.cluster] : 0;
            if (character == 0x034F || hb_unicode_general_category(hb_buffer_get_unicode_funcs(buffer), character) == HB_UNICODE_GENERAL_CATEGORY_FORMAT) continue;
            break;
          }
          const auto name = layout.recognitionGlyphName(font, mark.codepoint);
          if (std::binary_search(attachment.excludeMarkGlyphNames.begin(), attachment.excludeMarkGlyphNames.end(), name)) { excluded = true; break; }
        }
        if (excluded) continue;
      }
      const JustMarkResponse* response = nullptr;
      for (const auto& candidate : attachment.responses)
        if (std::binary_search(candidate.glyphNames.begin(), candidate.glyphNames.end(), baseName)) { response = &candidate; break; }
      if (response && response->mode == MarkResponseMode::Keep) continue;
      const bool direct = response && response->mode == MarkResponseMode::Parameter;
      if (!direct && attachment.widthAxis == NoGlyphAxis) continue;
      const bool absolute = response && response->mode == MarkResponseMode::WidthRatio;
      if (!direct && !absolute && parameters.isDefault() && info.codepoint == originals[base]) continue;
      std::optional<double> growth;
      if (!direct) {
        if (!response && !attachment.growthConnection.empty()) {
          const auto next = nextBases[base];
          const auto nextParameters = next >= 0 ? layout.glyphParameters(buffer->info[next], 0, 0) : GlyphParameters{};
          growth = dependentMarkConnectionWidthGrowth(parameters, attachment.growthConnection[0], next >= 0 ? &nextParameters : nullptr, attachment.growthConnection[1],
            [&](const auto& measured) { return layout.glyphInkWidth(info.codepoint, measured); },
            [&](const auto& measured) -> std::optional<double> { return next >= 0 ? layout.glyphInkWidth(buffer->info[next].codepoint, measured) : std::nullopt; }, baselineParameters[base], next >= 0 ? &baselineParameters[next] : nullptr);
          if (!growth || *growth <= 0) continue;
        } else if (!response && !attachment.growthAxes.empty()) {
          growth = dependentMarkAxisWidthGrowth(parameters, attachment.growthAxes, [&](const auto& measured) { return layout.glyphInkWidth(info.codepoint, measured); }, baselineParameters[base]);
          if (!growth || *growth <= 0) continue;
        } else {
          const auto natural = layout.glyphDesignWidth(originals[base], baselineParameters[base]);
          const auto current = layout.glyphDesignWidth(info.codepoint, parameters);
          if (!natural || !current || (!absolute && *current <= *natural)) continue;
          growth = *current - *natural;
        }
      }
      for (unsigned offset = 1; offset <= unsigned(attachment.within) && info.cluster + offset < text.size(); ++offset) {
        const auto cluster = info.cluster + offset;
        hb_glyph_info_t* mark = nullptr;
        bool skip = false;
        for (unsigned index = 0; index < buffer->len; ++index) {
          auto& candidate = buffer->info[index];
          if (candidate.cluster != cluster) continue;
          const auto name = layout.recognitionGlyphName(font, candidate.codepoint);
          const auto character = int(text[cluster]);
          const bool found = attachment.matchesFindGlyphs() ? std::binary_search(attachment.findGlyphNames.begin(), attachment.findGlyphNames.end(), name) : std::find(attachment.find.begin(), attachment.find.end(), character) != attachment.find.end();
          if (found && hb_ot_layout_get_glyph_class(hb_font_get_face(font), candidate.codepoint) == HB_OT_LAYOUT_GLYPH_CLASS_MARK) mark = &candidate;
          const bool matchesSkip = attachment.matchesSkipGlyphs() ? std::binary_search(attachment.skipGlyphNames.begin(), attachment.skipGlyphNames.end(), name) : std::find(attachment.skip.begin(), attachment.skip.end(), character) != attachment.skip.end();
          skip |= matchesSkip;
        }
        if (!mark) { if (skip) continue; break; }
        const auto axis = direct ? response->parameterAxis : attachment.widthAxis;
        std::optional<double> value;
        if (direct) {
          // Absolute assignment: preserve the other axes and existing GPOS
          // ownership. No base-width measurement, inversion or quantization.
          value = response->parameterValue;
        } else {
          auto markParameters = layout.glyphParameters(*mark, 0, 0);
          markParameters.set(axis, 0);
          const auto markNatural = layout.glyphDesignWidth(mark->codepoint, markParameters);
          const auto maximum = layout.glyphParameterMaximum(mark->codepoint, axis);
          if (!markNatural || !maximum) break;
          const double ratio = response ? response->ratio : attachment.gain;
          double target = *markNatural + ratio * *growth;
          if (absolute) {
            const auto baseInkWidth = layout.glyphInkWidth(info.codepoint, parameters);
            if (!baseInkWidth) break;
            target = ratio * *baseInkWidth;
          }
          target = std::min(attachment.maximumWidth, target);
          value = dependentMarkWidthParameter(target, *maximum, attachment.widthGrid, [&](double parameter) {
            auto measured = markParameters;
            measured.set(axis, parameter);
            return layout.glyphDesignWidth(mark->codepoint, measured);
          });
        }
        if (value && attachment.followingGrowthScale != 1 && !attachment.followingMarkGlyphNames.empty()) {
          // Follow source clusters, not visual buffer order. Format controls
          // do not break attachment; another letter or mark does.
          auto following = mark->cluster + 1;
          while (following < text.size() && (text[following] == 0x034F || hb_unicode_general_category(hb_buffer_get_unicode_funcs(buffer), text[following]) == HB_UNICODE_GENERAL_CATEGORY_FORMAT)) ++following;
          bool matches = false;
          for (unsigned i = 0; i < buffer->len && following < text.size(); ++i) {
            const auto& candidate = buffer->info[i];
            if (candidate.cluster != following || hb_ot_layout_get_glyph_class(hb_font_get_face(font), candidate.codepoint) != HB_OT_LAYOUT_GLYPH_CLASS_MARK) continue;
            const auto name = layout.recognitionGlyphName(font, candidate.codepoint);
            matches |= std::binary_search(attachment.followingMarkGlyphNames.begin(), attachment.followingMarkGlyphNames.end(), name);
          }
          if (matches) {
            const auto& baseline = baselineParameters[mark - buffer->info];
            auto proposed = layout.glyphParameters(*mark, 0, 0);
            proposed.set(axis, *value);
            const auto originalWidth = layout.glyphDesignWidth(mark->codepoint, baseline);
            const auto proposedWidth = layout.glyphDesignWidth(mark->codepoint, proposed);
            const auto maximum = layout.glyphParameterMaximum(mark->codepoint, axis);
            if (originalWidth && proposedWidth && maximum) {
              const double target = *originalWidth + attachment.followingGrowthScale * std::max(0.0, *proposedWidth - *originalWidth);
              if (target <= *originalWidth) value = baseline.value(axis);
              else {
                value = dependentMarkWidthParameter(target, *maximum, attachment.widthGrid, [&](double parameter) {
                  auto measured = proposed;
                  measured.set(axis, parameter);
                  return layout.glyphDesignWidth(mark->codepoint, measured);
                });
                if (value) *value = std::max(*value, baseline.value(axis));
              }
            }
          }
        }
        if (value) {
          const auto previousValue = layout.glyphParameters(*mark, 0, 0).value(axis);
          if (*value != previousValue) {
            if (!layout.setAttachmentParameter(*mark, axis, *value, baselineParameters[mark - buffer->info])) throw std::runtime_error("unsupported dependent mark parameter");
            substituteAttachment(*mark, axis, layout, substitutions);
          }
        }
        break;
      }
    }
  }
}

static bool isGlobal(const hb_feature_t& feature) {
  return feature.start == HB_FEATURE_GLOBAL_START && feature.end == HB_FEATURE_GLOBAL_END;
}

bool PageShapePlans::Less::operator()(const Key& a, const Key& b) const {
  // HarfBuzz plans distinguish global and local features. Local ranges
  // belong to the execution, so moving a feature does not need a new plan.
  const auto id = [](const hb_feature_t& f) { return std::tuple{f.tag, f.value, isGlobal(f)}; };
  return std::ranges::lexicographical_compare(a, b, {}, id, id);
}

PageShapePlans::Plan& PageShapePlans::slot(hb_font_t* font, const Key& key) {
  const auto serial = hb_font_get_serial(font);
  if (font_ != font || serial_ != serial) {
    plans_.clear();
    font_ = font;
    serial_ = serial;
  }
  return plans_[key];
}

static void shapeRange(hb_buffer_t* buffer, hb_font_t* font, TextView text, unsigned start, int length,
                       std::span<const hb_feature_t> features, PageShapePlans* plans = nullptr) {
  hb_buffer_set_segment_properties(buffer, &savedprops);
  hb_buffer_set_cluster_level(buffer, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
  // Supplying the source line preserves Arabic joining across a cut. Clusters
  // and feature ranges are relative to the source, including for an RTL run.
  hb_buffer_add_utf16(buffer, reinterpret_cast<const uint16_t*>(text.data()), static_cast<int>(text.size()), start, length);
  // The OpenType planner sorts by tag and sizes each mask for the
  // largest local value. Reuse plans across different assignments, but
  // always execute the original ranges, including overlapping ones.
  if (!plans && (features.size() < 2 || std::ranges::all_of(features, isGlobal))) {
    hb_shape(font, buffer, features.data(), features.size());
    return;
  }

  vector<hb_feature_t> key;
  key.reserve(features.size());
  for (const auto& feature : features) {
    auto it = std::lower_bound(key.begin(), key.end(), feature.tag,
        [](const hb_feature_t& entry, hb_tag_t tag) { return entry.tag < tag; });
    if (it == key.end() || it->tag != feature.tag) {
      key.insert(it, feature);
    } else if (isGlobal(*it) || isGlobal(feature)) {
      // Repeated global settings and local overrides are order-dependent.
      hb_shape(font, buffer, features.data(), features.size());
      return;
    } else {
      it->value = std::max(it->value, feature.value);
    }
  }
  PageShapePlans::Plan temporary;
  auto& plan = plans ? plans->slot(font, key) : temporary;
  if (!plan) {
    unsigned count = 0;
    const int* coords = hb_font_get_var_coords_normalized(font, &count);
    plan.reset(hb_shape_plan_create_cached2(hb_font_get_face(font), &savedprops, key.data(), key.size(), coords, count, nullptr));
  }
  hb_shape_plan_execute(plan.get(), font, buffer, features.data(), features.size());
}

hb_buffer_t* shape(TextView text, hb_font_t* font, std::span<const hb_feature_t> features, const FeatureJustificationLayout* layout, const vector<GlyphParameterAssignment>& parameters, bool dependentMarks, LineJustificationOperation operation) {
  ShapingBuffer owner(hb_buffer_create());
  auto* buffer = owner.get();

  // The fork's direct post-GSUB hook runs before advances and GPOS. Keep
  // native actions external without enabling diagnostic messages per lookup.
  struct ParameterContext {
    const FeatureJustificationLayout* layout;
    const vector<GlyphParameterAssignment>& parameters;
    std::u16string_view text;
    bool dependentMarks;
    LineJustificationOperation operation;
    bool applied = false;
    std::exception_ptr error;
  } context{layout, parameters, text, dependentMarks && layout && layout->dependentMarkStretchingEnabled(), operation};
  if (!parameters.empty() || context.dependentMarks) {
    const bool hasParameters = std::any_of(parameters.begin(), parameters.end(), [](const auto& parameter) { return parameter.axis != NoGlyphAxis; });
    if (hasParameters && (!layout || !layout->supportsGlyphParameters())) throw std::runtime_error("native justification parameters require a live layout provider");
    hb_buffer_set_post_gsub_func(buffer, [](hb_buffer_t* buffer, hb_font_t* font, void* data) {
      auto& context = *static_cast<ParameterContext*>(data);
      if (context.applied) return;
      context.applied = true;
      try {
        vector<hb_codepoint_t> originals;
        vector<GlyphParameters> baselineParameters;
        if (context.dependentMarks) {
          originals.reserve(buffer->len);
          baselineParameters.reserve(buffer->len);
          // Capture contextual GSUB deformation before applying native
          // justification. The reference keeps joined small Alef/Hamza and
          // before-Heh/Waw adjustments without charging them as kashida.
          for (unsigned index = 0; index < buffer->len; ++index) {
            originals.push_back(buffer->info[index].codepoint);
            baselineParameters.push_back(context.layout->glyphParameters(buffer->info[index], 0, 0));
          }
        }
        for (const auto& parameter : context.parameters) {
          hb_glyph_info_t* target = nullptr;
          for (unsigned i = 0; i < buffer->len; ++i) {
            auto& info = buffer->info[i];
            if (info.cluster != parameter.cluster || hb_ot_layout_get_glyph_class(hb_font_get_face(font), info.codepoint) == HB_OT_LAYOUT_GLYPH_CLASS_MARK) continue;
            target = &info;
            break;
          }
          // Prefer the base when a cluster contains both a base and marks.
          // An attachment target such as fatha normally owns a mark-only
          // character cluster, so fall back to that mark instead of silently
          // dropping its native parameter assignment.
          if (target == nullptr) {
            for (unsigned i = 0; i < buffer->len; ++i) {
              if (buffer->info[i].cluster == parameter.cluster) {
                target = &buffer->info[i];
                break;
              }
            }
          }
          if (target == nullptr) continue;
          if (parameter.substitute != static_cast<hb_codepoint_t>(-1)) target->codepoint = parameter.substitute;
          if (parameter.axis != NoGlyphAxis) {
            const auto previousParameters = context.layout->glyphParameters(*target, 0, 0);
            const auto previousValue = previousParameters.value(parameter.axis);
            const auto value = parameter.value + (parameter.additive ? previousValue : 0);
            const auto substitutions = context.layout->attachmentSubstitutions();
            const bool attachmentMark = hb_ot_layout_get_glyph_class(hb_font_get_face(font), target->codepoint) == HB_OT_LAYOUT_GLYPH_CLASS_MARK && std::any_of(substitutions.begin(), substitutions.end(), [&](const auto& substitution) { return substitution.axis == parameter.axis && substitution.matches(target->codepoint); });
            const auto& markBaseline = baselineParameters.empty() ? previousParameters : baselineParameters[target - buffer->info];
            const bool supported = attachmentMark && value != previousValue ? context.layout->setAttachmentParameter(*target, parameter.axis, value, markBaseline) : context.layout->setGlyphParameter(*target, parameter.axis, value);
            if (!supported) throw std::runtime_error("unsupported native glyph parameter slot");
            if (attachmentMark && (value != previousValue || parameter.substitute != static_cast<hb_codepoint_t>(-1))) substituteAttachment(*target, parameter.axis, *context.layout, substitutions);
          }
        }
        if (context.dependentMarks) applyAttachments(context.text, font, buffer, originals, baselineParameters, *context.layout, context.operation);
      } catch (...) { context.error = std::current_exception(); }
    }, &context, nullptr);
  }

  shapeRange(buffer, font, text, 0, static_cast<int>(text.size()), features);
  hb_buffer_set_post_gsub_func(buffer, nullptr, nullptr, nullptr);
  if (context.error) std::rethrow_exception(context.error);
  if ((!parameters.empty() || context.dependentMarks) && !context.applied) throw std::runtime_error("shaper did not provide the required post-GSUB parameter stage");
  return owner.release();
}
double getBufferWidth(hb_buffer_t* buffer) {
  unsigned int glyphCount = 0;
  const auto* glyphPositions =
      hb_buffer_get_glyph_positions(buffer, &glyphCount);
  double totalWidth = 0.0;
  for (unsigned int index = 0; index < glyphCount; ++index)
    totalWidth += glyphPositions[index].x_advance;
  return totalWidth;
}

// Borrow the policy list directly for plain measurements. For trials, append
// it last so the exclusions take precedence over trial features.
static std::span<const hb_feature_t> measurementFeatures(vector<hb_feature_t>& trial, const FeatureJustificationLayout* layout) {
  const auto disabled = layout ? layout->measurementFeatures() : std::span{kDefaultMeasurementFeatures};
  if (trial.empty()) return disabled;
  trial.insert(trial.end(), disabled.begin(), disabled.end());
  return trial;
}

ShapingBuffer shapeForMeasurement(TextView text, hb_font_t* font, vector<hb_feature_t> features, const FeatureJustificationLayout* layout, const vector<GlyphParameterAssignment>& parameters) {
  return ShapingBuffer(shape(text, font, measurementFeatures(features, layout), layout, parameters, false));
}

double getWidth(TextView text, hb_font_t* font, vector<hb_feature_t> features, const FeatureJustificationLayout* layout) {
  auto buffer = shapeForMeasurement(text, font, std::move(features), layout);
  return getBufferWidth(buffer.get());
}

namespace {

hb_feature_t characterFeature(const TextFontFeatures& feature, unsigned cluster) {
  return {hb_tag_from_string(feature.name.data(), feature.name.size()),
          static_cast<uint32_t>(feature.value), cluster, cluster + 1};
}

// All shaping paths replay global features and direct substitutions first.
// HarfBuzz sees character offsets relative to the text being shaped.
struct ShapingInputs {
  vector<hb_feature_t> features;
  vector<GlyphParameterAssignment> parameters;

  ShapingInputs(std::span<const TextFontFeatures> globals, const SubstitutionMap& substitutions,
                int start = 0, int end = std::numeric_limits<int>::max()) {
    features.reserve(globals.size());
    for (const auto& feature : globals)
      features.push_back({hb_tag_from_string(feature.name.data(), feature.name.size()),
                          static_cast<uint32_t>(feature.value), HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END});
    for (auto it = substitutions.lower_bound(start); it != substitutions.end() && it->first < end; ++it)
      parameters.push_back({static_cast<unsigned>(it->first - start), NoGlyphAxis, 0, it->second});
  }

  void add(unsigned cluster, const TextFontFeatures& feature) {
    if (feature.axis == NoGlyphAxis)
      features.push_back(characterFeature(feature, cluster));
    else
      parameters.push_back({.cluster = cluster, .axis = feature.axis, .value = feature.value, .additive = feature.additive});
  }
};

}  // namespace

ShapingBuffer shapeParameterProbe(const LineTextInfo& text, const JustInfo& info, std::string_view probe) {
  ShapingInputs inputs(info.globalFeatures, info.substitutions);
  for (const auto& [site, values] : info.fontFeatures)
    for (const auto& value : values)
      if (value.axis == NoGlyphAxis) inputs.add(site, value);
  if (!probe.empty())
    inputs.features.push_back({hb_tag_from_string(probe.data(), probe.size()), 1u, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END});
  return shapeForMeasurement(text.lineText, info.font, std::move(inputs.features), info.layout, inputs.parameters);
}

double measureLineWidth(TextView text, const JustInfo& info, std::span<const TextFontFeatures> globals) {
  // Replaying the whole line keeps contextual spacing between words.
  ShapingInputs inputs(globals, info.substitutions);
  const auto add = [&](const FeatureMap& assignments) {
    for (const auto& [site, values] : assignments)
      for (const auto& value : values) inputs.add(site, value);
  };
  if (info.baselineFeatures.empty()) add(info.fontFeatures);
  else add(resolvedJustificationFeatures(info));
  auto buffer = shapeForMeasurement(text, info.font, std::move(inputs.features), info.layout, inputs.parameters);
  return getBufferWidth(buffer.get());
}

double getWordWidth(const WordInfo& word, const FeatureMap& assigned, hb_font_t* font,
                    ShapingBuffer* shapedWord, const FeatureJustificationLayout* layout,
                    std::span<const TextFontFeatures> globals, const SubstitutionMap& substitutions,
                    const FeatureMap& baseline) {
  ShapingInputs inputs(globals, substitutions, word.startIndex, word.endIndex + 1);
  for (int site = word.startIndex; site <= word.endIndex; ++site) {
    const auto cluster = static_cast<unsigned>(site - word.startIndex);
    if (const auto seed = baseline.find(site); seed != baseline.end())
      for (const auto& value : seed->second) inputs.add(cluster, value);
    if (const auto current = assigned.find(site); current != assigned.end())
      for (const auto& value : current->second) inputs.add(cluster, value);
  }
  auto buffer = shapeForMeasurement(word.text, font, std::move(inputs.features), layout, inputs.parameters);
  const auto width = getBufferWidth(buffer.get());
  if (shapedWord) *shapedWord = std::move(buffer);
  return width;
}

double acceptedWordWidth(const LineTextInfo& line, JustInfo& info, int wordIndex) {
  auto& width = info.layoutResult.at(wordIndex).acceptedWidth;
  if (!width) {
    width = getWordWidth(line.wordInfos.at(wordIndex), info.fontFeatures, info.font, nullptr,
                         info.layout, info.globalFeatures, info.substitutions, info.baselineFeatures);
  }
  return *width;
}

static double stretchWidth(TextView line, const StretchWindow& window, JustInfo& info,
                           const FeatureMap& assigned) {
  auto& features = info.stretchFeatures;
  features.clear();
  for (auto it = assigned.lower_bound(window.startIndex); it != assigned.end() && it->first < window.endIndex; ++it)
    for (const auto& feature : it->second)
      features.push_back(characterFeature(feature, static_cast<unsigned>(it->first)));
  auto& buffer = info.stretchBuffer;
  if (buffer) hb_buffer_clear_contents(buffer.get());
  else buffer.reset(hb_buffer_create());
  shapeRange(buffer.get(), info.font, line, window.startIndex, window.endIndex - window.startIndex,
             measurementFeatures(features, info.layout), info.stretchPlans);
  return getBufferWidth(buffer.get());
}

std::vector<StretchWindow> stretchWindows(const std::vector<WordInfo>& words) {
  // The adjacent glyph can itself be a contextual alternate, e.g. feh before yeh.
  constexpr std::size_t neighborBases = 2;
  std::vector<StretchWindow> windows;
  windows.reserve(words.size());
  for (std::size_t i = 0; i < words.size(); ++i) {
    int start = words[i].startIndex;
    int end = words[i].endIndex + 1;
    if (i > 0) {
      const auto& previous = words[i - 1];
      const auto count = previous.baseIndexes.size();
      start = previous.startIndex + (count > neighborBases ? previous.baseIndexes[count - neighborBases] : 0);
    }
    if (i + 1 < words.size()) {
      const auto& next = words[i + 1];
      end = next.baseIndexes.size() > neighborBases ? next.startIndex + next.baseIndexes[neighborBases] : next.endIndex + 1;
    }
    windows.push_back({start, end, {}});
  }
  return windows;
}

AppliedResult tryApplyFeatures(int wordIndex, const LineTextInfo& lineTextInfo, JustInfo& justInfo, const FeatureMap& newFeatures,
                               bool retainGlyphs, const SubstitutionMap* newSubstitutions, bool shrinking) {
  const auto& wordInfo = lineTextInfo.wordInfos[wordIndex];
  auto& windows = justInfo.stretchWindows;
  auto* window = windows.empty() ? nullptr : &windows[wordIndex];
  ShapingBuffer candidate;
  const auto& substitutions = newSubstitutions == nullptr ? justInfo.substitutions : *newSubstitutions;
  double previousWidth;
  double newWidth;
  if (window) {
    if (!window->acceptedWidth)
      window->acceptedWidth = stretchWidth(lineTextInfo.lineText, *window, justInfo, justInfo.fontFeatures);
    previousWidth = *window->acceptedWidth;
    newWidth = stretchWidth(lineTextInfo.lineText, *window, justInfo, newFeatures);
  } else {
    previousWidth = acceptedWordWidth(lineTextInfo, justInfo, wordIndex);
    newWidth = getWordWidth(wordInfo, newFeatures, justInfo.font, retainGlyphs ? &candidate : nullptr, justInfo.layout, justInfo.globalFeatures, substitutions, justInfo.baselineFeatures);
  }
  const double diff = newWidth - previousWidth;
  const bool fits = shrinking
      ? diff < 0 && justInfo.textLineWidth + diff >= justInfo.desiredWidth
      : diff != 0 && justInfo.textLineWidth + diff < justInfo.desiredWidth;
  if (std::isfinite(newWidth) && fits) {
    justInfo.textLineWidth += diff;
    if (window) {
      window->acceptedWidth = newWidth;
      const auto invalidate = [&](StretchWindow& neighbor) {
        if (!neighbor.acceptedWidth) return;
        const int first = std::max(neighbor.startIndex, wordInfo.startIndex);
        const int end = std::min(neighbor.endIndex, wordInfo.endIndex + 1);
        const auto& before = justInfo.fontFeatures;
        if (!std::equal(before.lower_bound(first), before.lower_bound(end),
                        newFeatures.lower_bound(first), newFeatures.lower_bound(end)))
          neighbor.acceptedWidth.reset();
      };
      if (wordIndex > 0) invalidate(windows[wordIndex - 1]);
      if (wordIndex + 1 < static_cast<int>(windows.size())) invalidate(windows[wordIndex + 1]);
    } else {
      justInfo.layoutResult[wordIndex].acceptedWidth = newWidth;
    }
    justInfo.fontFeatures = newFeatures;
    if (newSubstitutions != nullptr) justInfo.substitutions = *newSubstitutions;
    if (retainGlyphs) {
      justInfo.acceptedWordBuffers.resize(lineTextInfo.wordInfos.size());
      justInfo.acceptedWordBuffers[wordIndex] = std::move(candidate);
    }
    return AppliedResult::Positive;
  } else if (diff == 0) {
    return AppliedResult::NoChange;
  } else {
    return AppliedResult::Overflow;
  }
}

FeatureMap resolvedJustificationFeatures(const JustInfo& info) {
  auto result = info.baselineFeatures;
  for (const auto& [site, features] : info.fontFeatures) {
    auto& values = result[site];
    for (const auto& feature : features) {
      std::erase_if(values, [&](const auto& value) { return value.name == feature.name; });
      values.push_back(feature);
    }
  }
  return result;
}

LineLayoutInfo shapeLine(FeatureJustificationLayout& layout, int lineWidth,
                         const LineTextInfo& lineTextInfo, const JustResultByLine& justResult, bool tajweedColor, double fontScale, hb_font_t* font,
                         int& currentyPos, digitalkhatt::TajweedMap& tajweedResult) {
  ShapingInputs inputs(justResult.globalFeatures, justResult.substitutions);
  for (const auto& [site, values] : justResult.fontFeatures) {
    if (lineTextInfo.spaces.contains(site)) continue;
    for (const auto& value : values) inputs.add(site, value);
  }
  ShapingBuffer buffer(shape(lineTextInfo.lineText, font, inputs.features, &layout, inputs.parameters, true, justResult.operation));

  unsigned glyph_count;
  const auto* glyph_info = hb_buffer_get_glyph_infos(buffer.get(), &glyph_count);
  const auto* glyph_pos = hb_buffer_get_glyph_positions(buffer.get(), &glyph_count);

  LineLayoutInfo lineLayout;
  lineLayout.glyphs.reserve(glyph_count);
  std::vector<std::size_t> stretchSpaceIndices;
  if (justResult.minimumStretchSpacing) stretchSpaceIndices.reserve(lineTextInfo.spaces.size());
  int currentlineWidth = 0;
  int lastAdjustedSpaceCluster = -1;
  double spaceAdjustmentRemainder = 0.0;

  for (int i = glyph_count - 1; i >= 0; i--) {
    auto& glyphLayout = lineLayout.glyphs.emplace_back();

    const auto tatweels = font->glyph_tatweels(glyph_info[i]);
    const auto provenance = font->glyph_positioning(glyph_info[i]);
    glyphLayout.codepoint = glyph_info[i].codepoint;
    glyphLayout.parameters = layout.glyphParameters(glyph_info[i], tatweels.left, tatweels.right);
    glyphLayout.justificationAddedLeftTatweel = std::max(0.0, layout.glyphJustificationDelta(glyph_info[i], LeftTatweelAxis));
    glyphLayout.cluster = glyph_info[i].cluster;
    glyphLayout.x_advance = glyph_pos[i].x_advance;
    glyphLayout.y_advance = glyph_pos[i].y_advance;
    glyphLayout.x_offset = glyph_pos[i].x_offset;
    glyphLayout.y_offset = glyph_pos[i].y_offset;
    glyphLayout.lookup_index = provenance.lookup_index;
    if (tajweedColor) {
      auto color = tajweedResult.find(glyphLayout.cluster);
      // A CGJ can share the next mark's cluster (page 282, line 14).
      if (color == tajweedResult.end() && i > 0 && lineTextInfo.lineText[glyphLayout.cluster] == u'\u034F' &&
          glyph_info[i - 1].cluster > glyph_info[i].cluster + 1)
        color = tajweedResult.find(glyphLayout.cluster + 1);
      if (color != tajweedResult.end()) {
        const auto found = tajweedNameToColor.find(color->second);
        if (found != tajweedNameToColor.end()) glyphLayout.color = found->second;
      }
    }
    glyphLayout.subtable_index = provenance.subtable_index;
    glyphLayout.base_codepoint = provenance.base_codepoint;

    glyphLayout.beginsajda = false;
    glyphLayout.endsajda = false;

    if (justResult.minimumStretchSpacing) {
      if (lineTextInfo.spaces.contains(glyphLayout.cluster)) {
        stretchSpaceIndices.push_back(lineLayout.glyphs.size() - 1);
        glyphLayout.x_advance = 0; // Assign this space after measuring the shaped words.
      }
    } else if (!justResult.preserveShapedSpaces) {
      auto space = lineTextInfo.spaces.find(glyphLayout.cluster);

      if (space != lineTextInfo.spaces.end()) {
        const double spacing = space->second == SpaceType::Aya
            ? justResult.ayaSpacing : justResult.simpleSpacing;
        const double scaled = spacing + spaceAdjustmentRemainder;
        glyphLayout.x_advance = static_cast<int>(std::floor(scaled));
        spaceAdjustmentRemainder = scaled - glyphLayout.x_advance;
      }
    } else if (justResult.addedSpaceAfterShrink != 0) {
      auto space = lineTextInfo.spaces.find(glyphLayout.cluster);

      if (space != lineTextInfo.spaces.end() && glyphLayout.cluster != lastAdjustedSpaceCluster) {
        // Carry fractional font units without filling beyond the target.
        const double scaled = justResult.addedSpaceAfterShrink + spaceAdjustmentRemainder;
        const int added = static_cast<int>(std::floor(scaled));
        spaceAdjustmentRemainder = scaled - added;
        glyphLayout.x_advance += added;
        lastAdjustedSpaceCluster = glyphLayout.cluster;
      }
    }

    currentlineWidth += glyphLayout.x_advance;
  }

  if (!stretchSpaceIndices.empty()) {
    // Divide the width left by the final non-space advances evenly among spaces.
    const auto spaceCount = static_cast<std::int64_t>(stretchSpaceIndices.size());
    const auto target = static_cast<std::int64_t>(std::floor(lineWidth / fontScale));
    const auto totalSpaceWidth = std::max(target - currentlineWidth, spaceCount * justResult.minimumStretchSpacing.value());
    std::int64_t assignedWidth = 0;
    for (std::int64_t i = 0; i < spaceCount; ++i) {
      const auto cumulativeWidth = (i + 1) * totalSpaceWidth / spaceCount;
      lineLayout.glyphs[stretchSpaceIndices[i]].x_advance = static_cast<int>(cumulativeWidth - assignedWidth);
      assignedWidth = cumulativeWidth;
    }
    currentlineWidth += static_cast<int>(totalSpaceWidth);
  }

  lineLayout.desiredLineWidth = lineWidth;
  lineLayout.currentLineWidth = currentlineWidth;

  lineLayout.xstartposition = 0;
  lineLayout.ystartposition = currentyPos;
  lineLayout.fontSize = fontScale;
  lineLayout.overfull = lineLayout.renderedOverflow();

  currentyPos = currentyPos + (layout.interLineSpacing() << layout.scaleBy());

  return lineLayout;
}
}  // namespace digitalkhatt::justify::runtime
