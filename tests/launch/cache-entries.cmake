# Which entries of GitHub's cache go (cmake/ScfaCacheEntries.cmake). ctest runs it as `cache_entries`:
#
#   cmake -DWORK=<a folder of its own> -P tests/launch/cache-entries.cmake
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
set(script "${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaCacheEntries.cmake")

file(MAKE_DIRECTORY "${WORK}")
file(WRITE "${WORK}/entries.txt" "2026-12-28T05:45:00.10Z 1 60000000 replays-3841-b2825-n784
2026-12-29T01:38:00Z 2 154000000 replays-3841-b2825-n1993
2026-12-29T01:24:00Z 3 118000000 replays-3841-b2825-n1511
2026-12-28T06:05:00Z 4 61000000 replays-3841-b2827-n781
2026-12-27T01:00:00Z 5 61000000 replays-3835-b2825-n3000
2026-12-29T10:00:00Z 6 110000000 objects-client-100-1
2026-12-29T12:00:00Z 7 112000000 objects-client-102-1
2026-12-29T11:00:00Z 8 300000000 objects-asan-101-1
2026-12-29T09:00:00Z 9 200000000 deps-aa
2026-12-20T09:00:00Z 10 200000000 deps-bb
2026-12-29T13:00:00Z 11 1000 client-size-linux-x64-aaaa
2026-12-29T13:10:00Z 12 1000 client-size-android-arm64-aaaa
2026-12-29T12:00:00Z 13 1000 client-size-linux-x64-bbbb
2026-12-29T12:00:00Z 14 1000 other-1
")

function(expect_output from name) # stops unless the text has each one of the lines behind it
  foreach(part IN LISTS ARGN)
    string(FIND "${from}" "${part}" at)
    if(at LESS 0)
      message(FATAL_ERROR "The ${name} does not say \"${part}\":\n${from}")
    endif()
  endforeach()
endfunction()

execute_process(COMMAND "${CMAKE_COMMAND}" "-DENTRIES=${WORK}/entries.txt" "-DDELETE=${WORK}/delete.txt"
  "-DSUMMARY=${WORK}/summary.md" -P "${script}" OUTPUT_VARIABLE text ERROR_VARIABLE text RESULT_VARIABLE result)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "It ended with ${result}:\n${text}")
endif()
file(READ "${WORK}/delete.txt" deleted)
# The newest one of each replay range, job and platform stays; what cache-downloads.yml looks after is not touched.
set(expected "13 client-size-linux-x64-bbbb\n6 objects-client-100-1\n3 replays-3841-b2825-n1511\n1 replays-3841-b2825-n784\n")
if(NOT deleted STREQUAL expected)
  message(FATAL_ERROR "It deletes\n${deleted}and not\n${expected}")
endif()
expect_output("${text}" "output" "| replays- | 3 |" "| objects- | 2 | 393 |" "::warning::other-1 has no row"
  "::warning::deps- holds 382 MB")
file(READ "${WORK}/summary.md" summary)
expect_output("${summary}" "summary" "| Entries | How many |" "MB of 10240 are used")

if(text MATCHES "have no room")
  message(FATAL_ERROR "There is room enough:\n${text}")
endif()

# The new entries of a kind are there before its old ones go, so the largest kind needs its room twice.
file(WRITE "${WORK}/entries.txt" "2026-12-29T01:00:00Z 1 2900000000 replays-3841-b2825-n9
2026-12-29T01:00:00Z 2 2600000000 maps-3841-s9
2026-12-29T01:00:00Z 3 2700000000 deps-aa
")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DENTRIES=${WORK}/entries.txt" "-DDELETE=${WORK}/delete.txt" -P "${script}"
  OUTPUT_VARIABLE text ERROR_VARIABLE text)
expect_output("${text}" "output" "::warning::the 2766 MB of replays- have no room")

# A line that nobody can read stops it: nothing is deleted by half a list.
file(WRITE "${WORK}/entries.txt" "<html>\n")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DENTRIES=${WORK}/entries.txt" "-DDELETE=${WORK}/none.txt" -P "${script}"
  OUTPUT_QUIET ERROR_QUIET RESULT_VARIABLE result)
if(result EQUAL 0 OR EXISTS "${WORK}/none.txt")
  message(FATAL_ERROR "It went on with a list that it cannot read")
endif()
