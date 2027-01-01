# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#
# The tests of architecture-guard (tools/architecture-guard), a project of their own like the program: they need
# GoogleTest, which the configure fetches, and no other part of the game.
#
# https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/README.md#what-holds-the-checker-itself

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
cmake_minimum_required(VERSION ${_scfa_release})
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
project(scfa_architecture_guard_tests LANGUAGES CXX)
enable_testing()

get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(SCFA_DEPENDENCIES_ONLY googletest)
include("${root}/cmake/ScfaDependencies.cmake")
add_subdirectory("${root}/cmake/deps/googletest" "${CMAKE_BINARY_DIR}/googletest-build")
add_subdirectory("${root}/tools/architecture-guard" "${CMAKE_BINARY_DIR}/program")
set(ARCHITECTURE_GUARD_DECLARATION "${root}/tools/architecture-guard/architecture.module")
# architecture_guard_tests(<folder>)
#
# Sets TESTS to the files with tests in and below <folder>, and NO_TESTS to code there that is named otherwise. Nobody
# would compile it, and its cases would look as if they ran.
function(architecture_guard_tests folder)
  architecture_guard_code("${folder}" BELOW)
  set(others "${SOURCES}")
  list(FILTER SOURCES INCLUDE REGEX "Tests\\.cpp$")
  list(FILTER others EXCLUDE REGEX "Tests\\.cpp$")
  set(TESTS "${SOURCES}" PARENT_SCOPE)
  set(NO_TESTS "${others}" PARENT_SCOPE)
endfunction()

add_subdirectory(calls-by-hand)
add_subdirectory(parts-in-the-build)

architecture_guard_tests("${CMAKE_CURRENT_LIST_DIR}")
if(NO_TESTS)
  message(FATAL_ERROR "Nobody compiles these. Name each <what it tests>Tests.cpp: ${NO_TESTS}")
endif()
add_executable(scfa_architecture_guard_tests ${TESTS})
target_include_directories(scfa_architecture_guard_tests PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
target_link_libraries(scfa_architecture_guard_tests PRIVATE architecture_guard_parts_of_program gtest_main)
target_compile_definitions(scfa_architecture_guard_tests PRIVATE
  ARCHITECTURE_GUARD_PROJECT="${root}"
  ARCHITECTURE_GUARD_LINKS="${CMAKE_BINARY_DIR}/links.txt"
  ARCHITECTURE_GUARD_PLANTED_LINK="${CMAKE_BINARY_DIR}/planted-link.txt")
add_dependencies(scfa_architecture_guard_tests architecture_guard_links architecture_guard_permitted_calls)

# As cmake/ScfaTests.cmake has it for the other tests: a program without a case, or a filter that names none, fails.
set(some_test --gtest_fail_if_no_test_linked --gtest_fail_if_no_test_selected)
add_test(NAME architecture-guard COMMAND scfa_architecture_guard_tests ${some_test})
add_test(NAME architecture-guard-no-case COMMAND scfa_architecture_guard_tests ${some_test} --gtest_filter=NoSuch.*)
set_tests_properties(architecture-guard-no-case PROPERTIES WILL_FAIL TRUE)
