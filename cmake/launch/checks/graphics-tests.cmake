# The tests of the graphics layer on Windows, for both kinds of processor, with the shader compiler that players get.
scfa_check_needs(SYSTEM windows)
scfa_check_configure(windows-x64-test)
scfa_check_build(windows-x64-test --target scfa_gal_tests)
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^gal$")
scfa_check_configure(clang-x86-release)
scfa_check_build(clang-x86-release --target scfa_gal_tests)
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^gal$")
