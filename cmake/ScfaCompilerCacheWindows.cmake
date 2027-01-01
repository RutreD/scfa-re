# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
# Engine addition: https://github.com/Draiget/scfa-re/issues/905

# The part of ScfaCompilerCache.cmake for clang-cl: ccache with cmake/ScfaCompile.cpp in the place of the two scripts.
# It builds the program and says how clang-cl gets a path, or sets SCFA_NO_CCACHE to the reason why there is no cache.
# It comes before the settings of the compiler, because the stored profile names a source as clang-cl gets it.

# The program is one more source to compile at the configure, once: its name says what it was made from, and a changed
# one makes every object anew.
file(MD5 "${CMAKE_CURRENT_LIST_DIR}/ScfaCompile.cpp" _scfa_program)
file(MD5 "${CMAKE_CURRENT_LIST_DIR}/ScfaCompile.h" _scfa_rules)
string(MD5 _scfa_program "${_scfa_program} ${_scfa_rules} ${CMAKE_CXX_COMPILER} ${CMAKE_CXX_COMPILER_VERSION}")
set(_scfa_program "${CMAKE_BINARY_DIR}/CMakeFiles/scfa-compile-${_scfa_program}.exe")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/ScfaCompile.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ScfaCompile.h")

file(REAL_PATH "${PROJECT_SOURCE_DIR}" _scfa_checkout)
file(REAL_PATH "${CMAKE_BINARY_DIR}" _scfa_build)
cmake_path(RELATIVE_PATH _scfa_checkout BASE_DIRECTORY "${_scfa_build}" OUTPUT_VARIABLE _scfa_from_build)
if(SCFA_MODE STREQUAL "RECORD")
  set(SCFA_NO_CCACHE "a profile that is recorded names each source by its whole path (cmake/ScfaPgoNames.cmake)")
elseif(SCFA_MODE STREQUAL "COVERAGE")
  set(SCFA_NO_CCACHE "no object of a build for coverage comes from the cache (cmake/ScfaCompile.h)")
elseif(NOT _scfa_from_build MATCHES "^\\.\\.(/\\.\\.)*$")
  set(SCFA_NO_CCACHE "the build folder is not in the checkout, so an object cannot name both without a whole path")
elseif(NOT EXISTS "${_scfa_program}")
  set(CMAKE_TRY_COMPILE_CONFIGURATION Release)
  try_compile(_scfa_compiled SOURCES "${CMAKE_CURRENT_LIST_DIR}/ScfaCompile.cpp" CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON NO_CACHE COPY_FILE "${_scfa_program}" OUTPUT_VARIABLE _scfa_said)
  unset(CMAKE_TRY_COMPILE_CONFIGURATION)
  if(NOT _scfa_compiled)
    file(WRITE "${_scfa_program}.log" "${_scfa_said}")
    set(SCFA_NO_CCACHE "cmake/ScfaCompile.cpp does not compile: ${_scfa_program}.log")
  endif()
endif()
if(SCFA_NO_CCACHE)
  return()
endif()

# The engine keeps its precompiled header (cmake/ScfaPrecompiledHeaders.cmake). Only ScfaCompile.h proves what is in one,
# so no other system may have this.
set(SCFA_PCH_WITH_CACHE ON)

# How clang-cl gets the folder of the checkout, for the names in the stored profile.
set(SCFA_CHECKOUT_AS_COMPILED "${_scfa_from_build}")

# scfa_pgo_profile for these builds: the names in the profile are those of the paths that clang-cl gets, the same in
# each checkout, and so is the name of the file, or ccache would find nothing for another one.
#
# GUARDED(sim-parity): this stands here and not in cmake/ScfaPgoNames.cmake.
#   Why: the text of that file counts in the name of each prepared profile, so in the commands of each released game.
#   Guard: https://github.com/Draiget/scfa-re/blob/master/tests/launch/CompilerCacheRules.cpp
#   To change it: compare the commands of the release presets before and after.
function(scfa_pgo_profile_as_compiled out profile profdata)
  file(MD5 "${profile}" id)
  file(MD5 "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ScfaPgoNames.cmake" names)
  file(MD5 "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" rules)
  set(root "${SCFA_CHECKOUT_AS_COMPILED}")
  set(folder "${CMAKE_BINARY_DIR}/pgo")
  string(MD5 made "${id} ${names} ${rules} ${CMAKE_CXX_COMPILER} ${CMAKE_CXX_COMPILER_VERSION} ${root}")
  set(local "${folder}/profile-${made}.profdata")
  set(${out} "${local}" PARENT_SCOPE)
  if(EXISTS "${local}")
    return()
  endif()
  # What every build asks of a profile: that it fits this checkout and this compiler.
  scfa_pgo_profile(checked "${profile}" "${profdata}")
  _scfa_pgo_run("${profdata}" merge -text -o "${local}.proftext" "${profile}")
  file(READ "${local}.proftext" text)
  file(MD5 "${profile}" now)
  if(NOT now STREQUAL id)
    message(FATAL_ERROR "${profile} was changed while the build made its own from it. Configure again.")
  endif()
  string(REGEX MATCHALL "[?]A0x{[^}\n]+}" anonymous "${text}")
  list(REMOVE_DUPLICATES anonymous)
  foreach(name IN LISTS anonymous)
    string(REGEX REPLACE "^[?]A0x{(.*)}$" "\\1" file "${name}")
    _scfa_pgo_source_digest(digest "${root}" "${file}")
    if(digest STREQUAL "")
      message(FATAL_ERROR "${root}/${file} has to be 17 to 240 bytes long, or its functions are compiled without a "
        "profile")
    endif()
    set("SCFA_DIGEST/${file}" "${digest}")
  endforeach()
  # All of them at once. The names are full of @, which string(CONFIGURE) would take for its own.
  string(ASCII 1 at)
  string(REPLACE "@" "${at}" text "${text}")
  string(REGEX REPLACE "[?]A0x{([^}\n]+)}" "?A0x\${SCFA_DIGEST/\\1}" text "${text}")
  string(CONFIGURE "${text}" text)
  string(REPLACE "${at}" "@" text "${text}")
  file(WRITE "${local}.proftext" "${text}")
  _scfa_pgo_run("${profdata}" merge -o "${local}.new" "${local}.proftext")
  file(REMOVE "${local}.proftext")
  file(CHMOD "${local}.new" PERMISSIONS OWNER_READ GROUP_READ WORLD_READ)
  file(RENAME "${local}.new" "${local}")
endfunction()
