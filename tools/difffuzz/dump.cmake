# Engine addition (dedicated-server plan WPR.21): scfa_math_dump, the difffuzz
# targets' own side linked against the engine's objects (README.md,
# "Cross-platform dump"). Included by tests/CMakeLists.txt (Windows, on
# scfa_engine) and cmake/ScfaPosix.cmake (Linux, on scfa_sim), with
# SCFA_MATH_DUMP_ENGINE naming that target.
#
# Built with every build and checked right after it against
# tests/math_dump/golden.txt, retail's outputs (difffuzz --dump): the first two
# blocks per target (131,072 inputs, in parts side by side:
# check_after_build.cmake), and against
# tests/math_dump/retail_values.txt, retail's values for up to 64 inputs per
# target (difffuzz --values, plan WPL.26). The `math_dump_<n>` tests check all
# 1,000,000 inputs and the values.

set(_scfa_math_dump_src "${CMAKE_CURRENT_LIST_DIR}/src")
add_executable(scfa_math_dump
  "${_scfa_math_dump_src}/dump_main.cpp"
  "${_scfa_math_dump_src}/gen.cpp"
  "${_scfa_math_dump_src}/targets_math.cpp"
  "${_scfa_math_dump_src}/targets_sim.cpp"
  "${_scfa_math_dump_src}/sdk_mirror.cpp"
  "${_scfa_math_dump_src}/retail_absent.cpp")
target_compile_definitions(scfa_math_dump PRIVATE DIFFFUZZ_ENGINE_LINKED)
target_include_directories(scfa_math_dump PRIVATE "${_scfa_math_dump_src}")
target_link_libraries(scfa_math_dump PRIVATE ${SCFA_MATH_DUMP_ENGINE})

get_filename_component(_scfa_math_dump_golden "${CMAKE_CURRENT_LIST_DIR}/../../tests/math_dump/golden.txt" ABSOLUTE)
get_filename_component(_scfa_math_dump_values "${CMAKE_CURRENT_LIST_DIR}/../../tests/math_dump/retail_values.txt" ABSOLUTE)
add_custom_command(TARGET scfa_math_dump POST_BUILD
  COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:scfa_math_dump>" "-DGOLDEN=${_scfa_math_dump_golden}"
    "-DVALUES=${_scfa_math_dump_values}" "-DLOGS=${CMAKE_BINARY_DIR}/math-dump-check"
    -P "${CMAKE_CURRENT_LIST_DIR}/check_after_build.cmake"
  COMMENT "Checking the engine's math against retail (tests/math_dump/golden.txt, retail_values.txt)"
  VERBATIM)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaTestParts.cmake")
scfa_add_test_in_parts(math_dump 8 "$<TARGET_FILE:scfa_math_dump>" --check "${_scfa_math_dump_golden}"
  --values "${_scfa_math_dump_values}")
