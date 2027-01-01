# Builds scfa_sampler (Main.cpp), which shows where the time of a program goes, from any folder. It is for 64-bit Windows:
#
#   cmake -P tools/sampler/Build.cmake
#   build/sampler-tool/scfa_sampler --help
#
# It needs CMake, Ninja and a C++ compiler, and does nothing when no source of the program changed.

# Engine addition: https://github.com/Draiget/scfa-re/issues/940
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaSmallTool.cmake")

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
scfa_small_tool(program scfa_sampler tools/sampler "${ROOT}/build/sampler-tool")
message(STATUS "${program}")
