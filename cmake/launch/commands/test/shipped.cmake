# test shipped [<part>...] [ctest options]: runs the tests on the code that people download
#
# Group:     Look for faults
# For:       A change to the simulation, to the compiler or to its options. The
#            tests of `test release` leave out the optimization across files,
#            as it takes long, so a fault that only this brings out passes them.
#            GitHub runs it every night.
# Runs:      The build of every test with the settings of the game that people
#            download, in a folder of its own, then all of them.
# Arguments: ctest's options: -R <regex> runs the tests whose name matches,
#            --rerun-failed those that failed last time.
#            --target windows-x86, on Windows: the 32-bit game, which has code
#            of its own.
# Example:   scfa test shipped -R lua
# Time:      The first build takes longer than that of `test`: some seventy
#            programs hold the whole engine. Later ones take from the linker's
#            cache what did not change.
# Results:   In build/<os>-<arch>-shipped/Testing/Temporary: LastTest.log with
#            the output of every test, LastTestsFailed.log with the names of
#            those that failed.
# Exit:      0 when no test failed, else not 0.

# A part of `test`.
list(APPEND SCFA_TEST_PARTS shipped)

function(scfa_test_shipped)
  scfa_build_tests("test shipped" shipped failure ${ARGV})
  scfa_run_tests(shipped "test shipped" "${failure}" ${ARGV})
endfunction()
