# GoogleTest (BSD-3-Clause, LICENSE in the tree): the framework of the engine's tests
# (tests/README.md). dependencies/googletest is the tag's source archive,
# its row in cmake/settings/tools.cmake. gtest and gtest_main as static libraries on the project's static
# runtime (/MT), without gmock. SCFA_GTEST_DIR, as a variable or in the environment, is for a tree
# that can't write to its dependencies folder.
#
# Not optional: scfa_sim_math_tests links gtest and is part of every build (tests/CMakeLists.txt,
# cmake/ScfaPosix.cmake), so a missing tree stops the configure here instead of the link later.

include("${CMAKE_CURRENT_LIST_DIR}/../../ScfaLibraryFolder.cmake")
scfa_library_folder(SCFA_GTEST_DIR _scfa_ours googletest SCFA_GTEST_DIR)
if(NOT EXISTS "${SCFA_GTEST_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "Dependencies: googletest not found in ${SCFA_GTEST_DIR}")
endif()

set(BUILD_GMOCK OFF CACHE BOOL "Builds the googlemock subproject" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "Enable installation of googletest" FORCE)
set(gtest_force_shared_crt OFF CACHE BOOL "Use shared (DLL) run-time lib even when Google Test is built as static lib" FORCE)
set(gtest_build_tests OFF CACHE BOOL "Build all of gtest's own tests." FORCE)
set(gtest_build_samples OFF CACHE BOOL "Build gtest's sample programs." FORCE)

add_subdirectory("${SCFA_GTEST_DIR}" "${CMAKE_BINARY_DIR}/dependencies/googletest" EXCLUDE_FROM_ALL)

# In each test program itself: from a library the linker takes only what something asks for.
if(SCFA_ASAN AND SCFA_PLATFORM_MACOS)
  target_sources(gtest INTERFACE "${PROJECT_SOURCE_DIR}/tests/memory/KnownFaultsOfMacOs.cpp")
endif()

foreach(_target gtest gtest_main)
  set_target_properties(${_target} PROPERTIES FOLDER "dependencies")
  if(MSVC)
    target_compile_options(${_target} PRIVATE /EHsc /WX- -Wno-everything)
  endif()
endforeach()
