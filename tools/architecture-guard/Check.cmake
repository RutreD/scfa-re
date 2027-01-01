# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#
# Builds architecture-guard on its own, without any part of the game, and starts it on this tree: on all files that git
# knows or would take in, committed or not. Facts of files that have not changed come from build/architecture-guard.
#
#   cmake -P tools/architecture-guard/Check.cmake            holds each module to its declaration
#   cmake -P tools/architecture-guard/Check.cmake page       writes the page of the rules and words anew
#
# https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/README.md

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaSmallTool.cmake")

get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(build "${root}/build/architecture-guard")
math(EXPR last "${CMAKE_ARGC} - 1")
set(word "${CMAKE_ARGV${last}}")
if(NOT word MATCHES "^page$|[/\\]?Check\\.cmake$")
  message(FATAL_ERROR "There is no '${word}' here. This file's first lines list what there is.")
endif()

scfa_small_tool(program architecture-guard tools/architecture-guard "${build}")
if(word STREQUAL "page")
  set(page "${root}/docs/development/architecture-guard/RULES.md")
  execute_process(COMMAND "${program}" explain OUTPUT_FILE "${build}/rules.md" COMMAND_ERROR_IS_FATAL ANY)
  file(READ "${page}" text)
  file(READ "${build}/rules.md" rules)
  string(FIND "${text}" "\n## Words\n" head) # what stands above is written by hand
  if(head EQUAL -1)
    message(FATAL_ERROR "${page} has no heading 'Words', below which the rules go")
  endif()
  string(SUBSTRING "${text}" 0 ${head} text)
  string(REGEX REPLACE "\n$" "" rules "${rules}") # file(CONFIGURE) ends the last line itself
  file(CONFIGURE OUTPUT "${page}" CONTENT "@text@\n@rules@" @ONLY NEWLINE_STYLE LF)
  return()
endif()

find_program(git git REQUIRED)
# The modules that must be there. Without their names nobody would notice when a declaration is gone.
execute_process(
  COMMAND "${git}" ls-files -z --cached --others --exclude-standard
  COMMAND "${program}" check "--project=${root}" "--store=${build}/facts" --needs=architecture-guard
  WORKING_DIRECTORY "${root}" RESULTS_VARIABLE statuses)
if(NOT statuses STREQUAL "0;0")
  message(FATAL_ERROR "A module does not keep to its declaration, or was not judged (git and the check ended with "
    "${statuses}). Why this holds: docs/rules/a-module-stays-within-its-declared-architecture.md")
endif()
