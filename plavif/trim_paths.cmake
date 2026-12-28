# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
#
# Injected via CMAKE_PROJECT_INCLUDE into every CMake project of the build
# (SVT-AV1, libaom, libavif, plavif) so that MSVC does not embed the builder's
# absolute source paths in __FILE__ strings inside the binaries.
#
# PLAVIF_TRIM_ROOT is passed by build.ps1 at configure time and is never
# hard-coded in the repository.
#
# Do not test MSVC here: SVT-AV1 calls project(... LANGUAGES NONE) and enables
# C/CXX later, so MSVC is not defined yet when this file is included.
if(WIN32 AND DEFINED PLAVIF_TRIM_ROOT AND NOT PLAVIF_TRIM_ROOT STREQUAL "")
  file(TO_NATIVE_PATH "${PLAVIF_TRIM_ROOT}" _plavif_trim_root)
  string(REGEX REPLACE "[/\\\\]+$" "" _plavif_trim_root "${_plavif_trim_root}")
  # Appending to the language flags works for every project, including
  # SVT-AV1 which enables C/CXX after project().
  foreach(_plavif_lang IN ITEMS C CXX)
    if(NOT CMAKE_${_plavif_lang}_FLAGS MATCHES "d1trimfile")
      set(CMAKE_${_plavif_lang}_FLAGS
          "${CMAKE_${_plavif_lang}_FLAGS} \"/d1trimfile:${_plavif_trim_root}\"")
    endif()
  endforeach()
  add_compile_options(
    "$<$<COMPILE_LANGUAGE:C,CXX>:/d1trimfile:${_plavif_trim_root}>")
endif()
