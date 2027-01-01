# Each workflow of a pull request has its file here, and the guards of that rule work.
scfa_check_run(cmake -P cmake/launch/check-files.cmake)
scfa_check_run(cmake -DPROVE=ON -P cmake/launch/check-files.cmake)
# The commit before a run by hand is asked of GitHub. On a computer Git knows it.
scfa_check_setup("gh api")
scfa_check_run(python3 tools/docs/platforms.py check)
scfa_check_run(node .github/scripts/pr-guards.js)
scfa_check_run(node .github/scripts/scam-comments.js)
scfa_check_run(node .github/scripts/playtest-labels.js)
scfa_check_run(node .github/scripts/shipped-form.js)
# The rules of tests/launch. On another system they are part of `test`.
scfa_check_setup("apt-get install" "tools/linux/toolchain.sh")
scfa_check_needs(SYSTEM linux TOOLCHAIN)
scfa_check_configure(linux-clang-x64-release-plain)
scfa_check_build(linux-clang-x64-release-plain --target scfa_launch_tests)
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error --parallel "${SCFA_CHECK_JOBS}" -R "^launch_")
