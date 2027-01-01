# The network model (tools/netmodel): its formulas against their own draws, and its numbers. It reads and writes
# nothing. Added from tests/CMakeLists.txt (Windows) and cmake/ScfaPosix.cmake (Linux and macOS).

add_subdirectory("${PROJECT_SOURCE_DIR}/tools/netmodel" "${CMAKE_BINARY_DIR}/netmodel-tool")

add_executable(scfa_netmodel_tests EXCLUDE_FROM_ALL DistTests.cpp ModelTests.cpp)
target_link_libraries(scfa_netmodel_tests PRIVATE scfa_netmodel_core scfa_codegen gtest_main)
scfa_ours(scfa_netmodel_tests)
set_target_properties(scfa_netmodel_tests PROPERTIES FOLDER "Tests/Net")
add_test(NAME netmodel COMMAND scfa_netmodel_tests)
set_tests_properties(netmodel PROPERTIES LABELS "Net")
