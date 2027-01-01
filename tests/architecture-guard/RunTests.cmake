# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#
# Builds the tests of architecture-guard on their own, without any part of the game, and runs them.
#
#   cmake -P tests/architecture-guard/RunTests.cmake

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaSmallTool.cmake")

get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(build "${root}/build/architecture-guard-tests")
scfa_small_tool(program scfa_architecture_guard_tests tests/architecture-guard "${build}")
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${build}" --show-only=json-v1
  OUTPUT_VARIABLE known COMMAND_ERROR_IS_FATAL ANY)
foreach(test architecture-guard architecture-guard-no-case architecture-guard-forbidden-calls)
  if(NOT known MATCHES "\"name\" : \"${test}\"") # one that is gone would fail nothing
    message(FATAL_ERROR "The build has no test ${test}")
  endif()
endforeach()
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${build}" --output-on-failure --no-tests=error
  COMMAND_ERROR_IS_FATAL ANY)
