# scfa_sampler (Main.cpp): a project of its own, so that it is built without the game. It is for 64-bit Windows: the
# other systems have samplers of their own (tools/perf).

# Engine addition: https://github.com/Draiget/scfa-re/issues/940
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
cmake_minimum_required(VERSION ${_scfa_release})
project(ScfaSampler LANGUAGES CXX)

add_executable(scfa_sampler Main.cpp Calls.cpp Watch.cpp)
target_compile_features(scfa_sampler PRIVATE cxx_std_23)
target_include_directories(scfa_sampler PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../src")
target_compile_options(scfa_sampler PRIVATE /EHsc /W4 /utf-8)
target_compile_definitions(scfa_sampler PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(scfa_sampler PRIVATE dbghelp winmm)
