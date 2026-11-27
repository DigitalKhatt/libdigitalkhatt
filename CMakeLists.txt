cmake_minimum_required(VERSION 3.24)
project(DigitalKhatt LANGUAGES C CXX)

include(CTest)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(STATICMSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
add_compile_options($<$<CXX_COMPILER_ID:MSVC>:/Zc:__cplusplus>)

set(DIGITALKHATT_ENGINE_RESOURCES "${CMAKE_CURRENT_SOURCE_DIR}/resources")
set(DIGITALKHATT_QURAN_DATABASE "${DIGITALKHATT_ENGINE_RESOURCES}/quran-data.sqlite"
  CACHE FILEPATH "Quran SQLite corpus used by the native Mushaf tools and corpus test")

if(NOT EMSCRIPTEN AND NOT TARGET PDFHummus::PDFWriter)
  include(FetchContent)
  FetchContent_Declare(PDFHummus
    GIT_REPOSITORY https://github.com/galkahana/PDF-Writer.git
    GIT_TAG v4.9.0
    FIND_PACKAGE_ARGS)
  FetchContent_MakeAvailable(PDFHummus)
endif()

if(NOT EMSCRIPTEN)
  find_library(DIGITALKHATT_SQLITE3_LIBRARY NAMES sqlite3 REQUIRED)
endif()

add_subdirectory(lib/harfbuzz harfbuzz)
add_subdirectory(lib/mplib mplib)
add_subdirectory(engine digitalkhatt)

if(EMSCRIPTEN)
  option(DIGITALKHATT_BUILD_WASM "Build the browser bindings" ${PROJECT_IS_TOP_LEVEL})
  if(DIGITALKHATT_BUILD_WASM AND NOT TARGET digitalkhattwasm)
    add_subdirectory(wasm)
  endif()
else()
  option(DIGITALKHATT_BUILD_QT_TOOLS "Build the Qt layout rendering comparison tool" OFF)
  add_subdirectory(tools)
endif()
