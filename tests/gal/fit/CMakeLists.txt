# A picture of another size than its window (src/scfa/gal/FitPass.h) on real Direct3D 11, Direct3D 12 and Vulkan
# devices, with a window that is never shown. A program of its own: the device is one for the whole process.
add_executable(scfa_fit_pass_tests EXCLUDE_FROM_ALL ../FitPassTests.cpp)
target_link_libraries(scfa_fit_pass_tests PRIVATE scfa_engine gtest_main)
set_target_properties(scfa_fit_pass_tests PROPERTIES FOLDER "Tests/Gal")
add_custom_command(TARGET scfa_fit_pass_tests POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${SCFA_DEPENDENCIES_DIR}/dxc/bin/${SCFA_TARGET_ARCH}/dxcompiler.dll"
          "${SCFA_DEPENDENCIES_DIR}/dxc/bin/${SCFA_TARGET_ARCH}/dxil.dll"
          "$<TARGET_FILE_DIR:scfa_fit_pass_tests>"
  VERBATIM)
add_test(NAME fit_pass COMMAND scfa_fit_pass_tests)
set_tests_properties(fit_pass PROPERTIES LABELS "Gal" TIMEOUT 300)
