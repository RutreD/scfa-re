# The Linux client, every test, and the versions of glibc that the client needs, as Linux players get them.
scfa_check_setup("apt-get install" "toolchain.sh --client")
scfa_check_needs(SYSTEM linux TOOLCHAIN)
scfa_check_configure(linux-clang-x64-release-plain -DSCFA_LINUX_CLIENT=ON -DSCFA_COMPILER_CACHE=ON)
scfa_check_build(linux-clang-x64-release-plain --target scfa_tests)
scfa_check_run(cmake "-DFOLDER=${SCFA_ROOT}/${SCFA_CHECK_BUILD}/effects" -P cmake/ScfaStockEffects.cmake)
scfa_check_run(cmake -E env "SCFA_STOCK_FX_DIR=${SCFA_ROOT}/${SCFA_CHECK_BUILD}/effects"
  ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error
  --parallel "${SCFA_CHECK_JOBS}" --timeout 1000000000) # no limit, see testPresets in CMakePresets.json
scfa_check_command(check --plan --graph "linux-x64=${SCFA_CHECK_BUILD}" FOR "./scfa check --plan --graph")
scfa_check_configure(linux-clang-x64-release -DSCFA_LINUX_CLIENT=ON -DSCFA_COMPILER_CACHE=ON)
scfa_check_build(linux-clang-x64-release --target scfa_client)
scfa_check_run(cmake -P tools/release/Release.cmake glibc report "${SCFA_CHECK_BUILD}/scfa_client")
scfa_check_run(node .github/scripts/shipped-form.js)
scfa_check_only_on_github("here the checkout can have new files of your own" "git ls-files -o")
