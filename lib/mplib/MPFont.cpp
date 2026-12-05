#include "MPFont.h"
#include "mp_file_access.h"

#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include <stdexcept>
#include <utility>

char* MPFont::findFile(MP mp, const char* name, const char* mode, int type) {
  if (mode[0] == 'r' && std::filesystem::path{name}.is_relative()) {
    const auto& font = static_cast<Execution*>(mp->userdata)->font;
    const auto local = (font.projectDirectory_ / name).string();
    if (mp_file_readable(local.c_str())) return mp_strdup(local.c_str());
  }
  if (mode[0] != 'r' || mp_file_readable(name) || type) return mp_strdup(name);
  return nullptr;
}

MPFont::~MPFont() { clear(); }

void MPFont::clear() {
  if (mp_) {
    mp_finish(mp_);
    mp_ = nullptr;
  }
  edges_.clear();
  glyphSources_.clear();
  controlledPictureNames_.clear();
  axes_.clear();
}

bool MPFont::initialize(std::string source, std::filesystem::path projectFile) {
  clear();
  setProjectFile(std::move(projectFile));

  MP_options* options = mp_options();
  options->noninteractive = 1;
  options->command_line = nullptr;
  options->ini_version = true;
  options->math_mode = mp_math_double_mode;
  options->job_name = const_cast<char*>("VisualMetaFont");
  options->shipout_backend = [](MP mp, void* picture) {
    if (picture) static_cast<Execution*>(mp->userdata)->shipout(picture);
  };
  options->userdata = &defaultExecution_;
  options->find_file = findFile;
  mp_ = mp_initialize(options);
  if (!mp_) throw std::runtime_error("Could not initialize MetaPost");

  const auto previous = std::filesystem::current_path();
  std::filesystem::current_path(projectDirectory_);
  try {
    execute(source);
    std::filesystem::current_path(previous);
  } catch (...) {
    std::filesystem::current_path(previous);
    throw;
  }

  if (mp_->job_name) mp_xfree(mp_->job_name);
  mp_->job_name = strdup(fontName_.c_str());
  readAxes();
  return true;
}

void MPFont::setProjectFile(std::filesystem::path projectFile) {
  projectFile_ = std::filesystem::absolute(std::move(projectFile));
  projectDirectory_ = projectFile_.parent_path();
  fontName_ = projectFile_.stem().string();
  if (mp_) {
    if (mp_->job_name) mp_xfree(mp_->job_name);
    mp_->job_name = strdup(fontName_.c_str());
  }
}

std::string MPFont::execute(std::string_view command) {
  return execute(command, defaultExecution_);
}

std::string MPFont::execute(std::string_view command, Execution& execution) {
  if (!mp_) throw std::runtime_error("MetaPost is not initialized");
  struct RestoreContext {
    MP mp;
    void* previous;
    ~RestoreContext() { mp->userdata = previous; }
  } restore{mp_, std::exchange(mp_->userdata, &execution)};
  mp_->history = mp_spotless;
  const int status = mp_execute(mp_, const_cast<char*>(command.data()), command.size());
  const mp_run_data* results = mp_rundata(mp_);
  std::string output = results && results->term_out.data ? results->term_out.data : "";
  if (status == mp_error_message_issued || status == mp_fatal_error_stop)
    throw std::runtime_error(output);
  return output;
}

double MPFont::numericVariable(std::string_view name) const {
  double value = 0;
  std::string key{name};
  getMPNumVariable(mp_, key.data(), &value);
  return value;
}

double MPFont::internalNumericVariable(std::string_view name) const {
  std::string key{name};
  return mp_get_numeric_internal(mp_, key.data());
}

bool MPFont::boolVariable(std::string_view name) const {
  int value = 0;
  std::string key{name};
  getMPBoolVariable(mp_, key.data(), &value);
  return value == 1;
}

bool MPFont::pairVariable(std::string_view name, double& x, double& y) const {
  std::string key{name};
  return getMPPairVariable(mp_, key.data(), &x, &y);
}

std::string MPFont::stringVariable(std::string_view name) const {
  char* value = nullptr;
  std::string key{name};
  return getMPStringVariable(mp_, key.c_str(), &value) && value ? value : "";
}

std::vector<MPGlyphPtr> MPFont::renderedGlyphs() const {
  std::vector<MPGlyphPtr> result;
  result.reserve(edges_.size());
  for (const auto& [code, info] : edges_)
    result.emplace_back(info, &info->currentPicture);
  return result;
}

MPGlyphPtr MPFont::renderedGlyph(int code) const {
  const auto it = edges_.find(code);
  if (it == edges_.end()) return nullptr;
  const auto& info = it->second;
  return {info, &info->currentPicture};
}

MPFontGlyphSnapshot MPFont::glyphInfo(int code) const {
  const auto it = edges_.find(code);
  return it == edges_.end() ? nullptr : it->second;
}

