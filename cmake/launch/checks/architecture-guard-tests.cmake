# Whether the program that holds modules to their architecture still finds each fault.
scfa_check_run(cmake -P tests/architecture-guard/RunTests.cmake)
scfa_check_run(cmake -P tools/architecture-guard/Check.cmake)
