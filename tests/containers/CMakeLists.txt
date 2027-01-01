# The fa:: (src/legacy/containers, src/legacy/algorithms, src/legacy/thread) and scfa:: (src/scfa/core/containers)
# container templates, mostly checked against a std:: container driven by the same seeded
# operations. Tests named DISABLED_ show a suspected bug; their comments name it.
#
#   cmake --build --preset clang-x64-release --target scfa_container_tests
#   ctest --test-dir build/clang-x64-release -L Containers
add_executable(scfa_container_tests EXCLUDE_FROM_ALL
  AStarOpenHeapTests.cpp
  FlowFieldGridTests.cpp
  ScfaContainerTests.cpp
  ScfaFastVectorTests.cpp
  ScfaStringTests.cpp
  SortedVectorMapTests.cpp
  LegacyAlgorithmTests.cpp
  LegacyDequeTests.cpp
  LegacyHashMapTests.cpp
  LegacyListTests.cpp
  LegacyStringTests.cpp
  LegacyTreeTests.cpp
  LegacyThreadTests.cpp
  LegacyVectorTests.cpp
  ThreadSlotTests.cpp
)
target_link_libraries(scfa_container_tests PRIVATE scfa_engine gtest_main)
set_target_properties(scfa_container_tests PROPERTIES FOLDER "Tests/Containers")
add_test(NAME containers COMMAND scfa_container_tests)
set_tests_properties(containers PROPERTIES LABELS "Containers")
