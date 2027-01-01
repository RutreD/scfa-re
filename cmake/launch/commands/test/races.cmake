# test races [<part>...] [ctest options]: finds data races between threads in the tests
#
# Group:     Look for faults
# For:       A change to threads or to what they share. Two threads that use the
#            same memory without an order pass the ordinary tests by luck; in
#            the simulation it is a desync that comes one day. `test` runs this
#            by itself after a change to code.
# Runs:      The build of every test with the compiler's ThreadSanitizer, in a
#            folder of its own, then those whose program can start a thread. A
#            test with a race fails, and its output names the lines of both
#            threads: https://clang.llvm.org/docs/ThreadSanitizer.html
#            So does one that takes two locks in one order here and in the
#            other there, by which two threads can wait for each other for
#            ever. A std::shared_mutex is not among the locks that it knows.
#            Windows has no ThreadSanitizer. There the command runs in WSL 2, in
#            the same checkout: it tests the build of Linux, so the code that the
#            systems share, and not what only Windows compiles. Without WSL, or
#            with one that lacks what a build needs, it starts nothing and says
#            what to install.
# Arguments: ctest's options, which choose from all tests: -R <regex> those
#            whose name matches, --rerun-failed those that failed last time.
# Example:   scfa test races -R jobstream
# Time:      The first build takes as long as that of `test`; the tests take
#            several times as long as without the sanitizer.
# Results:   In build/<os>-<arch>-races/Testing/Temporary: LastTest.log with
#            every report, LastTestsFailed.log with the names of the tests.
# Exit:      0 when no test failed and no race was found, else not 0.

# A part of `test`.
list(APPEND SCFA_TEST_PARTS races)
set(SCFA_TEST_FINDER_races scfa_changed_code)

# Tests that share nothing between threads for the sanitizer to look at, and that take longer under it than all the
# others together:
# - `math_dump`: its second thread only watches. It reads atomic counters, and only for a call that never returns it
#   prints that call's input and ends the program.
# - `launch`: it reads the checkout and starts programs, and has no code of the game. Its threads only wait for one
#   program each, and give the text back through a std::future.
set(SCFA_TESTS_OF_ONE_THREAD math_dump launch)

# Sets <out> to the tests in the build folder <folder> that need no search for races: those above, and those whose
# program calls nothing that starts a thread. A program that cannot be asked counts as one that can: on Linux that is
# every one, since the sanitizer puts a pthread_create of its own into it.
function(scfa_tests_without_threads folder out)
  scfa_cached("${folder}" CMAKE_NM nm)
  scfa_tests("${folder}" names programs)
  set(without "")
  foreach(name program IN ZIP_LISTS names programs)
    string(REGEX REPLACE "^(launch|math_dump)_[0-9a-z]+$" "\\1" whole "${name}") # their parts have one name in the list
    if(NOT whole IN_LIST SCFA_TESTS_OF_ONE_THREAD)
      execute_process(COMMAND "${nm}" -g "${program}" RESULT_VARIABLE status OUTPUT_VARIABLE calls ERROR_QUIET)
      if(NOT status EQUAL 0 OR calls MATCHES " _?pthread_create|U [^\n]*(dispatch_|NSThread)")
        continue()
      endif()
    endif()
    list(APPEND without "${name}")
  endforeach()
  set(${out} "${without}" PARENT_SCOPE)
endfunction()

function(scfa_test_races)
  if(DEFINED SCFA_IN_WSL_test_races)
    scfa_in_wsl(test races ${SCFA_CPP_PARTS_ASKED} ${ARGV})
    return()
  endif()
  set(options ${ARGV})
  scfa_build_tests("test races" races failure ${options})
  if(NOT options AND NOT SCFA_DRY_RUN)
    scfa_build_folder(races folder)
    scfa_tests_without_threads("${folder}" without)
    if(without)
      list(LENGTH without count)
      list(JOIN without "|" names)
      scfa_note("${count} tests have nothing between threads to look at and are left out; `test races -R <regex>` runs those too")
      set(options --exclude-regex "^(${names})$")
    endif()
  endif()
  scfa_run_tests(races "test races" "${failure}" ${options})
endfunction()
