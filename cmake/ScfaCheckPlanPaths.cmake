# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
# Added in our engine implementation (https://github.com/Draiget/scfa-re/issues/1256): fails when a finished build plan
# names a program, a folder of headers or a library that is neither of the checkout nor of a tool that the build has
# chosen nor of the system. So what a package manager has put on this computer cannot get into the game in silence. On
# macOS each link has to name the folder of its linker, too: else Clang takes the first ld of PATH, and no plan shows it.
#
# On Linux a package of the distribution is a part of the system. Which of them SDL needs, cmake/ScfaSdl.cmake says.
#
#   cmake -DBUILD=<folder that was configured with Ninja> -P cmake/ScfaCheckPlanPaths.cmake
#
# cmake/ScfaCheckPresets.cmake runs it for each preset. Test: tests/launch/plan-paths.cmake.

include("${CMAKE_CURRENT_LIST_DIR}/ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/ScfaGlob.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/ScfaCache.cmake")

get_filename_component(source "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
get_filename_component(BUILD "${BUILD}" ABSOLUTE)
if(NOT EXISTS "${BUILD}/build.ninja" OR NOT EXISTS "${BUILD}/CMakeCache.txt")
  message(FATAL_ERROR "${BUILD} has no build plan of Ninja")
endif()

# ---- What a plan may name ----

set(folders "${source}" "${BUILD}")
scfa_cache_dir(cache)
list(APPEND folders "${cache}")
file(STRINGS "${BUILD}/CMakeCache.txt" entries ENCODING UTF-8
  REGEX "^(CMAKE_COMMAND|CMAKE_MAKE_PROGRAM|SCFA_[A-Z0-9_]+|WAYLAND_SCANNER):[A-Z]+=.")
set(programs "")
foreach(entry IN LISTS entries)
  string(REGEX REPLACE "^([^:]*):[A-Z]+=(.*)$" "\\1;\\2" entry "${entry}")
  list(POP_FRONT entry name value)
  if(name STREQUAL "CMAKE_COMMAND")
    get_filename_component(value "${value}" DIRECTORY) # with ctest beside it
    list(APPEND folders "${value}")
  elseif(name MATCHES "^(CMAKE_MAKE_PROGRAM|SCFA_GIT|SCFA_GREP|SCFA_MAKE|WAYLAND_SCANNER)$")
    list(APPEND programs "${value}")
  elseif(name MATCHES "^SCFA_([A-Z0-9_]+_(DIR|NDK|ROOT)|PROFILE_RUNTIME)$") # an option of ours names it, as SCFA_WINSDK_DIR
    string(REGEX REPLACE "/$" "" value "${value}")
    list(APPEND folders "${value}")
  endif()
endforeach()
find_program(ccache ccache NO_CACHE) # only starts the compiler, and has a row there; cmake/ScfaFindCcache.cmake takes it
if(ccache)
  list(APPEND programs "${ccache}")
endif()
scfa_glob_pattern(pattern "${BUILD}")
file(GLOB languages "${pattern}/CMakeFiles/*/CMakeC*Compiler.cmake") # the compiler's release: its programs and headers
foreach(language IN LISTS languages)
  file(STRINGS "${language}" line ENCODING UTF-8 REGEX "^set\\(CMAKE_C(XX)?_COMPILER \"")
  if(line MATCHES "COMPILER \"(.+)/bin/[^/\"]+\"\\)")
    list(APPEND folders "${CMAKE_MATCH_1}")
  endif()
endforeach()
# The system: its headers, its libraries and the shell that Ninja starts commands with.
if(CMAKE_HOST_WIN32)
  file(TO_CMAKE_PATH "$ENV{SystemRoot}" system)
  list(APPEND folders "${system}/system32")
  foreach(name ProgramFiles "ProgramFiles(x86)")
    file(TO_CMAKE_PATH "$ENV{${name}}" system)
    if(system)
      list(APPEND folders "${system}/Microsoft Visual Studio" "${system}/Windows Kits")
    endif()
  endforeach()
  foreach(name VCINSTALLDIR WindowsSdkDir) # a copy of them beside the others
    if(DEFINED ENV{${name}})
      file(TO_CMAKE_PATH "$ENV{${name}}" system)
      string(REGEX REPLACE "/$" "" system "${system}")
      list(APPEND folders "${system}")
    endif()
  endforeach()
elseif(CMAKE_HOST_APPLE)
  list(APPEND folders /Library/Developer/CommandLineTools /System /usr/bin /usr/sbin /usr/lib /bin)
  file(GLOB xcodes "/Applications/Xcode*.app")
  list(APPEND folders ${xcodes})
else()
  list(APPEND folders /usr/include /usr/lib /usr/lib64 /lib /lib64)
  list(APPEND programs /bin/sh /usr/bin/sh)
endif()

set(known "")
foreach(path IN LISTS folders programs)
  if(EXISTS "${path}")
    file(REAL_PATH "${path}" real)
    list(APPEND known "${real}")
  endif()
  if(IS_ABSOLUTE "${path}")
    list(APPEND known "${path}")
  endif()
endforeach()
list(REMOVE_DUPLICATES known)

# ---- What it names ----

if(CMAKE_HOST_APPLE)
  file(STRINGS "${BUILD}/build.ninja" links ENCODING UTF-8 REGEX "^  LINK_FLAGS = ")
  list(FILTER links EXCLUDE REGEX " \"?-B/")
  if(links)
    list(GET links 0 link)
    message(FATAL_ERROR "A link of ${BUILD} does not say which linker it takes (cmake/ScfaPosix.cmake):\n${link}")
  endif()
endif()

set(what "INCLUDES|FLAGS|LANGUAGE_COMPILE_FLAGS|LINK_FLAGS|LINK_LIBRARIES|LINK_PATH|COMMAND|PRE_LINK|POST_BUILD|command")
set(text "")
foreach(file build.ninja CMakeFiles/rules.ninja)
  if(EXISTS "${BUILD}/${file}")
    file(STRINGS "${BUILD}/${file}" lines ENCODING UTF-8 REGEX "^  (${what}) = ")
    list(REMOVE_DUPLICATES lines) # each source of a target has the same
    string(APPEND text " ${lines}")
  endif()
endforeach()
string(REPLACE "$:" ":" text "${text}")
string(REPLACE "$ " " " text "${text}")
string(REGEX REPLACE "[][;]" " " text "${text}")
set(start "[ =,:\"'(]|-I|-L|-F|-B")
set(first "/")
set(rest "[^ \"',:]+")
if(CMAKE_HOST_WIN32) # an option starts with / there, and a path with its drive; case and the kind of slash say nothing
  string(REPLACE "\\" "/" text "${text}")
  string(TOLOWER "${text}" text)
  string(TOLOWER "${known}" known)
  set(start "[^a-z]|-imsvc|-[ilfb]|/i")
  set(first "[a-z]:/")
  set(rest "[^ \"',]+")
endif()
# Each start of a path gets a mark, and loses it when the path is known.
string(REGEX REPLACE "(${start})(${first})" "\\1<path>\\2" text " ${text} ")
foreach(folder IN LISTS known)
  foreach(end "/" " " "\"" "'" ":" ",")
    string(REPLACE "<path>${folder}${end}" "${end}" text "${text}")
  endforeach()
endforeach()
string(REGEX MATCHALL "<path>${rest}" found "${text}")
list(REMOVE_DUPLICATES found)
set(strange "")
foreach(one IN LISTS found)
  string(REPLACE "<path>" "" one "${one}")
  if(one MATCHES "~" AND EXISTS "${one}") # the short name of a folder of Windows
    file(REAL_PATH "${one}" long)
    string(TOLOWER "${long}" long)
    foreach(folder IN LISTS known)
      string(FIND "${long}/" "${folder}/" at)
      if(at EQUAL 0)
        set(one "")
        break()
      endif()
    endforeach()
  endif()
  if(one AND NOT one MATCHES "^(/dev/null$|//)") # // is of an address
    list(APPEND strange "${one}")
  endif()
endforeach()
list(REMOVE_DUPLICATES strange)
list(SORT strange)
if(strange)
  list(LENGTH strange count)
  list(SUBLIST strange 0 40 first)
  list(JOIN first "\n  " first)
  message(FATAL_ERROR "The build plan of ${BUILD} names ${count} paths that are neither of the checkout nor of a tool the "
    "build has chosen nor of the system:\n  ${first}\n"
    "Another computer has something else there, or nothing, and would build another game. Switch off what looks for it "
    "(for SDL3: cmake/ScfaSdl.cmake), or make it a dependency with a row in cmake/settings/tools.cmake.")
endif()
message(STATUS "The build plan names only the checkout, the chosen tools and the system")
