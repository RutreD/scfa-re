# scfa_argorder_scan (ArgOrderScan.cpp): a project of its own, as only it needs the library of clang.

# Engine addition: https://github.com/Draiget/scfa-re/issues/940
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
cmake_minimum_required(VERSION ${_scfa_release})
project(ScfaArgOrder LANGUAGES CXX)

set(SCFA_LLVM_ROOT "" CACHE PATH "The folder of LLVM: include/clang-c and libclang")
find_library(_scfa_libclang NAMES clang libclang HINTS "${SCFA_LLVM_ROOT}/lib" REQUIRED)
add_executable(scfa_argorder_scan ArgOrderScan.cpp)
target_compile_features(scfa_argorder_scan PRIVATE cxx_std_23)
target_include_directories(scfa_argorder_scan SYSTEM PRIVATE "${SCFA_LLVM_ROOT}/include")
target_link_libraries(scfa_argorder_scan PRIVATE "${_scfa_libclang}")
