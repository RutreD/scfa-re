# The Android client, its app and the app's tests.
scfa_check_only_on_github("the look into the finished app is a script of the shell, and here the build stops when it cannot make these files"
  "unzip -l" "unzip -q")
scfa_check_only_on_github("here the app is always built in the form that people get" "cmake --preset android-arm64-release-plain")
scfa_check_run(node .github/scripts/shipped-form.js)
scfa_check_needs(ANDROID SYSTEM macos linux PROGRAMS java)
scfa_check_configure(android-arm64-release -DSCFA_POSIX_CLIENT=ON -DSCFA_COMPILER_CACHE=ON -DSCFA_LINKER_CACHE=ON)
scfa_check_build(android-arm64-release --target scfa_client)
scfa_check_run(cmake -E chdir android ./gradlew --no-daemon "-PscfaBuildDir=${SCFA_CHECK_BUILD}"
  assembleRelease testReleaseUnitTest)
