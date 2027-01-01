# The version a build reports, the changelog, the scripts that make data, and on Windows the tests of the setup.
scfa_lock(tmp/build-info)
scfa_check_run(cmake "-DSCFA_ROOT=${SCFA_ROOT}" "-DWORK=${SCFA_ROOT}/tmp/build-info"
  -P tests/release/BuildInfoTests.cmake)
scfa_unlock(tmp/build-info)
scfa_lock(tmp/fa-lua)
scfa_check_run(cmake -P tests/release/FaLuaTests.cmake)
scfa_unlock(tmp/fa-lua)
scfa_check_run(python3 -m unittest discover -s tools/docs -p test_*.py)
scfa_check_run(python3 -m unittest discover -s tools/neural-bot -p test_*.py)
scfa_check_needs(SYSTEM windows)
scfa_check_configure(clang-x64-release)
scfa_check_build(clang-x64-release --target scfa_setup_tests scfa_re_setup scfa_faf_wrap scfa_release_sign)
scfa_check_run("${SCFA_CHECK_BUILD}/tests/setup/scfa_setup_tests.exe")
