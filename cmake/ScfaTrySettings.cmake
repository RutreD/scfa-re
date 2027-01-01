# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
# Engine addition: https://github.com/Draiget/scfa-re/issues/610
#
# Tries the options of cmake/settings with the compiler and the linker of this build, once for each set of them:
#   1. Each option is accepted, without a warning. A compiler that does not know one mostly goes on without it.
#   2. In an optimized game they have the effect that they are there for: a virtual call with one target becomes a direct
#      one, across files, and what nobody calls is not in the program. An option can be accepted and do nothing, for
#      example when another one that it needs is missing.
#   3. In an optimized game the static initializers run in the order of the link, which the registrations of the engine
#      rely on: https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaPosixClient.cmake
# The small files of cmake/try become libraries, which are only looked at, so it works for a phone too. Then an option is
# left out on purpose, and the effect has to be gone, and two files are linked the other way round, and the order has to
# turn: else the look itself would see nothing.
#
# GUARDED(speed): the two looks. Everything is in the build folder, and takes about a second.
#   Why: nobody sees that an option does nothing. The game runs as before and is only slower.
#   Guard: https://github.com/Draiget/scfa-re/blob/master/tests/launch/EffectRules.cpp
#   To change it: a new effect needs a text of its own in cmake/try, and an option without which that is another one.
#
# After ScfaApplySettings.cmake, which knows the place and the switches of this build.

include("${CMAKE_CURRENT_LIST_DIR}/ScfaStartOrder.cmake")

set(_scfa_try_folder "${CMAKE_BINARY_DIR}/settings/try")
set(_scfa_try_for everything engine own interpreter programs)
set(_scfa_try_whole_program thinlto direct-calls split-units) # the rows that leave code for the linker to compile

# Sets <out> to the options of <kind> for <language>, without the rows <ARGN>.
function(_scfa_try_options out kind language)
  set(options "")
  foreach(for IN LISTS _scfa_try_for)
    if(NOT for IN_LIST SCFA_${kind}_FOR)
      continue()
    endif()
    scfa_settings_with(rows ${kind} "${SCFA_SWITCHES_ON}" ${for})
    foreach(row IN LISTS rows)
      get_property(languages GLOBAL PROPERTY "SCFA_SETTING_${row}_LANGUAGES")
      if(row IN_LIST ARGN OR (kind STREQUAL "compile" AND NOT language IN_LIST languages))
        continue()
      endif()
      scfa_setting_options(its ${row} "${SCFA_SETTINGS_PLACE}")
      foreach(option IN LISTS its)
        scfa_fill_option(option "${option}" "${SCFA_PGO_PROFILE_USED}" "${CMAKE_BINARY_DIR}/${SCFA_PGO_NAMES_USED}"
          "${PROJECT_SOURCE_DIR}") # the trial runs in another folder than the build
        if(option MATCHES "^(-include |/FI)") # a header of ours, which every source tries
          continue()
        endif()
        if(option MATCHES "^(-[a-z]+) (.+)$") # two words that belong together
          list(APPEND options "${CMAKE_MATCH_1}" "${CMAKE_MATCH_2}")
        else()
          list(APPEND options "${option}")
        endif()
      endforeach()
    endforeach()
  endforeach()
  set(${out} "${options}" PARENT_SCOPE)
endfunction()

# Sets <out> to the command that compiles <source> of cmake/try into <object>, without the rows <ARGN>.
function(_scfa_try_compile out source object)
  set(language CXX)
  set(standard -std=c++23)
  set(own -fno-rtti) # without it the library needs that of the compiler
  if(source MATCHES "[.]c$")
    set(language C)
    set(standard -std=c17)
    set(own "")
  endif()
  if(MSVC)
    list(TRANSFORM standard REPLACE "-std=c" "/std:c")
    string(REPLACE "c++23" "c++latest" standard "${standard}")
    string(REPLACE "-fno-rtti" "/GR-" own "${own}")
    set(to /nologo /c "/Fo${_scfa_try_folder}/${object}")
  else()
    set(to -c -o "${_scfa_try_folder}/${object}")
  endif()
  separate_arguments(flags NATIVE_COMMAND "${CMAKE_${language}_FLAGS}")
  _scfa_try_options(options compile ${language} ${ARGN})
  set(${out} "${CMAKE_${language}_COMPILER}" ${_scfa_try_target} ${flags} ${standard} ${options} ${own}
    "-I${PROJECT_SOURCE_DIR}/src" ${to} -- "${PROJECT_SOURCE_DIR}/cmake/try/${source}" PARENT_SCOPE)
