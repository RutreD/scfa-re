# scfa_frames (Main.cpp): a project of its own, so that it is built without the game.

# Engine addition: https://github.com/Draiget/scfa-re/issues/940
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
cmake_minimum_required(VERSION ${_scfa_release})
project(ScfaFrames LANGUAGES CXX)

add_executable(scfa_frames Main.cpp Frames.cpp)
target_compile_features(scfa_frames PRIVATE cxx_std_23)
