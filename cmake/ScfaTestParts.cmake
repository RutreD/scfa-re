# One test program as several tests that ctest runs side by side.
#
#   scfa_add_test_in_parts(<name> <count> <command>...)
#
# Adds <name>_1 to <name>_<count>. GoogleTest gives each case to exactly one of them, by the two variables below;
# scfa_math_dump divides its targets the same way (tools/difffuzz/src/dump_main.cpp). The parts run at the same time, so
# each has a folder of its own for temporary files: cases that use the same name there would meet in different parts.
# COST starts them before the short tests, else everything waits for them at the end.

#
#   scfa_add_test_by_case(<name> <program> <source file> [<property> <value>]...)
#
# Adds <name>.<suite>.<case> for each case of the file, for a program whose cases skip without data that few have: as
# one test it would count as passed with nothing checked, and ctest names the skipped ones now. The cases come from the
# text of the file, so that they are there before the program is built. They run one after another, as in one program.

include_guard(GLOBAL)

function(scfa_add_test_in_parts name count)
  foreach(part RANGE 1 ${count})
    math(EXPR index "${part} - 1")
    set(temporary "${CMAKE_BINARY_DIR}/test-parts/${name}_${part}")
    file(MAKE_DIRECTORY "${temporary}")
    add_test(NAME ${name}_${part} COMMAND ${ARGN})
    set_tests_properties(${name}_${part} PROPERTIES COST 100 ENVIRONMENT
      "GTEST_TOTAL_SHARDS=${count};GTEST_SHARD_INDEX=${index};TMPDIR=${temporary};TMP=${temporary};TEMP=${temporary}")
  endforeach()
endfunction()

function(scfa_add_test_by_case name program source)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
  file(READ "${source}" text)
  string(REGEX MATCHALL "TEST\\([ \n]*[A-Za-z0-9_]+,[ \n]*[A-Za-z0-9_]+[ \n]*\\)" cases "${text}")
  if(NOT cases)
    message(FATAL_ERROR "scfa_add_test_by_case: ${source} has no TEST(")
  endif()
  foreach(case IN LISTS cases)
    string(REGEX REPLACE "TEST\\([ \n]*([A-Za-z0-9_]+),[ \n]*([A-Za-z0-9_]+).*" "\\1.\\2" case "${case}")
    add_test(NAME ${name}.${case} COMMAND ${program} --gtest_filter=${case})
    # "Running 0 tests": the case is not in this build (an #if around it).
    set_tests_properties(${name}.${case} PROPERTIES RESOURCE_LOCK ${name}
      SKIP_REGULAR_EXPRESSION "\\[  SKIPPED \\];Running 0 tests" ${ARGN})
  endforeach()
endfunction()
