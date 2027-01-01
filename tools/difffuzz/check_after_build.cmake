# The check of scfa_math_dump after its build (dump.cmake): the program runs in parts side by side, one for each
# processor and at most eight, and each part takes its share of the targets.
#
#   cmake -DPROGRAM=<scfa_math_dump> -DGOLDEN=<file> -DVALUES=<file> -DLOGS=<folder> -P check_after_build.cmake

cmake_minimum_required(VERSION 3.25)

cmake_host_system_information(RESULT parts QUERY NUMBER_OF_LOGICAL_CORES)
if(parts GREATER 8)
  set(parts 8)
elseif(parts LESS 1)
  set(parts 1)
endif()
math(EXPR last "${parts} - 1")

file(MAKE_DIRECTORY "${LOGS}")
set(commands "")
foreach(index RANGE ${last})
  file(REMOVE "${LOGS}/part_${index}.txt")
  # To a file: execute_process gives what one command prints to the next one, which reads nothing.
  list(APPEND commands COMMAND "${CMAKE_COMMAND}" -E env GTEST_TOTAL_SHARDS=${parts} GTEST_SHARD_INDEX=${index}
    "${PROGRAM}" --check "${GOLDEN}" --values "${VALUES}" --iters 131072 --log "${LOGS}/part_${index}.txt")
endforeach()
execute_process(${commands} RESULTS_VARIABLE results)

set(failed "")
set(checked 0)
set(targets "none")
foreach(index RANGE ${last})
  list(GET results ${index} result)
  set(log "")
  if(EXISTS "${LOGS}/part_${index}.txt")
    file(READ "${LOGS}/part_${index}.txt" log)
  endif()
  if(NOT result STREQUAL "0")
    string(APPEND failed "${log}\nPart ${index} of ${parts} ended with ${result}.\n")
  elseif(log MATCHES "VARIANT")
    message(STATUS "${log}")
  endif()
  if(log MATCHES "\\): ([0-9]+) of ([0-9]+) targets")
    math(EXPR checked "${checked} + ${CMAKE_MATCH_1}")
    set(targets "${CMAKE_MATCH_2}")
  endif()
endforeach()
if(failed)
  message(FATAL_ERROR "${failed}")
endif()
if(NOT checked STREQUAL targets)
  message(FATAL_ERROR "The parts checked ${checked} targets, and scfa_math_dump has ${targets}: see ${LOGS}")
endif()
message(STATUS "scfa_math_dump: all ${targets} targets give retail's results (${parts} parts)")
