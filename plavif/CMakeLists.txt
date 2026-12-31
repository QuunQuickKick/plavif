# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
cmake_minimum_required(VERSION 3.20)
project(plavif LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Match the /MT static CRT used by the dependency builds.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

# Paths to the libavif source checkout and the static libraries built by
# build.ps1.
set(LIBAVIF_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../libavif" CACHE PATH "libavif source dir")
set(SVT_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../build/svt/include" CACHE PATH "SVT-AV1 header dir (contains svt-av1/)")
set(AVIF_LIBRARY "${CMAKE_CURRENT_SOURCE_DIR}/../build/libavif/avif.lib" CACHE FILEPATH "libavif static library")
set(SVT_LIBRARY "${CMAKE_CURRENT_SOURCE_DIR}/../build/svt/bin/SvtAv1Enc.lib" CACHE FILEPATH "SVT-AV1 static library")
set(AOM_LIBRARY "${CMAKE_CURRENT_SOURCE_DIR}/../build/aom/aom.lib" CACHE FILEPATH "libaom static library")
get_filename_component(LIBAVIF_ROOT "${LIBAVIF_ROOT}" ABSOLUTE)
get_filename_component(AVIF_LIBRARY "${AVIF_LIBRARY}" ABSOLUTE)
get_filename_component(SVT_LIBRARY "${SVT_LIBRARY}" ABSOLUTE)
get_filename_component(AOM_LIBRARY "${AOM_LIBRARY}" ABSOLUTE)

foreach(_lib IN ITEMS "${AVIF_LIBRARY}" "${SVT_LIBRARY}" "${AOM_LIBRARY}")
  if(NOT EXISTS "${_lib}")
    message(FATAL_ERROR "Required static library not found: ${_lib}")
  endif()
endforeach()
if(NOT EXISTS "${LIBAVIF_ROOT}/include/avif/avif.h")
  message(FATAL_ERROR "libavif headers not found under ${LIBAVIF_ROOT}")
endif()

# The repository-root VERSION file is the single source of truth for the
# version (shared by CMake, build.ps1, the CI workflow and tools/release.ps1).
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION" PLAVIF_VERSION LIMIT_COUNT 1)
if(NOT PLAVIF_VERSION MATCHES [=[^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?(\+[0-9A-Za-z.-]+)?$]=])
  message(FATAL_ERROR "Invalid or missing VERSION file: '${PLAVIF_VERSION}'")
endif()

# Canonical BSD-3-Clause common core vendored at a fixed commit. The snapshot
# and pin file are verified by build.ps1 before configuring.
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../common/pltools-common" "${CMAKE_CURRENT_BINARY_DIR}/pltools-common")

add_executable(plavif WIN32
  src/main.cc
  src/win_decode.cc
  src/encode.cc
  src/rgb_to_yuv.cc
)

target_compile_definitions(plavif PRIVATE
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
  PLAVIF_VERSION="${PLAVIF_VERSION}"
)

target_compile_options(plavif PRIVATE /W4 /utf-8 /permissive-)

target_include_directories(plavif PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${LIBAVIF_ROOT}/include"
  "${SVT_INCLUDE_DIR}"
)

target_link_libraries(plavif PRIVATE
  plcommon
  "${AVIF_LIBRARY}"
  "${SVT_LIBRARY}"
  "${AOM_LIBRARY}"
)

# Also copy the exe next to the build output for convenience.
add_custom_command(TARGET plavif POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "$<TARGET_FILE:plavif>" "${CMAKE_CURRENT_BINARY_DIR}/plavif.exe")
