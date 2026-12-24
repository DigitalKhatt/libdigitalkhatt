#pragma once
#include <string>
#include <vector>
#include "OtLayout.h"
#include "AdaptiveInterline.h"
#include "digitalkhatt/justify/PageJustifier.h"
#include "digitalkhatt/layout/OptParamValidation.h"

namespace digitalkhatt {

// Portable snapshot of Generate Mushaf options. The CLI reads this JSON and
// applies command-line overrides; the editor exports its current selections.
struct MushafRunOptions {
  std::string font;
  std::string layout = "qpc_v2_layout";
  std::string justifier = "harfbuzz";
  std::string style = "same-size-by-page";
  std::string shrink = "none";
  std::string features = "features.fea";
  unsigned complexFormat = unsigned(feayy::complex_chain::OutputFormat::Registers);
  std::string database, resources, pdfResources;
  std::string stretchPolicy, shrinkPolicy;
  std::vector<std::string> disabledLookups;
  int lineSpacing = OtLayout::DefaultInterLineSpacing;
  int textWidth = OtLayout::TextWidth;
  double emScale = 1.0;
  double pageWidthMM = 90.2, pageHeightMM = 144.5;
  // Absent in legacy snapshots. When present, this is the authoritative layout.
  std::optional<PageLayout> pageLayout;
  bool force = false, tajweed = false, notice = true;
  bool report = false, pdf = true;
  int firstPage = 1, lastPage = 0;
  int summaryLimit = 1000;  // legacy alias of xpbd.reportMaxFindings in snapshots
  layout::OptParams xpbd;
  layout::InterlineOptions interline;
};

// Apply a partial JSON overlay. Reuse legacyPadding across layers of the same
// run. Validate the final options after all file and command-line overrides.
void readPortableSettings(MushafRunOptions& options, std::string_view json,
                          layout::LegacySearchPadding& legacyPadding);
void readPortableSettings(layout::OptParams& params, std::string_view json,
                          layout::LegacySearchPadding& legacyPadding);
void finalizeSolverSettings(MushafRunOptions& options);
std::string writePortableSettings(MushafRunOptions options);
std::string writePortableSettings(const layout::OptParams& params);

inline std::string justifierName(JustType value) {
  switch (value) {
    case JustType::None: return "none";
    case JustType::HarfBuzz: return "harfbuzz";
    case JustType::Madina: return "madina";
    case JustType::IndoPak: return "indopak";
    case JustType::Experimental: return "experimental";
    case JustType::Experimental2: return "experimental2";
    case JustType::DeclPolicy: return "decl-policy";
    default: throw std::runtime_error("Unsupported justification engine");
  }
}
inline JustType storedJustifier(const std::string& name) {
  for (auto value : {JustType::None, JustType::HarfBuzz, JustType::Madina, JustType::IndoPak,
      JustType::Experimental, JustType::Experimental2, JustType::DeclPolicy})
    if (name == justifierName(value)) return value;
  throw std::runtime_error("Unknown justifier: " + name);
}
inline JustType parseJustifier(const std::string& name) {
  auto type = storedJustifier(name);
  justify::requireAvailableJustifier(type);
  return type;
}

// Migrate saved recipes before command-line overrides. Explicit requests for
// the removed axis fitting mode must not silently change the output.
inline void migrateSavedFitting(MushafRunOptions& run) {
  if (run.justifier != "decl-policy") return;
  if (run.style == "sclx") run.style = "xscale";
  if (run.shrinkPolicy == "scale" || run.shrinkPolicy == "sclx") run.shrinkPolicy = "none";
}

// Only migrate persisted selections. Explicit requests for an unavailable
// engine must fail, so a comparison cannot silently switch algorithms.
inline bool migrateLegacyJustifier(MushafRunOptions& run) {
  if (justify::legacyJustifiersEnabled || !justify::isLegacyJustifier(storedJustifier(run.justifier)))
    return false;
  if (run.shrinkPolicy.empty()) {
    if (run.shrink == "standard") run.shrinkPolicy = "standard";
    else if (run.shrink == "none") run.shrinkPolicy = "none";
    else if (run.shrink == "test") run.shrinkPolicy = "all_sk01_20";
    else throw std::invalid_argument("Unknown shrink option: " + run.shrink);
  }
  run.justifier = "decl-policy";
  migrateSavedFitting(run);
  run.shrink = "none";
  return true;
}
inline std::string styleName(JustStyle value) {
  switch (value) {
    case JustStyle::None: return "none";
    case JustStyle::SameSizeByPage: return "same-size-by-page";
    case JustStyle::XScale: return "xscale";
    case JustStyle::FontSize: return "font-size";
    case JustStyle::FontSizeXScale: return "font-size-xscale";
    case JustStyle::AdaptiveMargins: return "adaptive-margins";
    case JustStyle::SCLX: return "sclx";
    default: throw std::runtime_error("Unsupported justification style");
  }
}
inline JustStyle parseStyle(const std::string& name) {
  for (auto value : {JustStyle::None, JustStyle::SameSizeByPage, JustStyle::XScale, JustStyle::FontSize, JustStyle::FontSizeXScale, JustStyle::AdaptiveMargins, JustStyle::SCLX})
    if (name == styleName(value) && (value != JustStyle::SCLX || justify::legacyJustifiersEnabled)) return value;
  throw std::runtime_error("Unknown style: " + name);
}
inline std::string shrinkName(ShrinkType value) {
  return value == ShrinkType::Standard ? "standard" : value == ShrinkType::Test ? "test" : "none";
}
inline ShrinkType parseShrink(const std::string& name) {
  for (auto value : {ShrinkType::None, ShrinkType::Standard, ShrinkType::Test})
    if (name == shrinkName(value)) return value;
  throw std::runtime_error("Unknown shrink option: " + name);
}
}  // namespace digitalkhatt
