# The licence line at the top of each C and C++ file.
scfa_check_needs(TOOLCHAIN)
scfa_check_run(cmake -P cmake/gates/Check.cmake license-line)
