# Who writes the simulation's shared fields.
scfa_check_needs(TOOLCHAIN)
scfa_check_run(cmake -P cmake/gates/Check.cmake shared-fields)
scfa_check_run(cmake -P cmake/gates/Check.cmake nothrow-new)
