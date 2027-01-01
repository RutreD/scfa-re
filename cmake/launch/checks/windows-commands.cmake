# The commands themselves on a real Windows, and their tests there.
scfa_check_only_on_github("it changes the user's PATH and starts and ends programs, so it needs a computer of its own"
  "tests/launch/on-windows.cmake")
scfa_check_needs(SYSTEM windows)
scfa_check_configure(windows-x64-test)
scfa_check_build(windows-x64-test --target scfa_launch_tests scfa_keyframe_file_tests scfa_test_watch_tests
  scfa_test_end_tests scfa_keyboard_read_tests scfa_speed_tests scfa_nan_sign_tests
  scfa_draw_thread_tests scfa_map_picture_tests)
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error --parallel "${SCFA_CHECK_JOBS}" -R "^launch_")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^engine_objects$")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^release_notes$")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^commit_reach$|^data_folder$|^plan_paths$")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^replays_tool$")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^keyframe_file$")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^test_[ew]")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^keyboard_read$")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^speed$")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^compiler_cache$")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^configured$")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^clean_cache$")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^nan_sign$")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^draw_thread$")
scfa_check_run(ctest --test-dir "${SCFA_CHECK_BUILD}" --output-on-failure --no-tests=error -R "^map_picture$")
scfa_check_run(cmake --preset clang-x86-release)
scfa_check_run(cmake --build --preset clang-x86-release --target scfa_x87_block_tests scfa_nan_sign_tests scfa_difffuzz
  scfa_draw_thread_tests scfa_map_picture_tests)
scfa_check_run(ctest --test-dir build/clang-x86-release --output-on-failure --no-tests=error -R "^x87_block$|^nan_sign$|^draw_thread$|^map_picture$")
