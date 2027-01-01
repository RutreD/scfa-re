# Each GoogleTest program is started by the one that sees whether it reached its end (tools/testwatch/TestEnd.cpp), in the
# files that ctest reads. ctest runs it as `test_ends`:
#
#   cmake -DBUILD=<a configured build folder> -DWORK=<a folder of its own> -P tests/launch/test-ends.cmake
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)

# Sets <out> to the tests below <folder> that start one of <programs> by themselves, and adds to <count> those that don't.
function(started_alone out count folder programs)
  set(alone "")
  file(STRINGS "${folder}/CTestTestfile.cmake" lines REGEX "^(add_test|subdirs)\\(")
  foreach(line IN LISTS lines)
    if(line MATCHES "^add_test\\(([^ ]+) +\"([^\"]+)\"( +\"([^\"]+)\")?")
      set(test "${CMAKE_MATCH_1}")
      set(second "${CMAKE_MATCH_4}")
      cmake_path(GET CMAKE_MATCH_2 STEM LAST_ONLY first)
      cmake_path(GET second STEM LAST_ONLY second)
      if(first IN_LIST programs)
        list(APPEND alone "${test}")
      elseif(first STREQUAL "scfa_test_end" AND second IN_LIST programs)
        math(EXPR ${count} "${${count}} + 1")
      endif()
    elseif(line MATCHES "^subdirs\\(\"?([^\")]+)")
      cmake_path(ABSOLUTE_PATH CMAKE_MATCH_1 BASE_DIRECTORY "${folder}" OUTPUT_VARIABLE below)
      if(EXISTS "${below}/CTestTestfile.cmake")
        started_alone(more ${count} "${below}" "${programs}")
        list(APPEND alone ${more})
      endif()
    endif()
  endforeach()
  set(${out} "${alone}" PARENT_SCOPE)
  set(${count} "${${count}}" PARENT_SCOPE)
endfunction()

# One that is registered without it is found, in a folder below, too.
file(WRITE "${WORK}/CTestTestfile.cmake"
  "add_test([=[good]=] \"/b/scfa_test_end\" \"/b/one_tests\" \"--x\")\nadd_test(other \"/b/python\" \"/b/one_tests\")\nsubdirs(\"below\")\n")
file(WRITE "${WORK}/below/CTestTestfile.cmake" "add_test([=[bad]=] \"/b/two_tests.exe\")\n")
set(guarded 0)
started_alone(alone guarded "${WORK}" "one_tests;two_tests")
if(NOT alone STREQUAL "[=[bad]=]" OR NOT guarded EQUAL 1)
  message(FATAL_ERROR "This test finds nothing: of its own three tests it named \"${alone}\" and counted ${guarded}.")
endif()

file(STRINGS "${BUILD}/gtest-programs.txt" programs)
load_cache("${BUILD}" READ_WITH_PREFIX THE_ CMAKE_CROSSCOMPILING_EMULATOR)
if(THE_CMAKE_CROSSCOMPILING_EMULATOR)
  return()
endif()
set(guarded 0)
started_alone(alone guarded "${BUILD}" "${programs}")
if(alone OR guarded EQUAL 0)
  list(JOIN alone ", " alone)
  message(FATAL_ERROR "ctest starts a GoogleTest program by itself: ${alone}\n"
    "  Why it matters: when it ends early with 0, it passes, and the rest of its cases never ran.\n"
    "  What to do: write add_test(NAME <test> COMMAND <target>) with the target's name, not with its path, so that the "
    "property that cmake/ScfaTests.cmake sets counts. (${guarded} tests are right.)")
endif()
message("${guarded} tests start their program through scfa_test_end")
