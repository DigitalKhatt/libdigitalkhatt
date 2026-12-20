#pragma once

#include "digitalkhatt/justify/declpolicy/DeclPolicyPageJustifier.h"
#include <stdexcept>

namespace digitalkhatt::justify {

inline void requireAvailableJustifier(JustType type) {
  if (!legacyJustifiersEnabled && isLegacyJustifier(type))
    throw std::invalid_argument("Legacy justification is disabled. Use decl-policy or rebuild with "
                                "-DDIGITALKHATT_ENABLE_LEGACY_JUSTIFIERS=ON");
}

// Live and OpenType providers must dispatch the same policy.
inline std::vector<LineLayoutInfo> justifyFeaturePage(
    FeatureJustificationLayout& provider, double scale, int width,
    const std::vector<LineToJustify>& lines, bool newFace, bool tajweed,
    hb_buffer_cluster_level_t clusters, JustOption options, const std::string& layout) {
  if (options.justType == JustType::DeclPolicy)
    return DeclPolicyPageJustifier(provider).justifyPage(scale, width, lines, newFace, tajweed, clusters, options, layout);
  requireAvailableJustifier(options.justType);
#ifdef DIGITALKHATT_ENABLE_LEGACY_JUSTIFIERS
  if (isLegacyJustifier(options.justType))
    return FeatureJustifier(provider).justifyPage(scale, width, lines, newFace, tajweed, clusters, options, layout);
#endif
  throw std::invalid_argument("Unsupported feature justification engine");
}

}  // namespace digitalkhatt::justify
