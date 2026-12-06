#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "MPGlyph.h"

extern "C" {
#include "AddedFiles/newmp.h"
#include "mplib.h"
#include "mplibps.h"
#include "mpmp.h"
#include "mppsout.h"
#include "mpstrings.h"
}

struct MPAxis {
  std::string name;
  std::uint32_t axisTag = 0;
  float minValue = 0;
  float defaultValue = 0;
  float maxValue = 0;
  std::string equivExpr;
};

struct MPFontGlyphInfo {
  MPFontGlyphInfo(MP mp, void* picture) : currentPicture(mp, picture, true) {}

  MPGlyph currentPicture;
  std::map<std::string, MPGlyph, std::less<>> controlledPictures;
  // Unmodified construction snapshots, used to verify direct editor bindings.
  std::map<std::string, MPGlyph> controlledPictureSources;

  const MPGlyph* picture(std::string_view name) const {
    if (name.empty()) return &currentPicture;
    const auto it = controlledPictures.find(name);
    return it == controlledPictures.end() ? nullptr : &it->second;
  }
};

// A reader can keep this shipout alive after the same character is rendered again.
using MPFontGlyphSnapshot = std::shared_ptr<const MPFontGlyphInfo>;

class MPFont {
 public:
  MPFont() = default;
  ~MPFont();
  MPFont(const MPFont&) = delete;
  MPFont& operator=(const MPFont&) = delete;

  bool initialize(std::string source, std::filesystem::path projectFile);
  void setProjectFile(std::filesystem::path projectFile);
  std::string execute(std::string_view command);

  double numericVariable(std::string_view name) const;
  double internalNumericVariable(std::string_view name) const;
  bool boolVariable(std::string_view name) const;
  bool pairVariable(std::string_view name, double& x, double& y) const;
  std::string stringVariable(std::string_view name) const;
  // Look up a def or vardef by its single-token name without expanding it.
  bool hasMacro(std::string_view name) const { return mp_has_macro(mp_, name.data(), name.size()); }

  std::vector<MPGlyphPtr> renderedGlyphs() const;
  MPGlyphPtr renderedGlyph(int charCode) const;
  MPFontGlyphSnapshot glyphInfo(int charCode) const;

  void setControlledPictureNames(std::vector<std::string> names);
  void clearGlyphSources();
  void registerGlyphSource(std::string name, std::string source,
                           std::string beginMacro, int unicode);
  bool hasGlyph(std::string_view name) const;
  static constexpr int AlternateScratchCode = 0xF0000;
  std::unique_ptr<const MPGlyph> generateAlternate(std::string_view name,
      std::span<const std::pair<unsigned, double>> parameters,
      std::string_view source = {}, int alternateCode = AlternateScratchCode);
  std::unique_ptr<const MPGlyph> generateAlternate(std::string_view name, double leftTatweel,
      double rightTatweel, double third, double fourth, double fifth, double scaleX,
      std::string_view source = {}, int alternateCode = AlternateScratchCode);

  const std::filesystem::path& projectFile() const { return projectFile_; }
  const std::filesystem::path& projectDirectory() const { return projectDirectory_; }
  const std::string& fontName() const { return fontName_; }
  const std::vector<MPAxis>& axes() const { return axes_; }
  std::string familyName() const;
  std::string copyright() const;
  std::string log() const;
  MP instance() const { return mp_; }

 private:
  struct GlyphSource {
    std::string source;
    std::string beginMacro;
    int unicode = -1;
  };

  struct Execution {
    MPFont& font;
    std::function<void(void*)> shipout;
  };
  static char* findFile(MP mp, const char* name, const char* mode, int type);
  std::string execute(std::string_view command, Execution& execution);
  void publishGlyph(void* picture);
  void clear();
  void readAxes();

  MP mp_ = nullptr;
  Execution defaultExecution_{*this, [this](void* picture) { publishGlyph(picture); }};
  std::unordered_map<int, MPFontGlyphSnapshot> edges_;
  std::vector<std::string> controlledPictureNames_;
  std::unordered_map<std::string, GlyphSource> glyphSources_;
  std::filesystem::path projectFile_;
  std::filesystem::path projectDirectory_;
  std::string fontName_;
  std::vector<MPAxis> axes_;
};
