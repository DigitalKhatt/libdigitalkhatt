set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_executable(digitalkhatt_generate_quran_text generate_quran_text.cpp MushafCorpus.cpp)
target_link_libraries(digitalkhatt_generate_quran_text PRIVATE
  digitalkhatt::otlayout ${DIGITALKHATT_SQLITE3_LIBRARY})
target_compile_definitions(digitalkhatt_generate_quran_text PRIVATE
  DIGITALKHATT_QURAN_DATABASE="${DIGITALKHATT_QURAN_DATABASE}"
)

add_executable(digitalkhatt_generate_mushaf generate_mushaf.cpp MushafCorpus.cpp)
target_link_libraries(digitalkhatt_generate_mushaf PRIVATE
  digitalkhatt::pdf digitalkhatt_layout_export ${DIGITALKHATT_SQLITE3_LIBRARY})
target_compile_definitions(digitalkhatt_generate_mushaf PRIVATE
  DIGITALKHATT_METAFONT_RESOURCES="${DIGITALKHATT_ENGINE_RESOURCES}/metafont"
  DIGITALKHATT_QURAN_DATABASE="${DIGITALKHATT_QURAN_DATABASE}"
  DIGITALKHATT_PDF_RESOURCES="${DIGITALKHATT_ENGINE_RESOURCES}"
  DIGITALKHATT_LAYOUT_LIBRARY="$<TARGET_FILE:digitalkhatt_otlayout>"
)

add_executable(digitalkhatt_generate_opentype generate_opentype.cpp)
target_link_libraries(digitalkhatt_generate_opentype PRIVATE digitalkhatt::otlayout)
target_compile_definitions(digitalkhatt_generate_opentype PRIVATE
  DIGITALKHATT_METAFONT_RESOURCES="${DIGITALKHATT_ENGINE_RESOURCES}/metafont"
)

add_executable(digitalkhatt_compare_mushaf_shaping compare_mushaf_shaping.cpp MushafCorpus.cpp)
target_link_libraries(digitalkhatt_compare_mushaf_shaping PRIVATE
  digitalkhatt::otlayout ${DIGITALKHATT_SQLITE3_LIBRARY})
# The probes drive the justification internals directly.
target_include_directories(digitalkhatt_compare_mushaf_shaping PRIVATE
  "${PROJECT_SOURCE_DIR}/engine/src/justify")
target_compile_definitions(digitalkhatt_compare_mushaf_shaping PRIVATE
  DIGITALKHATT_METAFONT_RESOURCES="${DIGITALKHATT_ENGINE_RESOURCES}/metafont"
  DIGITALKHATT_QURAN_DATABASE="${DIGITALKHATT_QURAN_DATABASE}"
)

add_executable(digitalkhatt_compare_extreme_lines compare_extreme_lines.cpp MushafCorpus.cpp MedinaArtwork.cpp)
target_link_libraries(digitalkhatt_compare_extreme_lines PRIVATE
  digitalkhatt::otlayout PDFHummus::PDFWriter ${DIGITALKHATT_SQLITE3_LIBRARY})
if(TARGET PDFHummus::Zlib)
  target_link_libraries(digitalkhatt_compare_extreme_lines PRIVATE PDFHummus::Zlib)
else()
  find_package(ZLIB REQUIRED)
  target_link_libraries(digitalkhatt_compare_extreme_lines PRIVATE ZLIB::ZLIB)
endif()
target_compile_definitions(digitalkhatt_compare_extreme_lines PRIVATE
  HB_NO_PRAGMA_GCC_DIAGNOSTIC_ERROR
  DIGITALKHATT_METAFONT_RESOURCES="${DIGITALKHATT_ENGINE_RESOURCES}/metafont"
  DIGITALKHATT_QURAN_DATABASE="${DIGITALKHATT_QURAN_DATABASE}"
)

if(BUILD_TESTING)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME digitalkhatt.quran_text_export COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/export_text.py"
      "$<TARGET_FILE:digitalkhatt_generate_quran_text>")
  endif()
  add_test(NAME digitalkhatt.comparison_geometry
    COMMAND digitalkhatt_compare_extreme_lines --self-test)
  if(EXISTS "${CMAKE_SOURCE_DIR}/oldmadinafont/oldmadina.mp" AND EXISTS "${DIGITALKHATT_QURAN_DATABASE}")
    if(Python3_Interpreter_FOUND)
      set(pdfkit_test_args)
      if(APPLE)
        find_program(DIGITALKHATT_PDFKIT_SWIFT swift)
        if(DIGITALKHATT_PDFKIT_SWIFT)
          list(APPEND pdfkit_test_args --swift "${DIGITALKHATT_PDFKIT_SWIFT}")
        endif()
      endif()
      add_test(NAME digitalkhatt.mushaf_pdf_export COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/engine/tests/pdf/mushaf_pdf_export.py"
        --mushaf "$<TARGET_FILE:digitalkhatt_generate_mushaf>"
        --font "${CMAKE_SOURCE_DIR}/oldmadinafont/oldmadina.mp" ${pdfkit_test_args})
    endif()
  endif()
  if(DIGITALKHATT_BUILD_FONT_PROJECTS AND EXISTS "${CMAKE_SOURCE_DIR}/madinafont/madina.mp")
    if(Python3_Interpreter_FOUND)
      add_test(NAME digitalkhatt.cli_glyph_sources COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/engine/tests/project/cli_glyph_sources.py"
        --exporter "$<TARGET_FILE:digitalkhatt_generate_opentype>"
        --mushaf "$<TARGET_FILE:digitalkhatt_generate_mushaf>"
        --font "${CMAKE_SOURCE_DIR}/madinafont/madina.mp")
    endif()
  endif()
endif()
