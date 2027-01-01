# Unit tests for the startup helpers (moho/misc/StartupHelpers.h): path splitting, joining and collapsing, map
# scenario names and the command-line resolution triple. Linux builds the path tests on scfa_sim (cmake/ScfaPosix.cmake).
#
#   cmake --build --preset clang-x64-release --target scfa_startup_tests
#   ctest --test-dir build/clang-x64-release -L Startup --output-on-failure
add_executable(scfa_startup_tests EXCLUDE_FROM_ALL
  StartupPathTests.cpp
  EnvNamesTests.cpp
  StartupArgsTests.cpp
)
target_link_libraries(scfa_startup_tests PRIVATE scfa_engine gtest_main)
set_target_properties(scfa_startup_tests PROPERTIES FOLDER "Tests/Startup")
add_test(NAME startup COMMAND scfa_startup_tests)
set_tests_properties(startup PROPERTIES LABELS "Startup")

# How a simulating PC's part starts on threads of the game (headless/SimulateInGame.cpp, issue #720), with a stand-in for
# the game it plays. Linux and macOS build it in cmake/ScfaPosixClient.cmake.
add_executable(scfa_simulate_in_game_tests EXCLUDE_FROM_ALL
  SimulateInGameTests.cpp
  ${CMAKE_SOURCE_DIR}/src/headless/LiveOptions.cpp
)
target_compile_definitions(scfa_simulate_in_game_tests PRIVATE SCFA_HEADLESS_LIVE=1)
target_link_libraries(scfa_simulate_in_game_tests PRIVATE scfa_engine gtest_main)
set_target_properties(scfa_simulate_in_game_tests PROPERTIES FOLDER "Tests/Startup")
add_test(NAME simulate_in_game COMMAND scfa_simulate_in_game_tests)
set_tests_properties(simulate_in_game PROPERTIES LABELS "Startup")
