# DigitalKhatt engine

DigitalKhatt builds dynamic Arabic fonts from MetaPost sources and shapes and justifies Mushaf text. The C++ library and font plugin headers are in `engine/`. Command-line programs, layout comparisons, and conversion scripts live in `tools/`. The repository includes the shared MetaPost macros, PDF resources, customized MPLib, and the pinned DigitalKhatt HarfBuzz fork.

## Build and install

Use CMake 3.24 or newer, a C++23-capable compiler, Flex, Bison 3.0.4 or newer, and SQLite development files. From the repository root, run the following commands.

```sh
git submodule update --init --recursive
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix /path/to/digitalkhatt-sdk
```

Font projects use `find_package(digitalkhatt_otlayout CONFIG REQUIRED)` and link to `digitalkhatt::otlayout`. Configure a separate font checkout with the same C++ toolchain and `-DCMAKE_PREFIX_PATH=/path/to/digitalkhatt-sdk`. The installed macros are under `share/digitalkhatt/metafont`.

To exercise the installed package with a real font during CTest, set `-DDIGITALKHATT_PACKAGE_TEST_FONT=/path/to/madinafont` when configuring the engine. For the full Mushaf corpus test, set `-DDIGITALKHATT_QURAN_DATABASE=/path/to/quran-data.sqlite`. The corpus is supplied separately. The native Mushaf tools also accept `--database PATH` at runtime.

With a single-configuration build, the native tools are in `build/tools/`. For example, after building the Madina plugin and placing it beside `madina.mp`, export an OpenType font with the following command. [Mushaf CLI guide](engine/docs/generate-mushaf.md)

```sh
build/tools/digitalkhatt_generate_opentype --profile justification -o madina.otf /path/to/madinafont/madina.mp
```

Use the whole-glyph comparison tool to compare two DKLY v4 exports. [Binary comparison guide](tools/compare_layout_binaries.md)

## Browser runtime

The Emscripten build produces `digitalkhattwasm.js` and `digitalkhattwasm.wasm` in `build-wasm/wasm/`. Include the license and MPLib notices from that directory when distributing the binaries. [Engine license](LICENSE) · [MPLib notices](MPLib-NOTICES.txt)

```sh
emcmake cmake -S . -B build-wasm -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build-wasm --target digitalkhattwasm
```

Supply font side modules built with the same Emscripten toolchain. To link a known set at startup, pass their absolute paths as a semicolon-separated list in `-DDIGITALKHATTWASM_FONT_MODULES=...`. With the list empty, the main module exports symbols for plugins supplied at runtime. The DigitalKhatt workspace's Emscripten presets build the three Mushaf font plugins and stage the complete bundle for `digitalkhatt-js`.

This project is sponsored by [@tarteelAI](https://github.com/TarteelAI).

[![TarteelAI](https://assets-global.website-files.com/6167e862f6dfba5084eb5554/61680717c50ec79defcdb062_logo-group.svg "TarteelAI")](https://www.tarteel.ai/)

## Line justification

DigitalKhatt adjusts letterforms and spacing to fit each line to its target width. [Line justification](engine/docs/justification/README.md)

The default build supports `--justifier decl-policy`, `harfbuzz` and `none`.
To use a font that needs the [legacy engines](engine/docs/justification/feature-based.md),
configure the engine or the parent workspace with
`-DDIGITALKHATT_ENABLE_LEGACY_JUSTIFIERS=ON` and rebuild the tools and editor.
This adds Madina, IndoPak, Experimental and Experimental2. The option defaults
to `OFF`. It has no effect on font-defined stretch policies named `experimental`.
