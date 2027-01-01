# Client maths without a device, a window or game data: moho/math, the camera (GeomCamera3, CameraImpl),
# the spatial database, the tesselator, cartographic decal batches, decal bookkeeping, the terrain
# resource's own state and the range renderer's profile table. Windows only: the camera, tesselator and
# render classes are not in Linux's scfa_sim.
#
#   cmake --build --preset clang-x64-release --target scfa_render_math_tests
#   ctest --test-dir build/clang-x64-release -L Render --output-on-failure
add_executable(scfa_render_math_tests EXCLUDE_FROM_ALL
  MathTests.cpp
  SpringDamperTests.cpp
  GeomCameraTests.cpp
  CameraMoveTests.cpp
  SpatialDbTests.cpp
  MeshPoseTests.cpp
  CartographicTests.cpp
  TesselatorTests.cpp
  StrategicIconGroupTests.cpp
)
target_link_libraries(scfa_render_math_tests PRIVATE scfa_engine gtest_main)
set_target_properties(scfa_render_math_tests PROPERTIES FOLDER "Tests/Render")
add_test(NAME render_math COMMAND scfa_render_math_tests)
set_tests_properties(render_math PROPERTIES LABELS "Render")
