# What a check on GitHub knew when it failed, for .github/actions/red-job:
#
#   cmake -DBUILD=<folder> [-DOUT=<folder>] [-DSUMMARY=<file>] [-DAGAIN=<command>] -P cmake/ScfaRedJob.cmake
#
# OUT, <BUILD>/red unless said, has the logs of the steps as <step>.txt already: what a build, ctest or a program printed.
# Beside them it writes
# - tests/<name>.txt: the output of each test that failed, alone and with the command that ran it
# - crashed.txt: the names of those that a signal ended, or no such file
# - machine.txt: what the computer has
# and behind SUMMARY what failed first (cmake/launch/failures.cmake) and how to repeat it.
#
# With -DSTACKS=ON it does only this: it starts each test of crashed.txt once more under gdb, and tests/<name>.stack.txt
# gets the stacks of all threads. A crash that does not come again leaves none.
#
# tests/launch/UploadRules.cpp runs it on a failed run of ctest.

include("${CMAKE_CURRENT_LIST_DIR}/ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/ScfaGlob.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/ScfaLongLists.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/launch/failures.cmake")

if(NOT BUILD)
  message(FATAL_ERROR "-DBUILD=<folder> is missing.")
endif()
if(NOT OUT)
  set(OUT "${BUILD}/red")
endif()
set(last "${BUILD}/Testing/Temporary/LastTest.log")

# Sets <out> to what ctest wrote about the test <name>, or to nothing.
function(scfa_red_test out name)
  set(${out} "" PARENT_SCOPE)
  if(NOT EXISTS "${last}")
    return()
  endif()
  file(READ "${last}" log)
  string(FIND "${log}" " Testing: ${name}\n" at)
  if(at LESS 0)
    return()
  endif()
  string(SUBSTRING "${log}" ${at} -1 log)
  string(FIND "${log}" "\nTest time = " end)
  string(SUBSTRING "${log}" 0 ${end} log)
  string(STRIP "${log}" log)
  set(${out} "${log}\n" PARENT_SCOPE)
endfunction()

if(STACKS)
  find_program(gdb gdb)
  if(NOT EXISTS "${OUT}/crashed.txt" OR NOT gdb)
    return()
  endif()
  file(STRINGS "${OUT}/crashed.txt" names)
  list(SUBLIST names 0 3 names) # each can take its two minutes
  foreach(name IN LISTS names)
    scfa_red_test(text "${name}")
    if(NOT text MATCHES "\nCommand: ([^\n]*)\nDirectory: ([^\n]*)\n")
      continue()
    endif()
    set(folder "${CMAKE_MATCH_2}")
    separate_arguments(command UNIX_COMMAND "${CMAKE_MATCH_1}")
    list(GET command 0 first)
    if(first MATCHES "/scfa_test_end$") # it starts the program that crashed
      list(POP_FRONT command)
    endif()
    execute_process(
      COMMAND "${gdb}" -batch -ex "set pagination off" -ex run -ex "thread apply all backtrace 60" --args ${command}
      WORKING_DIRECTORY "${folder}" TIMEOUT 120 OUTPUT_VARIABLE text ERROR_VARIABLE text RESULT_VARIABLE result)
    string(REPLACE "/" "_" file "${name}")
    file(WRITE "${OUT}/tests/${file}.stack.txt" "${text}")
  endforeach()
  return()
endif()

scfa_glob_pattern(pattern "${OUT}")
file(GLOB logs "${pattern}/*.txt")
list(REMOVE_ITEM logs "${OUT}/machine.txt" "${OUT}/crashed.txt")

set(failed "")
if(EXISTS "${BUILD}/Testing/Temporary/LastTestsFailed.log")
  file(STRINGS "${BUILD}/Testing/Temporary/LastTestsFailed.log" failed)
  list(TRANSFORM failed REPLACE "^[0-9]+:" "")
endif()
foreach(name IN LISTS failed)
  scfa_red_test(text "${name}")
  if(text)
    string(REPLACE "/" "_" file "${name}")
    file(WRITE "${OUT}/tests/${file}.txt" "${text}")
  endif()
endforeach()

set(crashed "")
foreach(log IN LISTS logs)
  file(STRINGS "${log}" lines REGEX "^ *[0-9]+/[0-9]+ +Test +#[0-9]+: .*(\\*\\*\\*Exception|Subprocess aborted)")
  foreach(line IN LISTS lines)
    if(line MATCHES "Test +#[0-9]+: ([^ ]+) ")
      string(APPEND crashed "${CMAKE_MATCH_1}\n")
    endif()
  endforeach()
endforeach()
if(crashed)
  file(WRITE "${OUT}/crashed.txt" "${crashed}")
endif()

cmake_host_system_information(RESULT machine QUERY PROCESSOR_DESCRIPTION NUMBER_OF_LOGICAL_CORES TOTAL_PHYSICAL_MEMORY
  AVAILABLE_PHYSICAL_MEMORY OS_NAME OS_RELEASE OS_VERSION OS_PLATFORM)
list(POP_FRONT machine processor cores memory free)
list(JOIN machine " " system)
set(disk "")
find_program(df df)
if(df)
  execute_process(COMMAND "${df}" -h "${BUILD}" OUTPUT_VARIABLE disk ERROR_QUIET)
endif()
file(WRITE "${OUT}/machine.txt"
  "${processor}\n${cores} threads, ${memory} MB of memory, ${free} MB of it free at the end\n${system}\n${disk}")

if(SUMMARY)
  set(text "")
  foreach(log IN LISTS logs)
    file(SIZE "${log}" size)
    if(size EQUAL 0)
      continue()
    endif()
    get_filename_component(step "${log}" NAME_WE)
    # Of the steps the last one that ran has failed, and only what failed is told: a step that went well says nothing.
    file(STRINGS "${log}" bad LIMIT_COUNT 1 REGEX "FAILED|\\*\\*\\*|[Ee]rror|assert|Assert")
    if(NOT bad)
      continue()
    endif()
    scfa_failures(what "${log}")
    string(APPEND text "### What failed: ${step}\n\n````text\n${what}\n````\n\n")
  endforeach()
  if(NOT text)
    set(text "### No log says what failed\n\nIt was a step before the build, or one that compares something behind it: its own lines say why.\n\n")
  endif()
  if(AGAIN)
    if(failed AND AGAIN MATCHES "scfa test ")
      list(JOIN failed "|" names)
      string(APPEND AGAIN " -R '^(${names})$'")
    endif()
    string(APPEND text "On your own computer:\n\n````sh\n${AGAIN}\n````\n")
  endif()
  file(APPEND "${SUMMARY}" "${text}")
endif()
