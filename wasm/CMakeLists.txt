cmake_minimum_required(VERSION 3.24)
project(digitalkhattwasm LANGUAGES C CXX)

if(NOT EMSCRIPTEN)
  message(FATAL_ERROR "Configure digitalkhattwasm with the Emscripten toolchain.")
endif()

configure_file(../LICENSE LICENSE COPYONLY)
configure_file(../MPLib-NOTICES.txt MPLib-NOTICES.txt COPYONLY)

add_executable(digitalkhattwasm src/digitalkhattwasm.cpp)
if(NOT TARGET digitalkhatt::otlayout)
  add_subdirectory(.. libdigitalkhatt)
endif()
target_link_libraries(digitalkhattwasm PRIVATE digitalkhatt::otlayout)
target_compile_options(digitalkhattwasm PRIVATE -fexceptions)
target_compile_definitions(digitalkhattwasm PRIVATE HB_NO_PRAGMA_GCC_DIAGNOSTIC_ERROR COMPILING_DLL)

# Naming the side modules at link time lets Emscripten keep exactly the
# imports they use. Without a font list, export the runtime for dlopen().
option(DIGITALKHATTWASM_LOAD_TIME_LINK "Link the specified font side modules at startup" ON)
if(DIGITALKHATTWASM_LOAD_TIME_LINK AND DIGITALKHATTWASM_FONT_MODULES)
  target_link_options(digitalkhattwasm PRIVATE -sMAIN_MODULE=2)
  target_link_libraries(digitalkhattwasm PRIVATE ${DIGITALKHATTWASM_FONT_MODULES})
else()
  target_link_options(digitalkhattwasm PRIVATE -sMAIN_MODULE=1)
endif()

target_link_options(digitalkhattwasm PRIVATE
  --bind
  -sDISABLE_EXCEPTION_CATCHING=0
  -sALLOW_MEMORY_GROWTH=1
  # Old Madina expands nested derived glyphs on the shared C++ stack.
  -sSTACK_SIZE=1048576
  "-sEXPORTED_RUNTIME_METHODS=FS,getExceptionMessage"
  -sMODULARIZE=1
  -sEXPORT_ES6=1
  -sENVIRONMENT=web,worker
  $<$<CONFIG:Debug>:-g>)
