# The changed C++ lines, and the platform tests (#if) and requests for memory that the change adds, committed or not.
scfa_check_command(format --check FOR "git clang-format")
scfa_check_needs(TOOLCHAIN)
scfa_change_head(head)
scfa_check_run(cmake -P cmake/gates/Check.cmake platform-macros "${SCFA_CHANGE_BASE}" "${head}")
scfa_check_run(cmake -P cmake/gates/Check.cmake nothrow-new "${SCFA_CHANGE_BASE}" "${head}")
