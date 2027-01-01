# Runs one check of a pull request: builds scfa_gates (cmake/gates/Gates.cpp) on its own, in seconds and without any
# other part of the game, and starts it. The workflows and `scfa check` run the same line.
#
#   cmake -P cmake/gates/Check.cmake platform-macros [<base> <head> | <file>]   the lines that <head> adds, or all
#   cmake -P cmake/gates/Check.cmake nothrow-new [<base> <head> | <file>]
#   cmake -P cmake/gates/Check.cmake shared-fields [<base> <head> | <file>]
#   cmake -P cmake/gates/Check.cmake license-line [<file>]
#   cmake -P cmake/gates/Check.cmake faf-game
#
# A <file> goes by its path from the root. The header of each check says what it refuses, and why.

# Engine addition: https://github.com/Draiget/scfa-re/issues/941
include("${CMAKE_CURRENT_LIST_DIR}/../ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/../ScfaNetwork.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../ScfaSmallTool.cmake")

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(BUILD "${ROOT}/build/gates-tool")

# FAF's branches whose game people play or are about to, and where their version stands.
set(FAF_BRANCHES develop deploy/fafdevelop deploy/fafbeta deploy/faf)
set(FAF_FILE "https://raw.githubusercontent.com/FAForever/fa/<branch>/mod_info.lua")

# The words after this script's name.
set(words "")
set(own FALSE)
math(EXPR last "${CMAKE_ARGC} - 1")
foreach(at RANGE ${last})
  if(own)
    list(APPEND words "${CMAKE_ARGV${at}}")
  elseif("${CMAKE_ARGV${at}}" MATCHES "(^|[/\\])Check\\.cmake$")
    set(own TRUE)
  endif()
endforeach()
list(POP_FRONT words check)
list(LENGTH words count)

set(options "root=${ROOT}")
if("${check}" MATCHES "^(platform-macros|nothrow-new|shared-fields)$" AND count EQUAL 2)
  list(GET words 0 base)
  list(GET words 1 head)
  list(APPEND options "base=${base}" "head=${head}")
elseif("${check}" MATCHES "^(platform-macros|nothrow-new|shared-fields|license-line)$" AND count LESS 2)
  if(count)
    file(TO_CMAKE_PATH "${words}" file)
    list(APPEND options "file=${file}")
  endif()
elseif(NOT "${check}" STREQUAL "faf-game" OR count)
  message(FATAL_ERROR "There is no check '${check}' with ${count} words. This file's first lines list them.")
endif()

scfa_small_tool(program scfa_gates cmake/gates "${BUILD}")

if(check STREQUAL "faf-game")
  set(rows "")
  foreach(branch IN LISTS FAF_BRANCHES)
    string(REPLACE "<branch>" "${branch}" url "${FAF_FILE}")
    string(REPLACE "/" "-" name "${branch}")
    scfa_newest_file(file "${url}" "${BUILD}/faf-${name}.lua")
    string(APPEND rows "${branch}=${file}\n")
  endforeach()
  file(WRITE "${BUILD}/faf-branches.txt" "${rows}end\n")
  list(APPEND options "branches=${BUILD}/faf-branches.txt")
endif()

execute_process(COMMAND "${program}" "${check}" ${options} RESULT_VARIABLE status)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "${check} did not pass (${status})")
endif()
