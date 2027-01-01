# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
# Engine addition: https://github.com/Draiget/scfa-re/issues/827
#
# Finds an Xcode whose macOS SDK is new enough. A Mac can have several, and the active one is not always the newest.
#
#   scfa_use_xcode(<oldest> [RELEASED])       this CMake and what it starts use an Xcode with the macOS SDK <oldest> or newer:
#                                           the active one, else the newest that there is. Without one nothing changes.
#                                           With RELEASED only that very SDK counts, for a package with a release's version
#   scfa_find_xcode(<out> <others> <version> [RELEASED])   the developer folder of the newest one that has <version> or
#                                           newer, "" without one, and the others with their versions, for people
#   scfa_sdk_version(<out> <sdk>)          the version of the SDK in the folder <sdk>, "" when it does not say
#   scfa_set_macos_sysroot()               uses the SDK beside the linker unless a path was set for this build
#
# Which one is active stays as it is: that is a setting of the whole computer, and needs an administrator.

include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/ScfaPolicy.cmake" NO_POLICY_SCOPE)

function(scfa_sdk_version out sdk)
  set(${out} "" PARENT_SCOPE)
  if(EXISTS "${sdk}/SDKSettings.json")
    file(READ "${sdk}/SDKSettings.json" text)
    string(JSON version ERROR_VARIABLE wrong GET "${text}" Version)
    if(version MATCHES "^[0-9.]+$")
      set(${out} "${version}" PARENT_SCOPE)
    endif()
  endif()
endfunction()

# Sets <out> to the SDK path for <folder>, or for the active Xcode when <folder> is empty.
function(_scfa_sdk_path out folder)
  set(where "")
  if(folder)
    set(where "DEVELOPER_DIR=${folder}")
  endif()
  # Without SDKROOT: one that another tool left in the environment can name another Xcode's SDK.
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env --unset=SDKROOT ${where} xcrun --show-sdk-path
    OUTPUT_VARIABLE sdk ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
  set(${out} "${sdk}" PARENT_SCOPE)
endfunction()

function(_scfa_sdk_of out folder)
  _scfa_sdk_path(sdk "${folder}")
  scfa_sdk_version(version "${sdk}")
  set(${out} "${version}" PARENT_SCOPE)
endfunction()

function(scfa_set_macos_sysroot)
  get_property(description CACHE CMAKE_OSX_SYSROOT PROPERTY HELPSTRING)
  if(CMAKE_OSX_SYSROOT)
    # Older builds saved the chosen path. These cache descriptions identify that automatic choice.
    if(NOT CMAKE_OSX_SYSROOT STREQUAL "$CACHE{CMAKE_OSX_SYSROOT}" OR NOT description MATCHES
      "^The macOS SDK, from (the active Xcode|the compiler's Xcode) or Command Line Tools$")
      return()
    endif()
  endif()
  _scfa_sdk_path(sdk "")
  if(NOT IS_DIRECTORY "${sdk}")
    message(FATAL_ERROR "xcrun names no macOS SDK: reinstall Xcode or the Command Line Tools (xcode-select --install), "
                        "or name one with -DCMAKE_OSX_SYSROOT=<path>")
  endif()
  # Resolve the default again on each configure so it follows the selected Xcode's linker.
  set(CMAKE_OSX_SYSROOT "" CACHE PATH "The macOS SDK to use in place of Xcode's default SDK" FORCE)
  set(CMAKE_OSX_SYSROOT "${sdk}" PARENT_SCOPE)
endfunction()

# Sets <out> to the option that makes Clang take the linker of the Xcode in use: else it takes the first ld of PATH, which can
# be another package's. Not --ld-path: CMake 4.5 then does not know the linker, and -fatal_warnings is lost without a word.
function(scfa_xcode_linker out)
  execute_process(COMMAND xcrun --find ld OUTPUT_VARIABLE linker OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET
    RESULT_VARIABLE status)
  if(NOT status EQUAL 0 OR NOT IS_ABSOLUTE "${linker}")
    message(FATAL_ERROR "xcrun names no linker: reinstall Xcode or the Command Line Tools (xcode-select --install)")
  endif()
  get_filename_component(folder "${linker}" DIRECTORY)
  set(${out} "-B${folder}" PARENT_SCOPE)
endfunction()

# Sets <out> to ON when the SDK <has> will do for <version>.
function(_scfa_sdk_fits out has version exact)
  set(${out} OFF PARENT_SCOPE)
  if(has AND (has VERSION_EQUAL version OR (NOT exact AND has VERSION_GREATER version)))
    set(${out} ON PARENT_SCOPE)
  endif()
endfunction()

function(scfa_find_xcode out others version)
  cmake_parse_arguments(of RELEASED "" "" ${ARGN})
  file(GLOB folders "/Applications/Xcode*.app/Contents/Developer")
  list(SORT folders COMPARE NATURAL ORDER DESCENDING)
  set(seen "")
  foreach(folder IN LISTS folders ITEMS /Library/Developer/CommandLineTools)
    _scfa_sdk_of(has "${folder}")
    _scfa_sdk_fits(fits "${has}" "${version}" "${of_RELEASED}")
    if(fits)
      set(${out} "${folder}" PARENT_SCOPE)
      return()
    elseif(has)
      string(REPLACE "/Contents/Developer" "" name "${folder}")
      list(APPEND seen "${name} has ${has}")
    endif()
  endforeach()
  list(JOIN seen ", " seen)
  set(${out} "" PARENT_SCOPE)
  set(${others} "${seen}" PARENT_SCOPE)
endfunction()

function(scfa_use_xcode oldest)
  cmake_parse_arguments(of RELEASED "" "" ${ARGN})
  _scfa_sdk_of(active "")
  _scfa_sdk_fits(fits "${active}" "${oldest}" "${of_RELEASED}")
  if(fits)
    return()
  endif()
  scfa_find_xcode(folder others "${oldest}" ${ARGN})
  if(folder)
    set(ENV{DEVELOPER_DIR} "${folder}")
    message(NOTICE "NOTE: This build uses ${folder}: the active Xcode has the macOS SDK ${active}, and the build needs ${oldest}.")
  endif()
endfunction()
