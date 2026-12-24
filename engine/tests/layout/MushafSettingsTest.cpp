#include "Layout/MushafRunOptions.h"

#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace digitalkhatt;
using namespace digitalkhatt::layout;

void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

template<class F> void rejects(F action, std::string_view setting) {
  try {
    action();
  } catch (const std::invalid_argument& error) {
    require(std::string_view(error.what()).find(setting) != std::string_view::npos,
            "Validation error should identify the setting");
    return;
  }
  throw std::runtime_error("Expected the settings to be rejected");
}

void portableOverlays() {
  MushafRunOptions options;
  LegacySearchPadding legacy;
  require(!options.interline.enabled, "Legacy settings must retain fixed spacing");
  require(options.interline.exceptionalLimit == 150, "Default exceptional limit must be 150 FU");
  readPortableSettings(options, R"({"interline":{"enabled":true,"exceptionalLimit":250}})", legacy);
  readPortableSettings(options, R"({
    "summaryLimit": 42, "report": true,
    "xpbd": {
      "minGapMark": 300, "attachStrength": 10,
      "toggles": {"returnToAnchor": true},
      "compliance": {"returnToAnchor": 1},
      "rehWaw": {"belowTipFallback": false, "oneDotBelowTip": true}
    }
  })", legacy);
  require(options.xpbd.broadphasePadding == 340 && options.xpbd.reportMaxFindings == 42,
          "Older snapshots should migrate search padding and the report limit");
  require(options.xpbd.rehWaw.oneDotBelowTip && !options.xpbd.rehWaw.twoDotsBelowTip,
          "An explicit dot setting should override the legacy fallback");

  readPortableSettings(options.xpbd, R"({"maxShiftMark": 60, "maxIters": 0})", legacy);
  require(options.xpbd.broadphasePadding == 420 && options.xpbd.maxIters == 0,
          "Partial solver overlays should reuse legacy values and allow diagnostic runs");
  readPortableSettings(options, R"({
    "summaryLimit": 77,
    "xpbd": {"minGapBody": 200, "broadphasePadding": 150, "reportMaxFindings": 0}
  })", legacy);
  require(options.xpbd.broadphasePadding == 150 && options.xpbd.reportMaxFindings == 0,
          "Explicit current fields should win over legacy settings, including zero");
  rejects([&] {
    readPortableSettings(options.xpbd, R"({"maxShiftMark": 90, "misspelledField": 1})", legacy);
  }, "misspelledField");
  require(options.xpbd.broadphasePadding == 150 && legacy.values.back() == 60,
          "A rejected overlay should preserve state for the next file");

  finalizeSolverSettings(options);
  const auto json = writePortableSettings(options);
  MushafRunOptions roundTrip;
  readPortableSettings(roundTrip, json, legacy);
  require(roundTrip.interline.enabled && roundTrip.interline.exceptionalLimit == 250 &&
          roundTrip.interline.minimumGap == 15, "Interline options must round trip");
  roundTrip.interline.minimumGap = 101;
  rejects([&] { finalizeSolverSettings(roundTrip); }, "interline");
  require(roundTrip.summaryLimit == 0 && roundTrip.xpbd.toggles.reportViolations,
          "Export should synchronize both compatibility fields");
}

void justifierSettings() {
  for (const auto* name : {"none", "harfbuzz", "decl-policy"}) {
    MushafRunOptions run;
    run.justifier = name;
    require(justifierName(parseJustifier(name)) == name && !migrateLegacyJustifier(run),
            "Current settings must round trip without migration");
  }
  for (const auto* policy : {"scale", "sclx"}) {
    MushafRunOptions saved;
    saved.justifier = "decl-policy";
    saved.style = std::string_view(policy) == "sclx" ? "sclx" : "xscale";
    saved.shrinkPolicy = policy;
    migrateSavedFitting(saved);
    require(saved.style == "xscale" && saved.shrinkPolicy == "none",
            "Retired fitting recipes must skip font-specific shrinking");
  }
  for (const auto* name : {"madina", "indopak", "experimental", "experimental2"}) {
    MushafRunOptions run;
    run.justifier = name;
    run.style = "xscale";
    if (justify::legacyJustifiersEnabled) {
      require(justifierName(parseJustifier(name)) == name && !migrateLegacyJustifier(run),
              "An opt-in build must retain saved legacy selections");
      continue;
    }
    rejects([&] { parseJustifier(name); }, "DIGITALKHATT_ENABLE_LEGACY_JUSTIFIERS=ON");
    require(migrateLegacyJustifier(run) && run.justifier == "decl-policy" &&
            run.style == "xscale" && run.shrinkPolicy == "none" && run.stretchPolicy.empty(),
            "No shrinking must migrate to none and inherit font stretch");
    run.justifier = name;
    run.shrink = "standard";
    run.shrinkPolicy.clear();
    require(migrateLegacyJustifier(run) && run.shrinkPolicy == "standard" && run.shrink == "none",
            "Standard shrinking must map to the named policy");
    run.justifier = name;
    run.stretchPolicy = "custom";
    run.shrinkPolicy = "weighted_native";
    require(migrateLegacyJustifier(run) && run.stretchPolicy == "custom" &&
            run.shrinkPolicy == "weighted_native", "Preserve explicit policy choices");
  }
}

void solverValidation() {
  OptParams params;
  validateOptParams(params);
  params.sameWordGap = opt_param_limits::gap.maximum;
  validateOptParams(params);
  params.sameWordGap++;
  rejects([&] { validateOptParams(params); }, "sameWordGap");
  params = {};
  params.compliance.waqfMin = std::numeric_limits<double>::quiet_NaN();
  rejects([&] { validateOptParams(params); }, "compliance.waqfMin");
  params = {};
  params.reportSort = "wrong";
  rejects([&] { validateOptParams(params); }, "reportSort");
}
}

int main() {
  try {
    justifierSettings();
    portableOverlays();
    solverValidation();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
