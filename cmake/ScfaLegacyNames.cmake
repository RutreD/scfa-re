# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Build options were named FAF_<name> before 2026-12-08 and are SCFA_<name> now. A value given under the old
# name (-DFAF_PCH=OFF on the command line, or an older build folder's cache) is taken over by the new name, and
# the old cache entry goes, so the build folder keeps its settings. Included first by CMakeLists.txt and by the
# script-mode files (cmake -P) that read one of these.
set(_scfa_legacy_options
  ANDROID_STATIC_EXECUTABLES
  ARCH
  ASAN
  CALL_HASH_BUILD
  CONFIG
  COVERAGE
  DEPENDENCIES_DIR
  DEPENDENCIES_ONLY
  DIRECTXTEX_DIR
  DXSDK_DIR
  ENABLE_TRACY
  ENGINE_NUMBER_TEXT
  EXPECT_VERSION
  FA_LUA_DIR
  FETCH_DEPENDENCIES
  FLOWFIELD_PATHING
  FONTFUZZ_SANITIZE
  FREETYPE_DIR
  GTEST_DIR
  GTEST_LIBRARY_DIR
  HEADLESS_LIVE
  LINUX_CLIENT
  LUA_ARENA_SANITIZER
  MSDFGEN_DIR
  NATIVE_DIALECT
  OUT
  OUTPUT_NAME
  PARTICLE_SANITIZE
  PCH
  PGO_GENERATE
  PGO_PROFILE
  POSIX_CLIENT
  ROOT
  SERVER_MODE
  SFD_ASAN
  SFD_ASSET_DIR
  SOFT_X87
  SOURCE_DIR
  X64_LARGE_ADDRESS
  ZSTD_DIR
)
foreach(_name IN LISTS _scfa_legacy_options)
  set(_old "FAF_${_name}")
  set(_new "SCFA_${_name}")
  if(CMAKE_SCRIPT_MODE_FILE)
    if(DEFINED ${_old} AND NOT DEFINED ${_new})
      set(${_new} "${${_old}}")
    endif()
  elseif(DEFINED CACHE{${_old}})
    set(_value "$CACHE{${_old}}")
    get_property(_type CACHE ${_old} PROPERTY TYPE)
    if(NOT _type OR _type STREQUAL "UNINITIALIZED")
      set(_type STRING)
    endif()
    unset(${_old} CACHE)
    set(${_new} "${_value}" CACHE ${_type} "" FORCE)
    message(STATUS "${_old} is ${_new} now: ${_new}=${_value}")
  endif()
endforeach()
unset(_scfa_legacy_options)
# Folders a tree that can't write to its dependencies folder names in the environment: the old spelling counts too.
foreach(_name FREETYPE_DIR GTEST_DIR MSDFGEN_DIR)
  if(NOT DEFINED ENV{SCFA_${_name}} AND DEFINED ENV{FAF_${_name}})
    set(ENV{SCFA_${_name}} "$ENV{FAF_${_name}}")
  endif()
endforeach()
