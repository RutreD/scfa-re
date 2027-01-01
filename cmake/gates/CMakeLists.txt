# scfa_gates (Gates.cpp) on its own, for the machine that builds: a cross build cannot run the program that it builds
# for its target, and the checks of a pull request need no other part of the game. cmake/ScfaGates.cmake builds this
# project then, and so does cmake/gates/Check.cmake.
cmake_minimum_required(VERSION 3.25)
project(ScfaGates LANGUAGES CXX)

find_package(Threads REQUIRED)
add_executable(scfa_gates Gates.cpp FafGameVersion.cpp LicenseLine.cpp MathCalls.cpp NothrowNew.cpp PlatformMacros.cpp
  SharedFields.cpp SourceLines.cpp X87Includes.cpp ../../src/scfa/core/algorithms/SHA256.cpp)
target_compile_features(scfa_gates PRIVATE cxx_std_23)
target_include_directories(scfa_gates PRIVATE ../../src)
target_link_libraries(scfa_gates PRIVATE Threads::Threads)
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  target_compile_definitions(scfa_gates PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