endfunction()

# Sets <out> to the command that links the objects <ARGN> of cmake/try into <library>, without the row <without>. A name
# without .dll is that of a program, for Apple's linker.
function(_scfa_try_link out library without)
  _scfa_try_options(options link CXX ${without})
  list(TRANSFORM ARGN PREPEND "${_scfa_try_folder}/")
  if(MSVC)
    if(SCFA_PGO_GENERATE OR SCFA_COVERAGE)
      # The objects ask for the counters' runtime, which needs the C library. Nobody runs the trial, so the function that
      # asks for it can stand for it.
      set(prefix "_") # before each name of C on 32-bit
      if(SCFA_ARCH_64BIT)
        set(prefix "")
      endif()
      foreach(name IN ITEMS runtime instrument_target)
        list(APPEND options "/alternatename:${prefix}__llvm_profile_${name}=${prefix}__llvm_profile_runtime_user")
      endforeach()
    endif()
    set(alone /nodefaultlib)
    if(SCFA_ASAN) # the objects ask for its runtime, and that for the C library
      separate_arguments(alone NATIVE_COMMAND "${CMAKE_SHARED_LINKER_FLAGS}")
      list(APPEND alone ${SCFA_ASAN_LINK} libcmt.lib libvcruntime.lib libucrt.lib kernel32.lib)
    endif()
    set(${out} "${CMAKE_LINKER}" /nologo /dll /noentry ${alone} "/out:${_scfa_try_folder}/${library}" ${options}
      ${ARGN} PARENT_SCOPE)
    return()
  endif()
  separate_arguments(flags NATIVE_COMMAND "${CMAKE_CXX_FLAGS} ${CMAKE_SHARED_LINKER_FLAGS}")
  set(alone -nostdlib)
  if(APPLE)
    set(alone "") # Apple's linker makes nothing without the library of the system
  endif()
  set(shared -shared)
  if(NOT library MATCHES "[.]dll$")
    set(shared "")
  endif()
  set(${out} "${CMAKE_CXX_COMPILER}" ${_scfa_try_target} ${flags} ${shared} ${alone} ${options} ${ARGN}
    -o "${_scfa_try_folder}/${library}" PARENT_SCOPE)
endfunction()

# Runs the commands in the variables <ARGN> at the same time. Sets <out> to what the failed ones said, "" when none did.
function(_scfa_try_run out)
  set(commands "")
  foreach(name IN LISTS ARGN)
    list(APPEND commands COMMAND ${${name}})
  endforeach()
  execute_process(${commands} WORKING_DIRECTORY "${_scfa_try_folder}" RESULTS_VARIABLE results
    OUTPUT_VARIABLE said ERROR_VARIABLE said)
  set(wrong "")
  foreach(result IN LISTS results)
    if(NOT result STREQUAL "0")
      set(wrong "${said}\n(${result})")
    endif()
  endforeach()
  set(${out} "${wrong}" PARENT_SCOPE)
endfunction()

