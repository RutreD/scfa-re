# Builds scfa_code_compare (Main.cpp), which compares the machine code of two builds, from any folder:
#
#   cmake -P tools/code-compare/Build.cmake
#   build/code-compare/scfa_code_compare --help
#
# It needs CMake, Ninja and a C++ compiler, and does nothing when no source of the program changed.

# Engine addition: https://github.com/Draiget/scfa-re/issues/940
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaSmallTool.cmake")

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
scfa_small_tool(program scfa_code_compare tools/code-compare "${ROOT}/build/code-compare")
message(STATUS "${program}")
