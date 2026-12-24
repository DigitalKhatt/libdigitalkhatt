#include "MushafRunOptions.h"

#include <glaze/glaze.hpp>
#include <optional>
#include <stdexcept>
#include <utility>

namespace digitalkhatt {
namespace {
using Json = glz::generic_i64;

Json* member(Json* object, const char* key) {
  if (!object || !object->is_object()) return nullptr;
  auto& fields = object->get_object();
  const auto it = fields.find(key);
  return it == fields.end() ? nullptr : &it->second;
}

Json readDocument(std::string_view json) {
  Json document;
  if (const auto error = glz::read_json(document, json))
    throw std::invalid_argument(glz::format_error(error, json));
  return document;
}

struct LegacySolverOverrides {
  bool changed = false;
  std::optional<double> padding;
  std::optional<bool> fallback;
  bool hasOneDotSetting = false;
  bool hasTwoDotSetting = false;

  void apply(layout::OptParams& params) const {
    if (padding) params.broadphasePadding = *padding;
    if (fallback)
      layout::applyLegacyBelowTipFallback(params.rehWaw, *fallback, hasOneDotSetting, hasTwoDotSetting);
  }
};

LegacySolverOverrides migrateSolverSettings(Json* xpbd, layout::LegacySearchPadding& legacy) {
  LegacySolverOverrides result;
  if (!xpbd || !xpbd->is_object()) return result;
  auto& fields = xpbd->get_object();
  bool hasLegacyPadding = false;
  for (size_t i = 0; i < legacy.keys.size(); ++i) {
    const auto* key = legacy.keys[i];
    if (const auto* old = member(xpbd, key)) {
      if (!old->is_number()) throw std::invalid_argument("Invalid legacy padding value: " + std::string(key));
      legacy.values[i] = old->as_number();
      fields.erase(key);
      hasLegacyPadding = true;
    }
  }
  result.changed = hasLegacyPadding;
  if (hasLegacyPadding && !fields.contains("broadphasePadding")) result.padding = legacy.padding();
  for (const auto* key : {"smoothStrength", "attachStrength", "sepOvershoot",
      "waqfBaseVicinityMarginFactor", "waqfInterLineGap", "waqfStackGap", "waqfHeightPreferenceBand"})
    result.changed |= fields.erase(key) != 0;

  if (auto* rehWaw = member(xpbd, "rehWaw"); rehWaw && rehWaw->is_object()) {
    auto& rules = rehWaw->get_object();
    if (const auto it = rules.find("belowTipFallback"); it != rules.end()) {
      result.hasOneDotSetting = rules.contains("oneDotBelowTip");
      result.hasTwoDotSetting = rules.contains("twoDotsBelowTip");
      if (!result.hasOneDotSetting || !result.hasTwoDotSetting) {
        if (!it->second.is_boolean()) throw std::invalid_argument("Invalid rehWaw.belowTipFallback setting");
        result.fallback = it->second.get_boolean();
      }
      rules.erase(it);
      result.changed = true;
    }
  }

  if (auto* toggles = member(xpbd, "toggles"); toggles && toggles->is_object()) {
    for (const auto* key : {"preserveMarkSemantics", "waqfBaseVicinity", "returnToAnchor"})
      result.changed |= toggles->get_object().erase(key) != 0;
  }
  if (auto* compliance = member(xpbd, "compliance"); compliance && compliance->is_object()) {
    for (const auto* key : {"waqfBaseVicinityLeft", "waqfBaseVicinityRight", "returnToAnchor"})
      result.changed |= compliance->get_object().erase(key) != 0;
  }
  return result;
}

template<class T>
void readOverlay(T& target, std::string_view json, const Json& document, bool changed) {
  std::string normalized;
  if (changed) {
    if (glz::write_json(document, normalized)) throw std::runtime_error("Cannot normalize portable settings");
    json = normalized;
  }
  if (const auto error = glz::read_json(target, json))
    throw std::invalid_argument(glz::format_error(error, json));
}

template<class T>
std::string writeSettings(const T& value) {
  std::string json;
  if (glz::write<glz::opts{.prettify = true}>(value, json))
    throw std::runtime_error("Cannot serialize portable settings");
  return json;
}
}

void readPortableSettings(layout::OptParams& params, std::string_view json,
                          layout::LegacySearchPadding& legacyPadding) {
  auto document = readDocument(json);
  auto padding = legacyPadding;
  const auto legacy = migrateSolverSettings(&document, padding);
  auto updated = params;
  readOverlay(updated, json, document, legacy.changed);
  legacy.apply(updated);
  params = std::move(updated);
  legacyPadding = padding;
}

void readPortableSettings(MushafRunOptions& options, std::string_view json,
                          layout::LegacySearchPadding& legacyPadding) {
  auto document = readDocument(json);
  auto* xpbd = member(&document, "xpbd");
  const bool useSummaryLimit = member(&document, "summaryLimit") && !member(xpbd, "reportMaxFindings");
  auto padding = legacyPadding;
  const auto legacy = migrateSolverSettings(xpbd, padding);
  auto updated = options;
  readOverlay(updated, json, document, legacy.changed);
  legacy.apply(updated.xpbd);
  if (useSummaryLimit) updated.xpbd.reportMaxFindings = updated.summaryLimit;
  options = std::move(updated);
  legacyPadding = padding;
}

void finalizeSolverSettings(MushafRunOptions& options) {
  feayy::complex_chain::checkedOutputFormat(options.complexFormat);
  layout::validateOptParams(options.xpbd);
  options.interline.validate();
  options.summaryLimit = options.xpbd.reportMaxFindings;
  options.xpbd.toggles.reportViolations = options.report;
}

std::string writePortableSettings(MushafRunOptions options) {
  finalizeSolverSettings(options);
  return writeSettings(options);
}

std::string writePortableSettings(const layout::OptParams& params) {
  layout::validateOptParams(params);
  return writeSettings(params);
}

}  // namespace digitalkhatt