# Ends configure for the options of <kind>, about which the compiler or the linker <said> something: names the row without
# which it is content.
function(_scfa_try_blame kind said)
  foreach(for IN LISTS _scfa_try_for)
    if(NOT for IN_LIST SCFA_${kind}_FOR)
      continue()
    endif()
    scfa_settings_with(rows ${kind} "${SCFA_SWITCHES_ON}" ${for})
    foreach(row IN LISTS rows)
      if(kind STREQUAL "compile")
        _scfa_try_compile(cxx Call.cpp blame.obj ${row})
        _scfa_try_compile(c Library.c blame-c.obj ${row})
        _scfa_try_run(wrong cxx c)
      else()
        _scfa_try_link(link blame.dll ${row} Call.obj Square.obj Library.obj)
        _scfa_try_run(wrong link)
      endif()
      if(wrong STREQUAL "")
        scfa_glob_pattern(pattern "${PROJECT_SOURCE_DIR}/cmake/settings")
        file(GLOB files RELATIVE "${PROJECT_SOURCE_DIR}" "${pattern}/*.cmake")
        foreach(file IN LISTS files)
          file(STRINGS "${PROJECT_SOURCE_DIR}/${file}" found REGEX "^scfa_setting\\(${row} ")
          if(found)
            message(FATAL_ERROR "${file}: the row ${row} does not fit this ${CMAKE_CXX_COMPILER_ID} "
              "${CMAKE_CXX_COMPILER_VERSION}. What it says about it:\n${said}")
          endif()
        endforeach()
      endif()
    endforeach()
  endforeach()
  message(FATAL_ERROR "More than one row of cmake/settings does not fit this ${CMAKE_CXX_COMPILER_ID} "
    "${CMAKE_CXX_COMPILER_VERSION}. What it says about them:\n${said}")
endfunction()

# Sets <out> to what the code of cmake/try became in <library>: some of direct, indirect and unused.
function(_scfa_try_look out library)
  file(STRINGS "${_scfa_try_folder}/${library}" texts REGEX "scfa-try: ")
  list(TRANSFORM texts REPLACE "^.*scfa-try: ([a-z]+).*$" "\\1")
  list(REMOVE_DUPLICATES texts)
  list(SORT texts)
  set(${out} "${texts}" PARENT_SCOPE)
endfunction()

