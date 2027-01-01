# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
# scfa_difffuzz compares the engine's mathematics with the original game's, whose image it maps into itself, so it is a
# 32-bit Windows program (README.md). It takes the sources it compares alone, with the engine's own compiler and
# options, and no engine library. Included by tests/CMakeLists.txt; .github/workflows/windows-commands.yml builds it.
set(_scfa_difffuzz_src "${CMAKE_CURRENT_LIST_DIR}/src")
set(_scfa_difffuzz_engine "${PROJECT_SOURCE_DIR}/src")
add_executable(scfa_difffuzz EXCLUDE_FROM_ALL
  "${_scfa_difffuzz_src}/main.cpp"
  "${_scfa_difffuzz_src}/pe_image.cpp"
  "${_scfa_difffuzz_src}/retail_thunks.cpp"
  "${_scfa_difffuzz_src}/targets_math.cpp"
  "${_scfa_difffuzz_src}/targets_sim.cpp"
  "${_scfa_difffuzz_src}/gen.cpp"
  "${_scfa_difffuzz_src}/sdk_mirror.cpp"
  "${_scfa_difffuzz_src}/engine_absent.cpp"
  "${_scfa_difffuzz_src}/spec_rows.cpp"
  "${_scfa_difffuzz_src}/spec_stub.cpp"
  "${_scfa_difffuzz_src}/spec_run.cpp"
  "${_scfa_difffuzz_engine}/moho/math/QuaternionMath.cpp"
  "${_scfa_difffuzz_engine}/moho/math/Vector2f.cpp"
  "${_scfa_difffuzz_engine}/moho/math/Vector3f.cpp"
  "${_scfa_difffuzz_engine}/moho/math/Vector4f.cpp"
  "${_scfa_difffuzz_engine}/moho/math/GridPos.cpp"
  "${_scfa_difffuzz_engine}/moho/math/Segment3.cpp"
  "${_scfa_difffuzz_engine}/moho/math/AxisAlignedBounds.cpp"
  "${_scfa_difffuzz_engine}/moho/math/GeomQueries.cpp"
  "${_scfa_difffuzz_engine}/moho/collision/CColPrimitiveBase.cpp"
  "${_scfa_difffuzz_engine}/legacy/math/X87Math.cpp"
  "${_scfa_difffuzz_engine}/legacy/math/Libm.cpp"
  "${_scfa_difffuzz_engine}/scfa/core/containers/BitArray2D.cpp")
target_include_directories(scfa_difffuzz PRIVATE "${_scfa_difffuzz_engine}" "${_scfa_difffuzz_src}")
target_compile_definitions(scfa_difffuzz PRIVATE _CONSOLE)
target_link_libraries(scfa_difffuzz PRIVATE scfa_codegen)
scfa_ours(scfa_difffuzz)
target_compile_options(scfa_difffuzz PRIVATE /EHsc) # the containers' headers throw
# The original's image has no relocations: it goes to its own base, 0x00400000, so this program stays away from there.
target_link_options(scfa_difffuzz PRIVATE /SUBSYSTEM:CONSOLE /BASE:0x10000000 /FIXED:NO /DYNAMICBASE:NO
  /INCREMENTAL:NO)
set_target_properties(scfa_difffuzz PROPERTIES FOLDER "Tests/Existing")
