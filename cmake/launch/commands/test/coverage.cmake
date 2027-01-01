# test coverage [<part>...] [ctest options]: shows which lines the tests reach
#
# Group:     Look for faults
# For:       Finding code that no test runs, for example the lines you changed.
# Runs:      The build of the profile coverage, which counts how often each line
#            runs; every test, one for each hardware thread at a time; and
#            tools/coverage/Report.cmake. What does not build and tests that fail
#            stop neither the rest nor the report.
# Arguments: ctest's, as for test. -R <regex> counts only those tests;
#            --rerun-failed adds to the counts of the run before. -N only
#            builds and lists the tests: the counts and the report stay.
# Example:   scfa test coverage -R sim_math
# Time:      Long in a new folder, where everything is built first, apart from
#            the game's own build; later as long as the tests, which run slower
#            than in `test`.
# Results:   In tmp/coverage: html/index.html shows the source line by line,
#            folders.txt sums it up by folder and summary.txt by file. The
#            source is the engine's, without tests and dependencies.
# Exit:      0 when everything was built and passed; else not 0, and the last
#            lines name what failed and how to repeat only that.

function(scfa_test_coverage)
  scfa_build_tests("test coverage" coverage failure ${ARGV})
  scfa_build_folder(coverage folder)
  set(results tmp/coverage)
  set(only_lists ${ARGV})
  list(FILTER only_lists INCLUDE REGEX "^(-N|--show-only.*)$")
  if(NOT only_lists)
    scfa_own_folder("${results}")
  endif()
  if(NOT only_lists AND NOT "--rerun-failed" IN_LIST ARGV)
    # The counts of an earlier run would add up with these.
    scfa_remove("${results}/raw")
    scfa_run("" cmake -E make_directory "${results}/raw")
  endif()
  scfa_test_command(tests coverage ${ARGV}) # its test preset names the files of the counts
  scfa_try_logged(status "${SCFA_HOST}-coverage-test" "" ${tests})
  set(report_status 0)
  if(NOT only_lists)
    # Its last lines sum the report up and name the folder.
    set(report cmake "-DBUILD=${folder}" "-DOUT=${results}" -P tools/coverage/Report.cmake)
    scfa_try(report_status ${report})
  endif()
  # What failed comes after the report, and how to repeat the tests last.
  set(failed 0)
  if(failure)
    if(NOT only_lists)
      string(APPEND failure "\nIn the report, the lines that only their tests run count as never run.")
    endif()
    message("${failure}")
    set(failed 1)
  endif()
  if(NOT report_status EQUAL 0) # also when a test that crashed spoiled its counts
    scfa_failure(text "${report_status}" "" ${report})
    message("${text}")
    set(failed "${report_status}")
  endif()
  if(NOT status EQUAL 0)
    scfa_failure(text "${status}" "Only the failed tests again: ${SCFA_COMMAND} test coverage --rerun-failed" ${tests})
    message("${text}")
    set(failed "${status}")
  endif()
  if(NOT failed EQUAL 0)
    scfa_exit("${failed}")
  endif()
endfunction()