void MPFont::publishGlyph(void* value) {
  auto info = std::make_shared<MPFontGlyphInfo>(mp_, value);
  auto capture = [&](auto& pictures, const std::string& key, const std::string& variable) {
    if (auto* picture = mp_named_picture(mp_, variable.c_str()))
      pictures.try_emplace(key, mp_, picture, false);
  };
  for (const auto& name : controlledPictureNames_) {
    capture(info->controlledPictures, name, name);
    capture(info->controlledPictureSources, name, name + ".vmfSourceCapture");
  }
  if (!controlledPictureNames_.empty())
    capture(info->controlledPictureSources, "", "vmfFinalSourceCapture");
  const int code = info->currentPicture.charcode;
  edges_.insert_or_assign(code, std::move(info));
}

void MPFont::setControlledPictureNames(std::vector<std::string> names) {
  controlledPictureNames_ = std::move(names);
}

void MPFont::clearGlyphSources() { glyphSources_.clear(); }

void MPFont::registerGlyphSource(std::string name, std::string source,
                                 std::string beginMacro, int unicode) {
  glyphSources_.insert_or_assign(std::move(name),
      GlyphSource{std::move(source), std::move(beginMacro), unicode});
}

bool MPFont::hasGlyph(std::string_view name) const {
  return glyphSources_.contains(std::string{name});
}

std::unique_ptr<const MPGlyph> MPFont::generateAlternate(std::string_view name, double left, double right,
    double third, double fourth, double fifth, double scaleX, std::string_view source, int alternateCode) {
  const std::pair<unsigned, double> parameters[]{{0, left}, {1, right}, {2, third}, {3, fourth}, {4, fifth}, {100, scaleX}};
  return generateAlternate(name, parameters, source, alternateCode);
}

std::unique_ptr<const MPGlyph> MPFont::generateAlternate(std::string_view name,
    std::span<const std::pair<unsigned, double>> parameters, std::string_view source, int alternateCode) {
  std::string command;
  if (alternateCode != AlternateScratchCode)
    command = "begingroup save alternatechar; alternatechar:=" + std::to_string(alternateCode) + ";";
  command += "save params;";
  command.reserve(command.size() + parameters.size() * 32);
  bool deformed = false;
  double scaleX = 0;
  for (const auto& [index, value] : parameters) {
    if (!std::isfinite(value)) throw std::invalid_argument("Nonfinite MetaPost parameter");
    char buffer[96];
    const int length = std::snprintf(buffer, sizeof(buffer), "params%u:=%.9g;", index, value);
    if (length < 0 || static_cast<std::size_t>(length) >= sizeof(buffer)) throw std::runtime_error("MetaPost parameter formatting failed");
    command.append(buffer, length);
    if (index == 100) scaleX = value;
    else deformed |= value != 0;
  }
  if (!source.empty()) {
    command.append(source);
  } else if (deformed) {
    command += "generateAlternate(" + std::string{name} + "$,params);";
  } else {
    const auto it = glyphSources_.find(std::string{name});
    if (it == glyphSources_.end()) throw std::runtime_error("Unknown glyph source");
    std::string glyphSource = it->second.source;
    if (scaleX == 0) {
      const std::string begin = it->second.beginMacro + "(" + std::string{name} + "," +
                                std::to_string(it->second.unicode);
      const std::string replacement = it->second.beginMacro + "(alternatechar," +
                                      std::to_string(alternateCode);
      if (const auto pos = glyphSource.find(begin); pos != std::string::npos)
        glyphSource.replace(pos, begin.size(), replacement);
    }
    command += glyphSource;
  }
  if (alternateCode != AlternateScratchCode) command += "\nendgroup;";

  std::unique_ptr<const MPGlyph> alternate;
  auto capture = [&](void* picture) {
    if (mp_shipout_charcode(mp_) == alternateCode)
      alternate = std::make_unique<const MPGlyph>(mp_, picture, true);
    else
      publishGlyph(picture);
  };
  Execution execution{*this, std::ref(capture)};
  execute(command, execution);
  if (!alternate) throw std::runtime_error("MetaPost did not generate alternate for " + std::string{name});
  return alternate;
}

std::string MPFont::familyName() const { return stringVariable("nametable familyName"); }
std::string MPFont::copyright() const { return stringVariable("nametable copyright"); }
std::string MPFont::log() const {
  const auto* data = mp_ ? mp_rundata(mp_) : nullptr;
  return data && data->term_out.data ? data->term_out.data : "";
}

static std::uint32_t tagFromString(std::string_view tag) {
  std::uint32_t value = 0;
  for (int i = 0; i < 4; ++i) value = (value << 8) | (i < tag.size() ? tag[i] : ' ');
  return value;
}

void MPFont::readAxes() {
  axes_.clear();
  const int count = static_cast<int>(internalNumericVariable("number_of_axes"));
  for (int i = 0; i < count; ++i) {
    MPAxis axis;
    const auto base = "axes " + std::to_string(i) + " ";
    axis.name = stringVariable(base + "name");
    axis.axisTag = tagFromString(stringVariable(base + "tag"));
    axis.equivExpr = stringVariable(base + "equivExpr");
    axis.minValue = numericVariable(base + "minValue");
    axis.defaultValue = numericVariable(base + "defaultValue");
    axis.maxValue = numericVariable(base + "maxValue");
    axes_.push_back(std::move(axis));
  }
}
