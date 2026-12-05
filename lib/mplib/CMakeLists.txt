cmake_minimum_required(VERSION 3.24)

project(mplib C CXX)

set(AddedFiles
    AddedFiles/newmp.c
    AddedFiles/newmp.h
    AddedFiles/glyphoutput.h
)

source_group("AddedFiles" FILES ${AddedFiles})

set(Header_Files
    MPFont.h
    MPGlyph.h
    avl.h
    decContext.h
    decNumber.h
    decNumberLocal.h
    mplib.h
    mp_file_access.h
    mplibps.h
    mpmath.h
    mpmathbinary.h
    mpmathdecimal.h
    mpmathdouble.h
    mpmp.h
    mppsout.h
    mpstrings.h
    mpxout.h
)

source_group("Header Files" FILES ${Header_Files})

set(Source_Files
    MPFont.cpp
    MPGlyph.cpp
    avl.c
    decContext.c
    decNumber.c
    mpmath.c
    #mpmathbinary.c
    mpmathdecimal.c
    mpmathdouble.c
    mpstrings.c
    psout.c
    tfmin.c
)

source_group("Source Files" FILES ${Source_Files})

add_library(${PROJECT_NAME} STATIC ${AddedFiles}  ${Source_Files})

if (UNIX)
    target_compile_options(${PROJECT_NAME} PUBLIC -fPIC)
endif (UNIX)

include(GNUInstallDirs)
target_include_directories(${PROJECT_NAME} PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/digitalkhatt/mplib>")

target_compile_options(${PROJECT_NAME} PUBLIC $<$<CXX_COMPILER_ID:GNU>: -Wno-error=incompatible-pointer-types>)