function(_scfa_try_settings)
  _scfa_try_compile(call Call.cpp Call.obj)
  _scfa_try_compile(square Square.cpp Square.obj)
  # A library of others, as it comes from its own build: not for the linker to optimize.
  _scfa_try_compile(library Library.c Library.obj ${_scfa_try_whole_program})
  _scfa_try_link(link all.dll "" Call.obj Square.obj Library.obj)
  file(SHA256 "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" script)
  scfa_glob_pattern(pattern "${PROJECT_SOURCE_DIR}")
  file(GLOB files "${pattern}/cmake/try/*")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${files})
  # An edit there asks for another trial, also in a folder that was configured before.
  foreach(file IN LISTS files ITEMS "${PROJECT_SOURCE_DIR}/cmake/ScfaStartOrder.cmake")
    file(SHA256 "${file}" digest)
    string(APPEND script ",${digest}")
  endforeach()
  string(SHA256 key "${script};${CMAKE_CXX_COMPILER_VERSION};${call};${square};${library};${link}")
  if(key STREQUAL "${SCFA_SETTINGS_TRIED}")
    return()
  endif()
  file(REMOVE_RECURSE "${_scfa_try_folder}")
  file(MAKE_DIRECTORY "${_scfa_try_folder}")

  # Library.c also with every option of C, only to see whether they are accepted.
  _scfa_try_compile(c Library.c c.obj)
  set(whole OFF)
  if("OPTIMIZED" IN_LIST SCFA_SWITCHES_ON AND "THINLTO" IN_LIST SCFA_SWITCHES_ON AND "VTABLES" IN_LIST SCFA_SWITCHES_ON)
    set(whole ON)
    _scfa_try_compile(call_without Call.cpp Call-without.obj direct-calls)
    _scfa_try_compile(square_without Square.cpp Square-without.obj direct-calls)
    _scfa_try_compile(first First.cpp First.obj)
    _scfa_try_compile(second Second.cpp Second.obj)
    _scfa_try_run(wrong call square library c call_without square_without first second)
  else()
    _scfa_try_run(wrong call square library c)
  endif()
  if(wrong)
    _scfa_try_blame(compile "${wrong}")
  endif()
  if(whole)
    _scfa_try_link(link_without without.dll "" Call-without.obj Square-without.obj Library.obj)
    # A program where Apple's tools read it: they show its initializers in another way than a library's.
    set(ending .dll)
    if(APPLE)
      set(ending "")
    endif()
    _scfa_try_link(link_order "order${ending}" "" First.obj Second.obj)
    _scfa_try_link(link_turned "turned${ending}" "" Second.obj First.obj)
    if(MSVC)
      list(APPEND link_order "/lldmap:${_scfa_try_folder}/order.dll.map")
      list(APPEND link_turned "/lldmap:${_scfa_try_folder}/turned.dll.map")
    elseif(NOT APPLE)
      list(APPEND link_order "-Wl,-Map=${_scfa_try_folder}/order.dll.map")
      list(APPEND link_turned "-Wl,-Map=${_scfa_try_folder}/turned.dll.map")
    endif()
    _scfa_try_run(wrong link link_without link_order link_turned)
  else()
    _scfa_try_run(wrong link)
  endif()
  if(wrong)
    _scfa_try_blame(link "${wrong}")
  endif()

  if(whole)
    _scfa_try_look(found all.dll)
    _scfa_try_look(without without.dll)
    if(NOT found STREQUAL "direct")
      message(FATAL_ERROR "The options of cmake/settings do not have their effect with ${CMAKE_CXX_COMPILER_ID} "
        "${CMAKE_CXX_COMPILER_VERSION}: a virtual call with one target has to be `direct` across files, and nothing "
        "`unused` may be left, but the program has: ${found}. Compare the rows thinlto, direct-calls, hidden and "
        "drop-unused of cmake/settings with what the compiler's documentation asks for. Call.cpp:\n${call}\n${link}")
    elseif(NOT without STREQUAL "indirect")
      message(FATAL_ERROR "cmake/try no longer shows whether virtual calls become direct ones: without the row "
        "direct-calls the program has: ${without}")
    endif()
    foreach(name IN ITEMS order turned)
      set(map "${_scfa_try_folder}/${name}.dll.map")
      if(APPLE)
        set(map "")
      endif()
      scfa_start_order(${name} "${_scfa_try_folder}/${name}${ending}" "${map}")
      list(TRANSFORM ${name} REPLACE "[.]cpp$" "") # Apple's names have it
      scfa_start_order(early "${_scfa_try_folder}/${name}${ending}" "${map}" EARLY)
      list(TRANSFORM early REPLACE "[.]cpp$" "")
      if(map AND NOT early STREQUAL "${${name}}")
        message(FATAL_ERROR "cmake/ScfaStartOrder.cmake does not see the early static initializers of "
          "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} in the order of the link: it reads `${early}`, and "
          "`${${name}}` for the ordinary ones. It would stop each game. Compare the names of the sections in ${map}.")
      endif()
    endforeach()
    if(NOT order STREQUAL "First;Second" OR NOT turned STREQUAL "Second;First")
      message(FATAL_ERROR "With ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} the static initializers do not run "
        "in the order of the link, so the engine would register its types and functions in another order than on other "
        "systems. Linked as First;Second they run as: ${order}. Linked as Second;First: ${turned}. A name of "
        "the library is an object that the linker made of several files. Compare the row split-units of cmake/settings.\n${link_order}")
    endif()
  endif()
  set(SCFA_SETTINGS_TRIED "${key}" CACHE INTERNAL "The options that cmake/ScfaTrySettings.cmake has tried")
endfunction()

set(_scfa_try_target "")
if(CMAKE_CXX_COMPILER_TARGET)
  set(_scfa_try_target "--target=${CMAKE_CXX_COMPILER_TARGET}")
endif()
if(APPLE)
  list(APPEND _scfa_try_target -arch "${CMAKE_OSX_ARCHITECTURES}" -isysroot "${CMAKE_OSX_SYSROOT}"
    "-mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}")
endif()
_scfa_try_settings()
