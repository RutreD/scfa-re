# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#
# The checks that stop a build (gates). Each is a step with inputs and a stamp, so that it runs when one of them has
# changed and not else: https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#how-the-gates-run
#
#   scfa_gate()          one gate.
#   SCFA_GATES_PROGRAM   the program for those that read many files (cmake/gates), and
#   SCFA_GATES_NEEDS     what a gate that starts it has in DEPENDS.

include_guard(GLOBAL)

# scfa_gate(<target> COMMENT <text> COMMAND <word>... DEPENDS <file>...)
#
# The target <target> runs the command when one of the files, the command itself or its last result has changed. A file
# that the command reads and that is not in DEPENDS is a change that nobody looks at: name the script, the lists and the
# tools too. A command that ends with an error stops the build and is run again by the next one.
function(scfa_gate target)
  cmake_parse_arguments(PARSE_ARGV 1 gate "" "COMMENT" "COMMAND;DEPENDS")
  if(NOT gate_COMMENT OR NOT gate_COMMAND OR NOT gate_DEPENDS OR gate_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "scfa_gate(${target}) needs COMMENT, COMMAND and DEPENDS and nothing else")
  endif()
  file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/gates")
  set(stamp "${CMAKE_BINARY_DIR}/gates/${target}-$<CONFIG>.stamp")
  add_custom_command(OUTPUT "${stamp}"
    # First: an object out of a cache can be older than the last stamp, and beside such a stamp Ninja takes a command
    # that has failed for one that has passed.
    COMMAND "${CMAKE_COMMAND}" -E rm -f "${stamp}"
    COMMAND ${gate_COMMAND}
    COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
    DEPENDS ${gate_DEPENDS}
    COMMENT "${gate_COMMENT}"
    VERBATIM)
  add_custom_target(${target} DEPENDS "${stamp}")
endfunction()

set(_scfa_gates_sources
  "${PROJECT_SOURCE_DIR}/cmake/gates/FafGameVersion.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/Gates.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/LicenseLine.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/MathCalls.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/NothrowNew.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/PlatformMacros.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/SharedFields.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/SourceLines.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/X87Includes.cpp"
  "${PROJECT_SOURCE_DIR}/src/scfa/core/algorithms/SHA256.cpp")
if(SCFA_PLATFORM_ANDROID)
  # Built for the machine that builds, with its own compiler, as cmake/ScfaLuaArchive.cmake does with its packer.
  include(ExternalProject)
  set(_scfa_gates_host "${CMAKE_BINARY_DIR}/host/gates")
  set(SCFA_GATES_PROGRAM "${_scfa_gates_host}/scfa_gates${CMAKE_HOST_EXECUTABLE_SUFFIX}")
  ExternalProject_Add(scfa_gates
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/cmake/gates"
    BINARY_DIR "${_scfa_gates_host}"
    DOWNLOAD_COMMAND ""
    UPDATE_COMMAND ""
    CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS "${SCFA_GATES_PROGRAM}")
  ExternalProject_Add_StepDependencies(scfa_gates build ${_scfa_gates_sources}
    "${PROJECT_SOURCE_DIR}/cmake/gates/CMakeLists.txt"
    "${PROJECT_SOURCE_DIR}/cmake/gates/FafGameVersion.h"
    "${PROJECT_SOURCE_DIR}/cmake/gates/LicenseLine.h"
    "${PROJECT_SOURCE_DIR}/cmake/gates/MathCalls.h"
    "${PROJECT_SOURCE_DIR}/cmake/gates/NothrowNew.h"
    "${PROJECT_SOURCE_DIR}/cmake/gates/PlatformMacros.h"
    "${PROJECT_SOURCE_DIR}/cmake/gates/SharedFields.h"
    "${PROJECT_SOURCE_DIR}/cmake/gates/SourceLines.h"
    "${PROJECT_SOURCE_DIR}/cmake/gates/System.h"
    "${PROJECT_SOURCE_DIR}/cmake/gates/X87Includes.h"
    "${PROJECT_SOURCE_DIR}/src/scfa/core/algorithms/SHA256.h")
else()
  find_package(Threads REQUIRED)
  add_executable(scfa_gates EXCLUDE_FROM_ALL ${_scfa_gates_sources})
  target_compile_features(scfa_gates PRIVATE cxx_std_23)
  target_include_directories(scfa_gates PRIVATE "${PROJECT_SOURCE_DIR}/src")
  target_link_libraries(scfa_gates PRIVATE scfa_codegen Threads::Threads) # SHA256.cpp is a source of the engine
  if(SCFA_PLATFORM_WINDOWS)
    target_compile_options(scfa_gates PRIVATE /EHsc) # the engine has no exceptions, and a gate stops with one
  endif()
  scfa_ours(scfa_gates)
  set_target_properties(scfa_gates PROPERTIES FOLDER "Tools")
  set(SCFA_GATES_PROGRAM "$<TARGET_FILE:scfa_gates>")
endif()
# The file beside the target: that of an ExternalProject has none of its own.
set(SCFA_GATES_NEEDS scfa_gates "${SCFA_GATES_PROGRAM}")

# The commands of the compiler, whose file each configure writes anew: this copy is written only when they differ, so a
# gate that hangs on it does not run for nothing.
set(SCFA_COMPILE_COMMANDS "${CMAKE_BINARY_DIR}/gates/compile_commands.json")
add_custom_command(OUTPUT "${SCFA_COMPILE_COMMANDS}"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_BINARY_DIR}/compile_commands.json" "${SCFA_COMPILE_COMMANDS}"
  DEPENDS "${CMAKE_BINARY_DIR}/compile_commands.json"
  COMMENT "Comparing the compile commands"
  VERBATIM)
