# FAF's game version against FAF's own, which needs a network.
scfa_check_needs(TOOLCHAIN)
scfa_check_run(cmake -P cmake/gates/Check.cmake faf-game)
