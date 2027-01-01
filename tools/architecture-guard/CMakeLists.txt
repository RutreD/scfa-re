# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#
# architecture-guard: the program that holds a module to its own declaration of parts and directions. A project of its
# own, without any part of the game.
#
# The parts come from architecture.module, the same file that the program judges itself by, so the build cannot know
# other parts than the check. Each part is compiled alone, and `architecture_guard_links` links each as a library with
# the parts that it may use and no others: a call that was declared by hand, past the layers, finds nothing there.

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
cmake_minimum_required(VERSION ${_scfa_release})
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
project(architecture_guard LANGUAGES CXX)

set(CMAKE_COMPILE_WARNING_AS_ERROR ON)
# The parts are linked as shared libraries too, and those of Windows offer only what they are told to.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)

# architecture_guard_parts(<file>)
#
# Sets PARTS to the parts that the declaration <file> has, in its order, and USES_<part> to those that each may use.
function(architecture_guard_parts file)
  # These signs would split a line of a CMake list, or join two. No part is called with one of them.
  file(READ "${file}" lines)
  string(REGEX REPLACE "[][;\\\\]" "_" lines "${lines}")
  string(REGEX REPLACE "[\r\n]+" ";" lines "${lines}")
  set(parts "")
  set(layer_uses "")
  set(inside_part FALSE)
  foreach(line IN LISTS lines)
    string(REGEX REPLACE "#.*" "" line "${line}")
    string(REGEX REPLACE "[ \t]+" ";" words "${line}")
    list(REMOVE_ITEM words "")
    if(NOT words)
      continue()
    endif()
    list(POP_FRONT words word)
    if(word STREQUAL "layer")
      set(layer_uses "")
      set(inside_part FALSE)
    elseif(word STREQUAL "part")
      list(APPEND parts "${words}")
      set(part "${words}")
      set(uses_${part} "${layer_uses}")
      set(inside_part TRUE)
    elseif(word STREQUAL "use" AND inside_part)
      list(APPEND uses_${part} ${words})
    elseif(word STREQUAL "use")
      list(APPEND layer_uses ${words})
    endif()
  endforeach()
  foreach(part IN LISTS parts)
    set(USES_${part} "${uses_${part}}" PARENT_SCOPE)
  endforeach()
  set(PARTS "${parts}" PARENT_SCOPE)
endfunction()

set(declaration "${CMAKE_CURRENT_LIST_DIR}/architecture.module")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${declaration}")
architecture_guard_parts("${declaration}")

# What every part is compiled with, and nothing that a part could reach another one by.
add_library(architecture_guard_language INTERFACE)
target_compile_features(architecture_guard_language INTERFACE cxx_std_23)
target_include_directories(architecture_guard_language INTERFACE "${CMAKE_CURRENT_LIST_DIR}")
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  target_compile_options(architecture_guard_language INTERFACE /EHsc)
  target_compile_definitions(architecture_guard_language INTERFACE _CRT_SECURE_NO_WARNINGS)
endif()

# architecture_guard_code(<folder> [BELOW])
#
# Sets SOURCES and HEADERS to the files of <folder>, with BELOW also of the folders below it, that end as the two lists of
# the reader of C++ say. What it reads is compiled, whatever its ending: else a file could be judged here and be in no
# build.
function(architecture_guard_code folder)
  cmake_parse_arguments(PARSE_ARGV 1 of "BELOW" "" "")
  set(glob GLOB)
  if(of_BELOW)
    set(glob GLOB_RECURSE)
  endif()
  set(reader "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/adapters/outbound/readers/cpp/CppReader.cpp")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${reader}")
  file(READ "${reader}" text)
  file(${glob} files CONFIGURE_DEPENDS "${folder}/*")
  foreach(kind Sources Headers)
    if(NOT text MATCHES "> k${kind}{([^}]+)}")
      message(FATAL_ERROR "${reader} has no list k${kind}")
    endif()
    string(REGEX MATCHALL "[a-z]+" endings "${CMAKE_MATCH_1}")
    list(JOIN endings "|" endings)
    set(found "${files}")
    list(FILTER found INCLUDE REGEX "\\.(${endings})$")
    string(TOUPPER "${kind}" kind)
    set(${kind} "${found}" PARENT_SCOPE)
  endforeach()
