# Precompiled header for the engine's sources: about 2.5 times faster builds on
# Windows and 3.4 times on Linux. On by default (ENGINE); OFF builds without it.
#
# SCFA_PCH=STD      the standard headers most sources include
# SCFA_PCH=ENGINE   those plus the reflection and container headers
#
# Call scfa_precompile after the per-source settings: a source with its own
# defines or options can't share the header, and neither can third-party code.

set(SCFA_PCH "ENGINE" CACHE STRING "Precompiled header for the engine's sources: OFF, STD or ENGINE")
set_property(CACHE SCFA_PCH PROPERTY STRINGS OFF STD ENGINE)

function(scfa_precompile target)
  if(SCFA_PCH STREQUAL "OFF")
    return()
  endif()
  set(_headers
    <algorithm> <cmath> <cstddef> <cstdint> <cstdio> <cstdlib> <cstring>
    <limits> <new> <stdexcept> <string> <typeinfo> <vector>)
  # With the compiler cache on Windows the text of the header names no folder, so that another checkout finds the
  # objects: the compiler then looks for these in the folders of the command (cmake/ScfaCompilerCache.cmake).
  set(_before "${PROJECT_SOURCE_DIR}/src/")
  set(_after "")
  if(SCFA_PCH_WITH_CACHE)
    set(_before "<")
    set(_after ">")
    set_property(TARGET ${target} PROPERTY DISABLE_PRECOMPILE_HEADERS OFF)
  endif()
  if(SCFA_PCH STREQUAL "ENGINE")
    foreach(_header reflection/Reflection.h containers/String.h utils/Global.h utils/Logging.h)
      list(APPEND _headers "${_before}scfa/core/${_header}${_after}")
    endforeach()
  endif()
  foreach(_header IN LISTS _headers)
    target_precompile_headers(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${_header}>")
  endforeach()

  get_target_property(_sources ${target} SOURCES)
  get_target_property(_source_dir ${target} SOURCE_DIR)
  foreach(_src IN LISTS _sources)
    get_filename_component(_full "${_src}" ABSOLUTE BASE_DIR "${_source_dir}")
    get_source_file_property(_defs "${_src}" COMPILE_DEFINITIONS)
    get_source_file_property(_opts "${_src}" COMPILE_OPTIONS)
    if(_defs OR _opts OR NOT _full MATCHES "^${PROJECT_SOURCE_DIR}/src/")
      set_property(SOURCE "${_src}" PROPERTY SKIP_PRECOMPILE_HEADERS ON)
    endif()
  endforeach()
endfunction()
