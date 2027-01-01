# scfa_release_check (Main.cpp) on its own: the packages of a release are looked at where nothing of the game is built.
# tools/release/Release.cmake builds this project and starts its program.

# Engine addition: https://github.com/Draiget/scfa-re/issues/942
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
cmake_minimum_required(VERSION ${_scfa_release})
project(ScfaReleaseCheck LANGUAGES CXX)

add_executable(scfa_release_check Main.cpp EmbeddedData.cpp FafNotes.cpp GlibcVersions.cpp Manifest.cpp
  Notes.cpp ParityGate.cpp ProgramVersion.cpp ReleaseNotes.cpp ../../../src/online/Json.cpp)
target_compile_features(scfa_release_check PRIVATE cxx_std_23)
target_include_directories(scfa_release_check PRIVATE ../../../src)
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  target_compile_options(scfa_release_check PRIVATE /EHsc)
  target_compile_definitions(scfa_release_check PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