endfunction()

add_custom_target(architecture_guard_links)
set(objects "")
foreach(part IN LISTS PARTS)
  string(MAKE_C_IDENTIFIER "${part}" name)
  architecture_guard_code("${CMAKE_CURRENT_LIST_DIR}/${part}")
  set(sources "${SOURCES}")
  # The start of the program stays out of the objects, for the tests bring a start of their own.
  set(start "${sources}")
  list(FILTER start INCLUDE REGEX "/Main\\.cpp$")
  list(FILTER sources EXCLUDE REGEX "/Main\\.cpp$")
  if(WIN32)
    list(FILTER sources EXCLUDE REGEX "Posix\\.cpp$")
  else()
    list(FILTER sources EXCLUDE REGEX "Windows\\.cpp$")
  endif()
  # Each header is compiled alone, so that none lives on what another one includes before it. The function is there for
  # a part of headers alone, and for Windows, where a library that offers nothing cannot be linked with.
  set(own "${CMAKE_CURRENT_BINARY_DIR}/parts/${name}.cpp")
  file(CONFIGURE OUTPUT "${own}" CONTENT "void ${name}_is_here() {}\n" @ONLY)
  foreach(header IN LISTS HEADERS)
    cmake_path(RELATIVE_PATH header BASE_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")
    set(alone "${CMAKE_CURRENT_BINARY_DIR}/parts/${header}.cpp")
    file(CONFIGURE OUTPUT "${alone}" CONTENT "#include \"${header}\"\n" @ONLY)
    list(APPEND own "${alone}")
  endforeach()
  # CMake knows some endings as another language, and passes over a file of a language that the project does not name.
  set_source_files_properties(${sources} PROPERTIES LANGUAGE CXX)

  add_library(part_${name} OBJECT ${sources} ${own})
  target_link_libraries(part_${name} PRIVATE architecture_guard_language)
  # A part that needs a library of others brings it in a file of its own, and no other part gets to see it.
  if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/${part}/libraries/PartLibraries.cmake")
    set(part_target part_${name})
    include("${CMAKE_CURRENT_LIST_DIR}/${part}/libraries/PartLibraries.cmake")
  endif()
  list(APPEND objects $<TARGET_OBJECTS:part_${name}>)

  if(start)
    add_executable(links_${name} EXCLUDE_FROM_ALL "${start}" $<TARGET_OBJECTS:part_${name}>)
    target_link_libraries(links_${name} PRIVATE architecture_guard_language)
    set(start_of_program "${start}")
  else()
    add_library(links_${name} SHARED EXCLUDE_FROM_ALL $<TARGET_OBJECTS:part_${name}>)
  endif()
  set_target_properties(links_${name} PROPERTIES LINKER_LANGUAGE CXX)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(links_${name} PRIVATE LINKER:-z,defs) # the other systems refuse a missing function anyway
  endif()
  foreach(used IN LISTS USES_${part})
    string(MAKE_C_IDENTIFIER "${used}" used)
    target_link_libraries(links_${name} PRIVATE links_${used})
  endforeach()
  add_dependencies(architecture_guard_links links_${name})
endforeach()

# The objects of all parts, without the start of the program.
add_library(architecture_guard_parts_of_program INTERFACE)
target_sources(architecture_guard_parts_of_program INTERFACE ${objects})
target_link_libraries(architecture_guard_parts_of_program INTERFACE architecture_guard_language)

# There is no program without the proof that its layers hold.
add_executable(architecture-guard "${start_of_program}")
target_link_libraries(architecture-guard PRIVATE architecture_guard_parts_of_program)
add_dependencies(architecture-guard architecture_guard_links)
