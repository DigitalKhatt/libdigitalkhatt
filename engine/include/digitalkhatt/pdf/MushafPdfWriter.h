#pragma once
#include <filesystem>
#include <memory>
#include "Layout/OtLayout.h"

namespace digitalkhatt::pdf {

// Shared by the editor and the native CLI. Type 3 glyphs use the live MetaPost
// outlines, including colors and composed ayah numbers.
class MushafPdfWriter {
 public:
  struct Resources {
    std::string surahFramePdf;
    std::string surahIconFont;
    std::string surahCodesJson;
  };

  struct Options {
    std::filesystem::path output;
    std::filesystem::path resources;
    double pageWidthMM = 90.2, pageHeightMM = 144.5;
    int textWidth = OtLayout::TextWidth;
    int margin = 400;
    std::optional<digitalkhatt::PageLayout> pageLayout;
    bool notice = true;
    std::string title = "The Noble Quran";
    std::string creator = "DigitalKhatt Generate Mushaf";
    std::string subject;
    std::string keywords;
    // When absent, load the assets from the resources directory.
    std::optional<Resources> bundledResources;
  };
  MushafPdfWriter(OtLayout& layout, const Options& options);
  ~MushafPdfWriter();
  void validatePages(const LayoutPageList& pages) const;
  void start();
  void appendPage(const std::vector<LineLayoutInfo>& page,
                  const std::vector<TextString>& text,
                  int pageNumber, int surahBeforePage);
  void finish();
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}  // namespace digitalkhatt::pdf
