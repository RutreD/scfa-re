# scfa_replays (Main.cpp), the program that plays recorded games: a project of its own, so that it is built where the game
# is not, and again only when a source of its own changed. scfa_small_tool (cmake/ScfaSmallTool.cmake) builds it.

# Engine addition: https://github.com/Draiget/scfa-re/issues/908
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
cmake_minimum_required(VERSION ${_scfa_release})
project(ScfaReplays LANGUAGES C CXX)

get_filename_component(_scfa_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
list(APPEND CMAKE_MODULE_PATH "${_scfa_root}/cmake")
include(ScfaPlatform)

# ---- The two libraries that unpack recordings ----
set(SCFA_DEPENDENCIES_DIR "${_scfa_root}/dependencies")
set(SCFA_DEPENDENCIES_ONLY zlib zstd)
include(ScfaDependencies)
add_library(scfa_codegen INTERFACE) # the game's options for its libraries; this program takes CMake's
add_subdirectory("${_scfa_root}/cmake/deps/zlib" zlib)
add_subdirectory("${_scfa_root}/cmake/deps/zstd" zstd)

# ---- The program ----
if(SCFA_PLATFORM_WINDOWS)
  set(_scfa_process "${_scfa_root}/src/platform/windows/ProcessWindows.cpp")
else()
  set(_scfa_process "${_scfa_root}/src/platform/posix/ProcessPosix.cpp")
endif()
include(Sources.cmake)
add_executable(scfa_replays Main.cpp ${SCFA_REPLAYS_SOURCES} "${_scfa_process}"
  "${_scfa_root}/src/online/FafReplay.cpp" "${_scfa_root}/src/online/Json.cpp"
  "${_scfa_root}/src/headless/SimProbeReplay.cpp"
  "${_scfa_root}/src/remote/SyncPolicy.cpp" "${_scfa_root}/src/scfa/core/algorithms/SHA256.cpp")
target_compile_features(scfa_replays PRIVATE cxx_std_23)
target_include_directories(scfa_replays PRIVATE "${_scfa_root}/src")
target_link_libraries(scfa_replays PRIVATE scfa_zlib scfa_zstd)
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  target_compile_options(scfa_replays PRIVATE /EHsc /W4 /utf-8)
  target_compile_definitions(scfa_replays PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
else()
  target_compile_options(scfa_replays PRIVATE -Wall -Wextra)
endif()
if(SCFA_PLATFORM_WINDOWS)
  target_link_libraries(scfa_replays PRIVATE ole32 shell32)
endif()
