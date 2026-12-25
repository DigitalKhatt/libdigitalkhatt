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
include(BrowserModule.cmake)
digitalkhatt_browser_module(digitalkhattwasm)

# A static host supplies the font factory registry. Keep the dynamic plugin
# build available when building libdigitalkhatt independently.
if(DIGITALKHATTWASM_FONT_REGISTRY)
  target_sources(digitalkhattwasm PRIVATE "${DIGITALKHATTWASM_FONT_REGISTRY}")
  target_compile_definitions(digitalkhattwasm PRIVATE DIGITALKHATTWASM_STATIC_FONTS)
  return()
endif()

# Naming the side modules at link time lets Emscripten keep exactly the
# imports they use. Without a font list, export the runtime for dlopen().
option(DIGITALKHATTWASM_LOAD_TIME_LINK "Link the specified font side modules at startup" ON)
if(DIGITALKHATTWASM_LOAD_TIME_LINK AND DIGITALKHATTWASM_FONT_MODULES)
  target_link_options(digitalkhattwasm PRIVATE -sMAIN_MODULE=2)
  target_link_libraries(digitalkhattwasm PRIVATE ${DIGITALKHATTWASM_FONT_MODULES})
else()
  target_link_options(digitalkhattwasm PRIVATE -sMAIN_MODULE=1)
endif()
