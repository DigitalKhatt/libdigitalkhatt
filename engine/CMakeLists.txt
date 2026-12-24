cmake_minimum_required(VERSION 3.20)
project(digitalkhatt_core LANGUAGES CXX)

# digitalkhatt_otlayout links these (and the fetched Clipper2/pcre2) into a
# SHARED library, so every static lib built here -- including third-party
# ones pulled in via FetchContent below -- needs PIC objects too.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

include(FetchContent)
include(GNUInstallDirs)

set(digitalkhatt_includes
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

# Prefer an installed Clipper2 (fast, common on native builds); fall back to
# building from source when none is found or none is compatible with the
# active toolchain -- e.g. cross-compiling to wasm32 under Emscripten, where
# a native-arch system install can never satisfy the link.
FetchContent_Declare(
    Clipper2
    GIT_REPOSITORY https://github.com/AngusJohnson/Clipper2.git
    GIT_TAG        Clipper2_1.5.4
    SOURCE_SUBDIR  CPP
    FIND_PACKAGE_ARGS 1.5.4
)

set(CLIPPER2_UTILS    OFF CACHE BOOL   "" FORCE)
set(CLIPPER2_EXAMPLES OFF CACHE BOOL   "" FORCE)
set(CLIPPER2_TESTS    OFF CACHE BOOL   "" FORCE)
set(CLIPPER2_USINGZ   OFF CACHE STRING "" FORCE)

FetchContent_MakeAvailable(Clipper2)

# The installed Config package exports the Clipper2::Clipper2 namespaced
# target; a source build (add_subdirectory via FetchContent) only defines
# the plain Clipper2 target, so alias it to match either path uniformly.
if (NOT TARGET Clipper2::Clipper2)
  # Clipper2 1.5.4 uses std::back_inserter without including <iterator>.
  if(MSVC)
    target_compile_options(Clipper2 PRIVATE /FIiterator)
  else()
    target_compile_options(Clipper2 PRIVATE "SHELL:-include iterator")
  endif()
  add_library(Clipper2::Clipper2 ALIAS Clipper2)
endif()

FetchContent_Declare(
    pcre2
    GIT_REPOSITORY https://github.com/PCRE2Project/pcre2.git
    GIT_TAG        pcre2-10.47
)

set(PCRE2_BUILD_PCRE2_8   OFF CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2_16  ON  CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2_32  OFF CACHE BOOL "" FORCE)
set(PCRE2_BUILD_TESTS     OFF CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2GREP OFF CACHE BOOL "" FORCE)
set(PCRE2_SUPPORT_LIBEDIT OFF CACHE BOOL "" FORCE)
set(PCRE2_SUPPORT_LIBREADLINE OFF CACHE BOOL "" FORCE)

# Compile frequently reused Tajweed expressions on supported desktop targets.
# Keep PCRE2's interpreter on mobile and WebAssembly, and respect explicit OFF.
if(CMAKE_SYSTEM_NAME MATCHES "^(Darwin|Linux|Windows)$" AND
   CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|ARM64|aarch64|x86_64|AMD64|amd64)$")
  set(PCRE2_SUPPORT_JIT ON CACHE BOOL "Enable PCRE2 just-in-time compilation")
endif()

FetchContent_MakeAvailable(pcre2)

# ---------------------------------------------------------------------------
# digitalkhatt_core — Tajweed / regex library (no Qt, no layout)
# ---------------------------------------------------------------------------

add_library(digitalkhatt_core
  src/Regex16.cpp
  src/tajweed/tajweed_service.cpp
)

target_include_directories(digitalkhatt_core PUBLIC ${digitalkhatt_includes})
target_compile_features(digitalkhatt_core PUBLIC cxx_std_20)
target_link_libraries(digitalkhatt_core PRIVATE pcre2-16-static Clipper2::Clipper2)


# ---------------------------------------------------------------------------
# digitalkhatt_justify — Qt-free page-justification algorithm
#
# The kashida/alternate-glyph stretching algorithm (ported from
# src/Layout/just_features.cpp). Only depends on HarfBuzz (hb_font_t/hb_buffer_t,
# including the project's custom fork fields) and digitalkhatt_core (PCRE2-16
# regex, Tajweed coloring) — no Qt, no Font/GlyphVis/OtLayout. This is linked
# directly into the main (Qt) app via a small adapter in src/Layout/just_features.cpp,
# and also used by the Qt-free digitalkhatt_layout port below.
# ---------------------------------------------------------------------------

option(DIGITALKHATT_ENABLE_LEGACY_JUSTIFIERS
  "Build Madina, IndoPak, Experimental and Experimental2 justification" OFF)

add_library(digitalkhatt_justify
  src/justify/declpolicy/FixedSlotDfa.cpp
  src/justify/declpolicy/DeclPolicyJustifier.cpp
  src/justify/declpolicy/DeclPolicyPageJustifier.cpp
  src/justify/declpolicy/DeclPolicyAdapter.cpp
  src/justify/declpolicy/JustificationActionEvaluator.cpp
  src/justify/declpolicy/JustificationCandidate.cpp
  src/justify/JustificationShaping.cpp
  src/justify/declpolicy/JustificationLinePolicy.cpp
  src/justify/declpolicy/JustificationPagePolicy.cpp
  src/justify/declpolicy/JustificationCatalog.cpp
)

if(DIGITALKHATT_ENABLE_LEGACY_JUSTIFIERS)
  target_sources(digitalkhatt_justify PRIVATE src/justify/FeatureJustifier.cpp)
  target_compile_definitions(digitalkhatt_justify PUBLIC DIGITALKHATT_ENABLE_LEGACY_JUSTIFIERS=1)
endif()

target_include_directories(digitalkhatt_justify PUBLIC ${digitalkhatt_includes})
target_compile_features(digitalkhatt_justify PUBLIC cxx_std_20)
target_link_libraries(digitalkhatt_justify PUBLIC harfbuzz PRIVATE digitalkhatt_core)

include(CTest)
if(BUILD_TESTING)
  add_executable(digitalkhatt_test_madina_basmala tests/qurantext/MadinaBasmalaTest.cpp)
  target_compile_features(digitalkhatt_test_madina_basmala PRIVATE cxx_std_17)
  add_test(NAME digitalkhatt.madina_basmala COMMAND digitalkhatt_test_madina_basmala)

  add_executable(digitalkhatt_test_decl_policy
    tests/declpolicy/DeclPolicyTest.cpp
  )
  target_compile_features(digitalkhatt_test_decl_policy PRIVATE cxx_std_20)
  target_link_libraries(digitalkhatt_test_decl_policy PRIVATE digitalkhatt_justify)
  add_test(NAME digitalkhatt.decl_policy COMMAND digitalkhatt_test_decl_policy)

  add_executable(digitalkhatt_test_line_policy tests/declpolicy/JustificationLinePolicyTest.cpp)
  target_compile_features(digitalkhatt_test_line_policy PRIVATE cxx_std_20)
  target_link_libraries(digitalkhatt_test_line_policy PRIVATE digitalkhatt_justify)
  add_test(NAME digitalkhatt.line_policy COMMAND digitalkhatt_test_line_policy)
  add_executable(digitalkhatt_test_page_policy tests/declpolicy/JustificationPagePolicyTest.cpp)
  target_compile_features(digitalkhatt_test_page_policy PRIVATE cxx_std_20)
  target_link_libraries(digitalkhatt_test_page_policy PRIVATE digitalkhatt_justify)
  add_test(NAME digitalkhatt.page_policy COMMAND digitalkhatt_test_page_policy)

  add_executable(digitalkhatt_test_measurement_features tests/justify/MeasurementFeaturesTest.cpp)
  target_link_libraries(digitalkhatt_test_measurement_features PRIVATE digitalkhatt_justify)
  add_test(NAME digitalkhatt.measurement_features COMMAND digitalkhatt_test_measurement_features)

  add_executable(digitalkhatt_test_shrink_features tests/justify/ShrinkFeaturesTest.cpp)
  target_link_libraries(digitalkhatt_test_shrink_features PRIVATE digitalkhatt_justify)
  add_test(NAME digitalkhatt.shrink_features COMMAND digitalkhatt_test_shrink_features)
endif()


# ---------------------------------------------------------------------------
# digitalkhatt_geometry — Qt-free 2D geometry / GJK-EPA collision library
#
# Polygon/AABB math, cubic-to-polygon tessellation (via polypartition and
# Clipper2), and convex-vs-convex contact queries. Depends on mplib only for
# the mp_graphic_object/mp_fill_object glyph outline structs consumed by
# getGlyphCubic. No Qt.
# ---------------------------------------------------------------------------

add_library(digitalkhatt_geometry
  src/geometry/geometry.cpp
  src/geometry/gjk_epa.cpp
  src/geometry/polypartition.cpp
)

target_include_directories(digitalkhatt_geometry PUBLIC ${digitalkhatt_includes})
target_compile_features(digitalkhatt_geometry PUBLIC cxx_std_20)
target_link_libraries(digitalkhatt_geometry PUBLIC mplib PRIVATE Clipper2::Clipper2)

if(BUILD_TESTING)
  add_executable(digitalkhatt_test_gjk_epa tests/geometry/GjkEpaTest.cpp)
  target_link_libraries(digitalkhatt_test_gjk_epa PRIVATE digitalkhatt_geometry)
  add_test(NAME digitalkhatt.gjk_epa COMMAND digitalkhatt_test_gjk_epa)
  add_executable(digitalkhatt_test_geometry_buffer tests/geometry/GeometryBufferTest.cpp)
  target_link_libraries(digitalkhatt_test_geometry_buffer PRIVATE digitalkhatt_geometry)
  add_test(NAME digitalkhatt.geometry_buffer COMMAND digitalkhatt_test_geometry_buffer)
endif()


# ---------------------------------------------------------------------------
# digitalkhatt_layout — Qt-free XPBD collision-avoidance / mark-positioning
# solver (ported from src/Layout/optimize_layout.cpp). Depends on
# digitalkhatt_geometry (GeometrySet/GJK-EPA contacts) and digitalkhatt_core
# (GlyphLayoutInfo/LineLayoutInfo). No Qt.
# ---------------------------------------------------------------------------

add_library(digitalkhatt_layout
  src/layout/GlyphInstance.cpp
  src/layout/OptParamValidation.cpp
  src/layout/SolverContext.cpp
  src/layout/GapConstraint.cpp
  src/layout/CollisionReport.cpp
  src/layout/MarkClassifier.cpp
  src/layout/OptimizeLayout.cpp
  src/layout/TopMarkStack.cpp
  src/layout/BelowMarkPlacement.cpp
  src/layout/PlacementAudit.cpp
  src/layout/constraints/YlaneConstraint.cpp
  src/layout/constraints/HorizontalOrderConstraint.cpp
  src/layout/constraints/DotWidthWithinBaseConstraint.cpp
  src/layout/constraints/WaqfAlignXConstraint.cpp
  src/layout/constraints/WaqfPlacementConstraint.cpp
  src/layout/constraints/WaqfEscapeConstraint.cpp
  src/layout/constraints/HardStayAboveConstraint.cpp
  src/layout/constraints/HardStayBelowConstraint.cpp
  src/layout/constraints/MarkFrameConstraint.cpp
  src/layout/constraints/MatchMarkPositionWithOffsetConstraint.cpp
  src/layout/constraints/VerticalStackAlignConstraint.cpp
  src/layout/constraints/SqueezeCenterConstraint.cpp
  src/layout/constraints/StackOrderConstraint.cpp
  src/layout/constraints/CompactMarkConstraint.cpp
  src/layout/RehWawMarkPlacement.cpp
  src/layout/WaqfMarkPlacement.cpp
  src/layout/constraints/BaseVicinityConstraint.cpp
  src/layout/constraints/BowlClusterConstraint.cpp
)

target_include_directories(digitalkhatt_layout PUBLIC ${digitalkhatt_includes})
target_compile_features(digitalkhatt_layout PUBLIC cxx_std_20)
target_link_libraries(digitalkhatt_layout PUBLIC digitalkhatt_geometry digitalkhatt_core)

if(BUILD_TESTING)
  add_executable(digitalkhatt_test_broadphase tests/layout/BroadphaseTest.cpp)
  target_link_libraries(digitalkhatt_test_broadphase PRIVATE digitalkhatt_layout)
  add_test(NAME digitalkhatt.broadphase COMMAND digitalkhatt_test_broadphase)
  add_executable(digitalkhatt_test_placement_safety tests/layout/PlacementSafetyTest.cpp)
  target_link_libraries(digitalkhatt_test_placement_safety PRIVATE digitalkhatt_layout)
  add_test(NAME digitalkhatt.placement_safety COMMAND digitalkhatt_test_placement_safety)
  add_executable(digitalkhatt_test_top_mark_stack tests/layout/TopMarkStackTest.cpp)
  target_link_libraries(digitalkhatt_test_top_mark_stack PRIVATE digitalkhatt_layout)
  add_test(NAME digitalkhatt.top_mark_stack COMMAND digitalkhatt_test_top_mark_stack)
  add_executable(digitalkhatt_test_waqf_escape tests/layout/WaqfEscapeTest.cpp)
  target_link_libraries(digitalkhatt_test_waqf_escape PRIVATE digitalkhatt_layout)
  add_test(NAME digitalkhatt.waqf_escape COMMAND digitalkhatt_test_waqf_escape)
endif()


# ---------------------------------------------------------------------------
# digitalkhatt_otlayout — Qt-free OpenType layout and font generation engine
# ---------------------------------------------------------------------------

find_package(FLEX REQUIRED)
find_package(BISON REQUIRED)

include(FetchContent)
FetchContent_Declare(
  glaze
  GIT_REPOSITORY https://github.com/stephenberry/glaze.git
  GIT_TAG v7.5.0
  GIT_SHALLOW TRUE
  FIND_PACKAGE_ARGS 7.5.0
)
FetchContent_MakeAvailable(glaze)

set(OTLAYOUT_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/src/otlayout)
set(OTLAYOUT_GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/otlayout/FeaParser)
file(MAKE_DIRECTORY ${OTLAYOUT_GENERATED_DIR})

BISON_TARGET(OtLayoutFeaParser
  ${OTLAYOUT_ROOT}/FeaParser/parser.y
  ${OTLAYOUT_GENERATED_DIR}/parser.cpp
  VERBOSE
)
FLEX_TARGET(OtLayoutFeaScanner
  ${OTLAYOUT_ROOT}/FeaParser/scanner.l
  ${OTLAYOUT_GENERATED_DIR}/scanner.cpp
)
ADD_FLEX_BISON_DEPENDENCY(OtLayoutFeaScanner OtLayoutFeaParser)

# SHARED on native platforms, where khattfont/madinaotfont/etc. consume it as
# an installed shared library via find_package(digitalkhatt_otlayout CONFIG).
# Under Emscripten a SHARED lib becomes a runtime-loaded "side module" (a
# separate .so the wasm executable fetches over the network at startup) --
# digitalkhattwasm is the browser consumer and nothing deploys that .so
# alongside it, so build it as a plain statically-linked-in library there
# instead.
set(DIGITALKHATT_OTLAYOUT_LIB_TYPE SHARED)
if (EMSCRIPTEN)
  set(DIGITALKHATT_OTLAYOUT_LIB_TYPE STATIC)
endif()

add_library(digitalkhatt_otlayout ${DIGITALKHATT_OTLAYOUT_LIB_TYPE}
  src/project/FontProfile.cpp
  src/project/GlyphSources.cpp
  src/otlayout/automedina/automedina.cpp
  src/otlayout/FeaParser/driver.cpp
  src/otlayout/FeaParser/feaast.cpp
  src/otlayout/FeaParser/just.cpp
  src/otlayout/FeaParser/fsm.cpp
  src/otlayout/FeaParser/ComplexChainCompiler.cpp
  src/otlayout/FeaParser/ComplexChainGraph.cpp
  src/otlayout/FeaParser/ComplexChainReplay.cpp
  src/otlayout/FeaParser/ComplexChainRegisters.cpp
  src/otlayout/FeaParser/ComplexChainDraft.cpp
  src/otlayout/FeaParser/ComplexChainPrefix.cpp
  src/otlayout/FeaParser/ComplexChainTDFA.cpp
  ${BISON_OtLayoutFeaParser_OUTPUTS}
  ${FLEX_OtLayoutFeaScanner_OUTPUTS}
  src/otlayout/qurantext/surahs.cpp
  src/otlayout/Layout/JustificationContext.cpp
  src/otlayout/Layout/GlyphVis.cpp
  src/otlayout/Layout/PlacementPipeline.cpp
  src/otlayout/Layout/SaveCollision.cpp
  src/otlayout/Layout/MushafLayout.cpp
  src/otlayout/Layout/MushafRunOptions.cpp
  src/otlayout/Layout/Lookup.cpp
  src/otlayout/Layout/LookupList.cpp
  src/otlayout/Layout/LookupPatterns.cpp
  src/otlayout/Layout/OtLayout.cpp
  src/otlayout/Layout/Subtable.cpp
  src/otlayout/Layout/ComplexChainSubtable.cpp
  src/otlayout/Layout/to_opentype.cpp
  src/otlayout/Layout/FSMDriver.cpp
  src/otlayout/Layout/just_features.cpp
  src/otlayout/Layout/gllobal_strings.cpp
)
add_library(digitalkhatt::otlayout ALIAS digitalkhatt_otlayout)

set(otlayout_install_include "${CMAKE_INSTALL_INCLUDEDIR}/digitalkhatt/otlayout")
foreach(subdir IN ITEMS "." Layout FeaParser automedina)
  target_include_directories(digitalkhatt_otlayout PUBLIC
    "$<BUILD_INTERFACE:${OTLAYOUT_ROOT}/${subdir}>"
    "$<INSTALL_INTERFACE:${otlayout_install_include}/${subdir}>")
endforeach()
target_include_directories(digitalkhatt_otlayout PUBLIC "$<BUILD_INTERFACE:${OTLAYOUT_GENERATED_DIR}>")
target_include_directories(digitalkhatt_otlayout PRIVATE ${FLEX_INCLUDE_DIRS})
target_compile_features(digitalkhatt_otlayout PUBLIC cxx_std_20)
target_compile_options(digitalkhatt_otlayout PRIVATE
  $<$<CXX_COMPILER_ID:MSVC>:/utf-8>
)
target_compile_definitions(digitalkhatt_otlayout PRIVATE
  HB_NO_PRAGMA_GCC_DIAGNOSTIC_ERROR
)
target_link_libraries(digitalkhatt_otlayout PUBLIC
  harfbuzz
  mplib
  digitalkhatt_core
  digitalkhatt_justify
  digitalkhatt_geometry
  digitalkhatt_layout
  glaze::glaze
)
set_target_properties(digitalkhatt_otlayout PROPERTIES
  DIGITALKHATT_RESOURCE_DIR "${DIGITALKHATT_ENGINE_RESOURCES}"
  POSITION_INDEPENDENT_CODE ON
  WINDOWS_EXPORT_ALL_SYMBOLS ON
)

add_library(digitalkhatt_layout_export STATIC src/otlayout/Layout/WholeGlyphLayout.cpp)
target_include_directories(digitalkhatt_layout_export PUBLIC include)
target_link_libraries(digitalkhatt_layout_export PUBLIC digitalkhatt::otlayout)

if(NOT EMSCRIPTEN)
  include(cmake/Package.cmake)

  add_library(digitalkhatt_pdf src/pdf/ViolationReportWriter.cpp src/pdf/ViolationReportWeb.cpp src/pdf/MushafPdfWriter.cpp)
  add_library(digitalkhatt::pdf ALIAS digitalkhatt_pdf)
  target_include_directories(digitalkhatt_pdf PUBLIC include)
  target_compile_features(digitalkhatt_pdf PUBLIC cxx_std_20)
  target_link_libraries(digitalkhatt_pdf PUBLIC digitalkhatt::otlayout PDFHummus::PDFWriter)

  if(BUILD_TESTING)
    add_executable(digitalkhatt_test_lookup_list tests/otlayout/LookupListTest.cpp)
    target_link_libraries(digitalkhatt_test_lookup_list PRIVATE digitalkhatt::otlayout)
    add_test(NAME digitalkhatt.lookup_list COMMAND digitalkhatt_test_lookup_list)

    add_executable(digitalkhatt_test_mushaf_settings tests/layout/MushafSettingsTest.cpp)
    target_link_libraries(digitalkhatt_test_mushaf_settings PRIVATE digitalkhatt::otlayout)
    add_test(NAME digitalkhatt.mushaf_settings COMMAND digitalkhatt_test_mushaf_settings)
    add_executable(digitalkhatt_test_mushaf_layout tests/layout/MushafLayoutTest.cpp)
    target_link_libraries(digitalkhatt_test_mushaf_layout PRIVATE digitalkhatt::otlayout ${DIGITALKHATT_SQLITE3_LIBRARY})
    add_test(NAME digitalkhatt.mushaf_layout COMMAND digitalkhatt_test_mushaf_layout)
    if(EXISTS "${DIGITALKHATT_QURAN_DATABASE}")
      add_test(NAME digitalkhatt.mushaf_corpus COMMAND digitalkhatt_test_mushaf_layout
        "${DIGITALKHATT_QURAN_DATABASE}")
    endif()
  endif()

  add_executable(digitalkhatt_test_singlepos_functions tests/otlayout/SinglePosFunctionTest.cpp)
  target_link_libraries(digitalkhatt_test_singlepos_functions PRIVATE digitalkhatt::otlayout)
  target_compile_definitions(digitalkhatt_test_singlepos_functions PRIVATE
    DIGITALKHATT_METAFONT_RESOURCES="${DIGITALKHATT_ENGINE_RESOURCES}/metafont"
  )
  if(DIGITALKHATT_BUILD_FONT_PROJECTS AND EXISTS "${CMAKE_SOURCE_DIR}/madinafont/madina.mp")
    if(BUILD_TESTING)
      add_executable(digitalkhatt_test_mark_anchor_resolution tests/otlayout/MarkAnchorResolutionTest.cpp)
      target_link_libraries(digitalkhatt_test_mark_anchor_resolution PRIVATE digitalkhatt::otlayout)
      target_compile_definitions(digitalkhatt_test_mark_anchor_resolution PRIVATE
        DIGITALKHATT_METAFONT_RESOURCES="${DIGITALKHATT_ENGINE_RESOURCES}/metafont")
      add_dependencies(digitalkhatt_test_mark_anchor_resolution madina_font)
      add_test(NAME digitalkhatt.mark_anchor_resolution COMMAND digitalkhatt_test_mark_anchor_resolution
        "${CMAKE_SOURCE_DIR}/madinafont/madina.mp")
      add_executable(digitalkhatt_test_jtst_width tests/otlayout/JtstWidthTest.cpp)
      target_link_libraries(digitalkhatt_test_jtst_width PRIVATE digitalkhatt::otlayout)
      target_compile_definitions(digitalkhatt_test_jtst_width PRIVATE
        DIGITALKHATT_METAFONT_RESOURCES="${DIGITALKHATT_ENGINE_RESOURCES}/metafont")
      add_dependencies(digitalkhatt_test_jtst_width madina_font)
      add_test(NAME digitalkhatt.jtst_width COMMAND digitalkhatt_test_jtst_width
        "${CMAKE_SOURCE_DIR}/madinafont/madina.mp" "${CMAKE_CURRENT_SOURCE_DIR}/tests/otlayout/jtst-width.fea")
      add_executable(digitalkhatt_test_complex_chain tests/otlayout/ComplexChainTest.cpp)
      target_link_libraries(digitalkhatt_test_complex_chain PRIVATE digitalkhatt::otlayout)
      target_compile_definitions(digitalkhatt_test_complex_chain PRIVATE
        DIGITALKHATT_METAFONT_RESOURCES="${DIGITALKHATT_ENGINE_RESOURCES}/metafont")
      add_dependencies(digitalkhatt_test_complex_chain madina_font)
      add_test(NAME digitalkhatt.complex_chain COMMAND digitalkhatt_test_complex_chain
        "${CMAKE_SOURCE_DIR}/madinafont/madina.mp" "${CMAKE_CURRENT_SOURCE_DIR}/tests/otlayout/complex-chain-registers.fea")
      add_test(NAME digitalkhatt.complex_chain.backlinks COMMAND digitalkhatt_test_complex_chain
        "${CMAKE_SOURCE_DIR}/madinafont/madina.mp" "${CMAKE_CURRENT_SOURCE_DIR}/tests/otlayout/complex-chain-registers.fea" backlinks)
      add_test(NAME digitalkhatt.complex_chain.position COMMAND digitalkhatt_test_complex_chain
        "${CMAKE_SOURCE_DIR}/madinafont/madina.mp" "${CMAKE_CURRENT_SOURCE_DIR}/tests/otlayout/complex-chain-position.fea" position)
      foreach(mode eager lookahead selective)
        add_test(NAME digitalkhatt.complex_chain.${mode} COMMAND digitalkhatt_test_complex_chain
          "${CMAKE_SOURCE_DIR}/madinafont/madina.mp" "${CMAKE_CURRENT_SOURCE_DIR}/tests/otlayout/complex-chain.fea" ${mode})
      endforeach()
      add_executable(digitalkhatt_bench_complex_chain EXCLUDE_FROM_ALL tests/otlayout/ComplexChainBenchmark.cpp)
      target_link_libraries(digitalkhatt_bench_complex_chain PRIVATE digitalkhatt::otlayout)
      target_compile_definitions(digitalkhatt_bench_complex_chain PRIVATE
        DIGITALKHATT_METAFONT_RESOURCES="${DIGITALKHATT_ENGINE_RESOURCES}/metafont")
      add_dependencies(digitalkhatt_bench_complex_chain madina_font)
      add_executable(digitalkhatt_test_lookup_patterns tests/otlayout/LookupPatternsTest.cpp)
      target_link_libraries(digitalkhatt_test_lookup_patterns PRIVATE digitalkhatt::otlayout)
      target_compile_definitions(digitalkhatt_test_lookup_patterns PRIVATE
        DIGITALKHATT_METAFONT_RESOURCES="${DIGITALKHATT_ENGINE_RESOURCES}/metafont")
      add_dependencies(digitalkhatt_test_lookup_patterns madina_font)
      add_test(NAME digitalkhatt.lookup_patterns COMMAND digitalkhatt_test_lookup_patterns
        "${CMAKE_SOURCE_DIR}/madinafont/madina.mp")
    endif()
    add_library(digitalkhatt_test_singlepos_font SHARED tests/otlayout/SinglePosTestFont.cpp)
    target_include_directories(digitalkhatt_test_singlepos_font PRIVATE "${CMAKE_SOURCE_DIR}/madinafont")
    target_link_libraries(digitalkhatt_test_singlepos_font PRIVATE madina_font digitalkhatt::otlayout)
    set_target_properties(digitalkhatt_test_singlepos_font PROPERTIES
      OUTPUT_NAME singlepostest DEBUG_POSTFIX d)
    target_compile_definitions(digitalkhatt_test_singlepos_functions PRIVATE
      DIGITALKHATT_SINGLEPOS_TEST_FONT="$<TARGET_FILE:digitalkhatt_test_singlepos_font>")
    add_dependencies(digitalkhatt_test_singlepos_functions digitalkhatt_test_singlepos_font)
    add_test(NAME digitalkhatt.singlepos_functions COMMAND digitalkhatt_test_singlepos_functions
      "${CMAKE_SOURCE_DIR}/madinafont/madina.mp")
    # The temporary fixture cannot resolve Madina's generated shrink include.
    set_tests_properties(digitalkhatt.singlepos_functions PROPERTIES DISABLED TRUE)
  endif()
endif()

if(BUILD_TESTING AND NOT EMSCRIPTEN)
  add_executable(digitalkhatt_test_glyph_shipout tests/project/GlyphShipoutTest.cpp)
  target_link_libraries(digitalkhatt_test_glyph_shipout PRIVATE digitalkhatt::otlayout)
  add_test(NAME digitalkhatt.glyph_shipout COMMAND digitalkhatt_test_glyph_shipout
    "${DIGITALKHATT_ENGINE_RESOURCES}/metafont")
  if(DIGITALKHATT_BUILD_FONT_PROJECTS AND EXISTS "${CMAKE_SOURCE_DIR}/madinafont/madina.mp")
    add_dependencies(digitalkhatt_test_glyph_shipout madina_font)
    add_test(NAME digitalkhatt.shipped_parameter_ranges COMMAND digitalkhatt_test_glyph_shipout
      "${DIGITALKHATT_ENGINE_RESOURCES}/metafont" "${CMAKE_SOURCE_DIR}/madinafont/madina.mp")
  endif()
  add_executable(digitalkhatt_test_glyph_sources tests/project/GlyphSourcesTest.cpp)
  target_link_libraries(digitalkhatt_test_glyph_sources PRIVATE digitalkhatt::otlayout)
  add_test(NAME digitalkhatt.glyph_sources COMMAND digitalkhatt_test_glyph_sources)
endif()
