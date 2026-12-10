// SPDX-License-Identifier: MIT
#include "MPFont.h"
#include "FeaParser/ComplexChainOptions.h"
#include "FeaParser/driver.h"
#include "FeaParser/feaast.h"
#include "Layout/ComplexChainSubtable.h"
#include "Layout/Lookup.h"
#include "Layout/to_opentype.h"
#include "digitalkhatt/project/GlyphSources.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

namespace fs = std::filesystem;
using namespace feayy::complex_chain;

namespace {
std::string read(const fs::path& path) {
  std::ifstream input(path);
  if (!input) throw std::runtime_error("Cannot open " + path.string());
  return {std::istreambuf_iterator<char>(input), {}};
}

struct Trial {
  const char* name;
  CompilerOptions options;
  std::vector<double> times;
  digitalkhatt::ByteBuffer reference;
  size_t nodes = 0;
  RegisterMetrics metrics;
};
}  // namespace

int main(int argc, char** argv) {
  if (argc != 6) {
    std::cerr << "Usage: bench PROJECT FEATURES LOOKUP OUTPUT_DIRECTORY TRIALS\n";
    return 2;
  }
  try {
    const auto project = fs::absolute(argv[1]), features = fs::absolute(argv[2]), out = fs::absolute(argv[4]);
    const unsigned repetitions = std::stoul(argv[5]);
    if (!repetitions) throw std::runtime_error("Expected at least one timed trial");
    fs::create_directories(out);
    const fs::path resources(DIGITALKHATT_METAFONT_RESOURCES);
    MPFont mp;
    mp.initialize("MPGUI:=1;" + read(resources / "mfplain.mp") + read(resources / "mpost.mp") +
                  read(resources / "vmf.mp") + read(project), project);
    digitalkhatt::project::ProjectGlyphSources::load(project).registerWith(mp);
    OtLayout layout(&mp, true, true);
    layout.useNormAxisValues = false;
    const auto liveGlyphs = layout.glyphCodePerName;
    // Compile against the same glyph numbering and lookup indices as the OTF.
    // Metafont initialization and this reference export are outside the timer.
    if (!layout.toOpenType->GenerateFile(out / "reference.otf", features.string()))
      throw std::runtime_error("Cannot export reference font");
    {
      std::ofstream names(out / "lookup-names.txt");
      for (const auto& [name, index] : layout.gsublookupsIndexByName)
        names << index << ' ' << name << '\n';
      if (!names) throw std::runtime_error("Cannot write GSUB lookup names");
    }
    auto* lookup = layout.lookups.at(layout.lookupsIndexByName.at(argv[3]));
    feayy::FeaContext context(&layout);
    feayy::Driver driver(context);
    if (!driver.parse_file(features.string())) throw std::runtime_error("Cannot parse feature file");
    const feayy::Pass* pass = nullptr;
    for (auto* stmt : context.lookups.at(argv[3])->getStmts()) {
      auto* def = dynamic_cast<feayy::TableDefinition*>(stmt);
      if (!def || def->name != "complex") continue;
      if (pass) throw std::runtime_error("Expected a single complex subtable");
      pass = &def->complexPass();
    }
    if (!pass) throw std::runtime_error("Missing complex subtable");
    std::vector<Trial> trials{
      {"format2", {OutputFormat::Registers}},
      {"format1", {OutputFormat::Draft}},
      {"format3", {OutputFormat::Backlinks}}
    };
    for (unsigned round = 0; round <= repetitions; ++round) {
      for (size_t j = 0; j < trials.size(); ++j) {
        auto& trial = trials[(round + j) % trials.size()];
        if (round && trial.reference.empty()) continue;  // Unsupported at warm-up.
        ComplexChainSubtable table(lookup);
        table.name = argv[3];
        auto options = trial.options;
        if (!round) options.metrics = &trial.metrics;
        const auto start = std::chrono::steady_clock::now();
        try {
          pass->compileComplexChain(layout, table, options);
        } catch (const std::runtime_error& e) {
          if (round || trial.options.format != OutputFormat::Draft) throw;
          std::cerr << trial.name << ": " << e.what() << '\n';
          continue;
        }
        auto data = table.getOpenTypeTable(true);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        if (!round) {
          trial.nodes = table.SubstFormat == 3 ? table.backlinks.nodes.size() :
                        table.SubstFormat == 2 ? table.registers.nodes.size() : table.ChainNode.size();
          if (options.format == OutputFormat::Registers) {
            if (data != lookup->subtables.at(0)->getOpenTypeTable(true))
              throw std::runtime_error("Format 2 differs from the compiled font");
            std::ofstream mapping(out / "glyph-classes.txt");
            for (const auto& [name, live] : liveGlyphs) {
              auto cls = table.ClassDef.find(layout.glyphCodePerName.at(name));
              if (cls != table.ClassDef.end()) mapping << live << ' ' << cls->second << '\n';
            }
            if (!mapping) throw std::runtime_error("Cannot write glyph class mapping");
          }
          std::ofstream file(out / (std::string(trial.name) + ".bin"), std::ios::binary);
          file.write(reinterpret_cast<const char*>(data.data()), data.size());
          if (!file) throw std::runtime_error("Cannot write comparison subtable");
          trial.reference = std::move(data);
        } else {
          if (data != trial.reference) throw std::runtime_error("Unstable compiler output");
          trial.times.push_back(std::chrono::duration<double, std::micro>(elapsed).count());
        }
      }
    }
    std::cout << "compiler,nodes,bytes,median_us,min_us,max_us,register_rules,peak_live,operations\n";
    for (auto& trial : trials) {
      auto& t = trial.times;
      if (t.empty()) continue;
      std::sort(t.begin(), t.end());
      const double median = (t[t.size() / 2] + t[(t.size() - 1) / 2]) / 2;
      std::cout << trial.name << ',' << trial.nodes << ',' << trial.reference.size() << ',' << median
                << ',' << t.front() << ',' << t.back() << ',' << trial.metrics.rules << ','
                << trial.metrics.peakLive << ',' << trial.metrics.operations << '\n';
    }
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
