# SPDX-License-Identifier: GPL-3.0-or-later

# CMake wrapper for OpenACELP, whose upstream only provides a plain Makefile
# and no install target. SDRangel's external/CMakeLists.txt copies this file
# into the cloned OpenACELP source tree so the library can be built and
# installed with CMake on Linux, macOS and Windows.

cmake_minimum_required(VERSION 3.17.0)
project(openacelp C)

add_library(openacelp STATIC
    src/oa_dsp.c
    src/oa_bits.c
    src/oa_dec.c
    src/oa_enc.c
    src/oa_tables_tetra.c
)

target_include_directories(openacelp
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

set_target_properties(openacelp PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
    OUTPUT_NAME openacelp
)

if (NOT MSVC)
    # Static library linked into a shared plugin
    set_target_properties(openacelp PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

if (MSVC)
    target_compile_options(openacelp PRIVATE /W3)
else()
    target_compile_options(openacelp PRIVATE -Wall -Wextra)
endif()

install(TARGETS openacelp ARCHIVE DESTINATION lib)
install(FILES include/openacelp.h DESTINATION include)
