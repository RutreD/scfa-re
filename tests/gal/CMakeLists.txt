# Unit tests for the graphics layer's code that runs without a device: the effect layer of the
# Direct3D 12 and Vulkan backends (scfa/gal/effects: text helpers, effect parser, HLSL rewrite,
# parameter store, SPIR-V reading, the effect runtime's objects), the Direct3D 11 override layer
# the effects pass through first, the D3D error tables, gal::Math and the small backend helpers.
# The effect sources are written in the tests; no game data is read. Tests named DISABLED_ show
# a suspected bug; their comments name it.
#
# DXC's two DLLs are copied next to the executable, as next to the game's, for the suites that
# compile the generated HLSL (GalShaderCompiler); they skip when DXC cannot be loaded, and fail then with SCFA_DXC_NEEDED.
#
#   cmake --build --preset clang-x64-release --target scfa_gal_tests
#   ctest --test-dir build/clang-x64-release -L Gal --output-on-failure
#
# The graphics layer and the few files that it calls, without the rest of the engine, so that a pull request can build
# them on Windows (.github/workflows/graphics-tests.yml, which names these files too). RestOfTheEngine.cpp has what the
# layer would call outside them.
add_executable(scfa_gal_tests EXCLUDE_FROM_ALL
  GalTestSupport.cpp
  RestOfTheEngine.cpp
  EffectTextTests.cpp
  EffectDescriptionTests.cpp
  ModernHlslTests.cpp
  EffectParametersTests.cpp
  EffectRuntimeTests.cpp
  EffectSourceD3D11Tests.cpp
  SpirvReflectTests.cpp
  ShaderCompilerTests.cpp
  SettledConstantsTests.cpp
  ShaderJobQueueTests.cpp
  D3DErrorTests.cpp
  PassTimesTests.cpp
  GalMathTests.cpp
  BackendHelperTests.cpp
  CopyRegionTests.cpp
  PipelineDeferTests.cpp
  PipelineBuildWatchTests.cpp
  PipelineListTests.cpp
  SwapChainTests.cpp
  WindowsCursorTests.cpp
)
include(ScfaEngineParts)
scfa_engine_parts(scfa_gal_tests
  FOLDERS scfa/gal
  FILES
    legacy/containers/SlabAllocator.cpp
    legacy/containers/String.cpp
    moho/math/Vector4f.cpp
    platform/windows/LoaderLiftWindows.cpp
    scfa/core/containers/String.cpp
    scfa/core/memory/MemoryRefusal.cpp
    scfa/core/utils/EmbeddedFiles.cpp
    scfa/core/utils/LocalCache.cpp
    scfa/core/utils/Logging.cpp
    scfa/view/ScreenSpaces.cpp)
target_link_libraries(scfa_gal_tests PRIVATE gtest_main scfa_directxtex scfa_zstd
  d3d9 d3d10 d3d11 d3d12 dxgi d3dcompiler dxguid delayimp
  "${SCFA_DXSDK_DIR}/Lib/${SCFA_TARGET_ARCH}/d3dx9.lib")
# d3dx9_43.dll is not part of Windows, and a computer of GitHub has none: only a call to it loads it, as in the game.
target_link_options(scfa_gal_tests PRIVATE /DELAYLOAD:d3dx9_43.dll)
set_target_properties(scfa_gal_tests PROPERTIES FOLDER "Tests/Gal")
add_custom_command(TARGET scfa_gal_tests POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${SCFA_DEPENDENCIES_DIR}/dxc/bin/${SCFA_TARGET_ARCH}/dxcompiler.dll"
          "${SCFA_DEPENDENCIES_DIR}/dxc/bin/${SCFA_TARGET_ARCH}/dxil.dll"
          "$<TARGET_FILE_DIR:scfa_gal_tests>"
  VERBATIM)
add_test(NAME gal COMMAND scfa_gal_tests)
set_tests_properties(gal PROPERTIES LABELS "Gal")

add_subdirectory(fit) # apart: its program links the whole engine (cmake/ScfaEngineParts.cmake)
