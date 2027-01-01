# Builds scfa_frames (Main.cpp), which compares the pictures of a scripted scene, from any folder:
#
#   cmake -P tools/frames/Build.cmake
#   build/frames-tool/scfa_frames --help
#
# It needs CMake, Ninja and a C++ compiler, and does nothing when no source of the program changed.

# Engine addition: https://github.com/Draiget/scfa-re/issues/940
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaSmallTool.cmake")

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
scfa_small_tool(program scfa_frames tools/frames "${ROOT}/build/frames-tool")
message(STATUS "${program}")
