# Each test that ctest runs belongs to a part of the project, so that `scfa test <how> <part>` can run the tests of one part
# alone. ctest runs it as `test_each_has_a_part`:
#
#   cmake -DBUILD=<a configured build folder> -P tests/launch/test-parts.cmake
#
# https://github.com/Draiget/scfa-re/issues/1232
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
get_filename_component(SCFA_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
include("${SCFA_ROOT}/cmake/launch/steps.cmake")
include("${SCFA_ROOT}/cmake/launch/parts.cmake")

# Without its row a script is found, and one with its row is not.
scfa_choose_tests(chosen homeless "${BUILD}" ${SCFA_PARTS})
set_property(GLOBAL PROPERTY SCFA_PARTS_OF_TEST_test_ends "")
scfa_choose_tests(fewer found "${BUILD}" ${SCFA_PARTS})
list(REMOVE_ITEM found ${homeless})
if(NOT found STREQUAL "test_ends" OR NOT "test_ends" IN_LIST chosen OR "test_ends" IN_LIST fewer)
  message(FATAL_ERROR "This test finds nothing: without the row of test_ends it named \"${found}\".")
endif()

# A program of several folders belongs to the parts of each of them, whatever the order of its sources, and one of the sim
# alone never to the game's window (https://github.com/Draiget/scfa-re/issues/1470).
set(sim tests/sim/BuildPlacementTests.cpp src/moho/sim/Sim.cpp)
set(ui tests/ui/BuildDragLineTests.cpp)
foreach(row
    "game server headless|${sim};${ui}"
    "game server headless|${ui};${sim}"
    "server headless|${sim}"
    "game|${ui};tests/view/A.cpp"
    "server headless|src/moho/sim/Sim.cpp")
  string(REPLACE "|" ";" row "${row}")
  list(POP_FRONT row expected)
  scfa_parts_of_program(parts none scfa_math_dump ${row})
  list(JOIN parts " " parts)
  if(NOT parts STREQUAL expected OR none)
    message(FATAL_ERROR "A test program of ${row} belongs to \"${expected}\", not to \"${parts}\" (without a row: \"${none}\").")
  endif()
endforeach()
scfa_parts_of_program(parts none scfa_x_tests tests/sim/A.cpp tests/no_such_folder/B.cpp)
if(NOT none STREQUAL "no_such_folder")
  message(FATAL_ERROR "A test program with a source in a folder that no part has stops the configure; \"${none}\" was named.")
endif()

if(homeless)
  list(JOIN homeless " " names)
  message(FATAL_ERROR "No part of the project has these tests: ${names}\n"
    "  Why it matters: `scfa test <how> <part>` stops before its first test, whichever part one names.\n"
    "  What to do: name each in cmake/settings/parts.cmake, scfa_tests_of(<part> NAMES <test>).")
endif()
list(LENGTH chosen count)
message("each of ${count} tests belongs to a part")
