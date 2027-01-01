# scfa_tests: one target that builds every GoogleTest executable below a directory.
#
#   scfa_add_tests_target(<directory>)
#
# A target counts as a test when it links gtest or gtest_main, so a new test needs no list
# entry here. Run them all with `ctest --test-dir <build> --output-on-failure`.

function(_scfa_collect_gtest_targets directory out)
  set(found "")
  get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
  foreach(target IN LISTS targets)
    get_target_property(type ${target} TYPE)
    if(NOT type STREQUAL "EXECUTABLE")
      continue()
    endif()
    get_target_property(libraries ${target} LINK_LIBRARIES)
    if(libraries AND ("gtest" IN_LIST libraries OR "gtest_main" IN_LIST libraries))
      list(APPEND found ${target})
    endif()
  endforeach()
  get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
  foreach(child IN LISTS children)
    _scfa_collect_gtest_targets("${child}" child_found)
    list(APPEND found ${child_found})
  endforeach()
  set(${out} "${found}" PARENT_SCOPE)
endfunction()

# Windows has no d3dx9_43.dll of its own: it comes with the DirectX runtime of June 2010, which a player installs. A test
# with the engine in it starts without it, as the game does (src/CMakeLists.txt). A build for coverage keeps the functions
# that no test calls (cmake/settings/diagnose.cmake), so there each test asks for it, and none started: the program ended
# with 0xC0000135 and no word.
function(_scfa_load_direct3d_9_late)
  foreach(target IN LISTS ARGN)
    get_target_property(libraries ${target} LINK_LIBRARIES)
    if("scfa_engine" IN_LIST libraries)
      target_link_options(${target} PRIVATE /DELAYLOAD:d3dx9_43.dll)
      target_link_libraries(${target} PRIVATE delayimp)
      _scfa_take_engine_from_one_file(${target})
    endif()
  endforeach()
endfunction()

# Where each of many programs links the object library scfa_engine, CMake handles all of its objects once per program,
# and "Generating" takes minutes. Here the tests name one response file that lists them, in scfa_engine's order.
function(_scfa_take_engine_from_one_file target)
  if(NOT TARGET scfa_engine_for_tests)
    # scfa_engine's settings and libraries: objects don't come through a library in between.
    add_library(scfa_engine_for_tests INTERFACE)
    target_link_libraries(scfa_engine_for_tests INTERFACE scfa_engine)
    # In the top folder: CMake has each source of a program wait for the commands of the program's own folder, and a
    # test would compile only after the whole engine.
    cmake_language(DEFER DIRECTORY "${PROJECT_SOURCE_DIR}" CALL _scfa_list_engine_objects)
  endif()
  get_target_property(libraries ${target} LINK_LIBRARIES)
  list(TRANSFORM libraries REPLACE "^scfa_engine$" "scfa_engine_for_tests")
  set_property(TARGET ${target} PROPERTY LINK_LIBRARIES "${libraries}")
  # The link reads "@<path>" as the response file <path>, in the place of the objects: before the program's own, so
  # static initialisers run in the same order. The build tool sees a file "@<path>", the stamp of the objects. CMake's
  # link step (vs_link_exe) opens every "@" argument itself, except "@CMakeFiles...", and an opened list of this length
  # is too long for a command line.
  set(stamp "${CMAKE_BINARY_DIR}/@CMakeFiles/scfa-engine-objects")
  set_source_files_properties("${stamp}" TARGET_DIRECTORY ${target} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
  target_sources(${target} PRIVATE "${stamp}")
endfunction()

function(_scfa_list_engine_objects)
  set(stamp "${CMAKE_BINARY_DIR}/@CMakeFiles/scfa-engine-objects")
  set(list "${CMAKE_BINARY_DIR}/CMakeFiles/scfa-engine-objects")
  file(GENERATE OUTPUT "${list}" CONTENT "\"$<JOIN:$<FILTER:$<TARGET_OBJECTS:scfa_engine>,EXCLUDE,\\.pch$>,\"\n\">\"\n")
  add_custom_command(OUTPUT "${stamp}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
    DEPENDS "$<TARGET_OBJECTS:scfa_engine>" "${list}"
    VERBATIM)
  add_custom_target(scfa_engine_objects DEPENDS "${stamp}") # CMake writes a command only for a target
endfunction()

# What the commands start ctest with: it names the tests that stand and where (tools/testwatch/TestWatch.cpp).
# cmake/launch/steps.cmake knows its place in the build folder.
function(_scfa_add_test_watch)
  add_executable(scfa_test_watch EXCLUDE_FROM_ALL "${PROJECT_SOURCE_DIR}/tools/testwatch/TestWatch.cpp")
  target_include_directories(scfa_test_watch PRIVATE "${PROJECT_SOURCE_DIR}/src") # platform/PlatformDefines.h
  target_link_libraries(scfa_test_watch PRIVATE scfa_codegen) # the settings of every program in src and tools
  scfa_ours(scfa_test_watch)
  set(programs scfa_test_watch)
  if(WIN32) # macOS and Linux have a program that reads the stacks of another one
    add_executable(scfa_stackdump EXCLUDE_FROM_ALL "${PROJECT_SOURCE_DIR}/scripts/stackdump.cpp")
    target_include_directories(scfa_stackdump PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(scfa_stackdump PRIVATE scfa_codegen dbghelp)
    scfa_ours(scfa_stackdump)
    list(APPEND programs scfa_stackdump)
  endif()
  set_target_properties(${programs} PROPERTIES FOLDER "Tests" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/testwatch")
  # It names a test that stands, and leaves one that works alone.
  add_executable(scfa_test_watch_tests EXCLUDE_FROM_ALL "${PROJECT_SOURCE_DIR}/tests/platform/TestWatchTests.cpp")
  target_compile_definitions(scfa_test_watch_tests PRIVATE "SCFA_TEST_WATCH=\"$<TARGET_FILE:scfa_test_watch>\""
    "SCFA_TEST_END=\"$<TARGET_FILE:scfa_test_end>\"")
  target_include_directories(scfa_test_watch_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")
  target_link_libraries(scfa_test_watch_tests PRIVATE gtest_main)
  set_target_properties(scfa_test_watch_tests PROPERTIES FOLDER "Tests/Platform")
  add_dependencies(scfa_test_watch_tests ${programs} scfa_test_end)
  add_test(NAME test_watch COMMAND scfa_test_watch_tests)
  set_tests_properties(test_watch PROPERTIES LABELS "Platform")
endfunction()

# ctest judges a program by its exit status alone: one that ends with 0 in the middle passes, and the tests behind that
# point never ran. So it starts each GoogleTest program through one that sees whether the regular end was reached
# (tools/testwatch/TestEnd.cpp), and names the program in gtest-programs.txt, by which the test `test_ends` finds one
# that is registered without it. https://github.com/Draiget/scfa-re/issues/1289
function(_scfa_tests_reach_their_end)
  list(JOIN ARGN "\n" names)
  file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/gtest-programs.txt" CONTENT "${names}\n" @ONLY)
  if(CMAKE_CROSSCOMPILING_EMULATOR) # it starts programs of the other system, and this one would be such a program too
    return()
  endif()
  set_property(TARGET ${ARGN} PROPERTY TEST_LAUNCHER "$<TARGET_FILE:scfa_test_end>")
  foreach(target IN LISTS ARGN)
    add_dependencies(${target} scfa_test_end)
  endforeach()
endfunction()

function(_scfa_add_test_end)
  add_executable(scfa_test_end EXCLUDE_FROM_ALL "${PROJECT_SOURCE_DIR}/tools/testwatch/TestEnd.cpp")
  target_include_directories(scfa_test_end PRIVATE "${PROJECT_SOURCE_DIR}/src") # platform/PlatformDefines.h
  target_link_libraries(scfa_test_end PRIVATE scfa_codegen)
  scfa_ours(scfa_test_end)
  set_target_properties(scfa_test_end PROPERTIES FOLDER "Tests" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/testwatch")
  add_executable(scfa_test_end_tests EXCLUDE_FROM_ALL "${PROJECT_SOURCE_DIR}/tests/platform/TestEndTests.cpp")
  target_compile_definitions(scfa_test_end_tests PRIVATE "SCFA_TEST_END=\"$<TARGET_FILE:scfa_test_end>\"")
  target_include_directories(scfa_test_end_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")
  target_link_libraries(scfa_test_end_tests PRIVATE gtest_main)
  set_target_properties(scfa_test_end_tests PROPERTIES FOLDER "Tests/Platform")
  add_test(NAME test_end COMMAND scfa_test_end_tests)
  add_test(NAME test_ends COMMAND "${CMAKE_COMMAND}" "-DBUILD=${CMAKE_BINARY_DIR}"
    "-DWORK=${CMAKE_BINARY_DIR}/test-ends-test" -P "${PROJECT_SOURCE_DIR}/tests/launch/test-ends.cmake")
  add_test(NAME test_each_has_a_part COMMAND "${CMAKE_COMMAND}" "-DBUILD=${CMAKE_BINARY_DIR}"
    -P "${PROJECT_SOURCE_DIR}/tests/launch/test-parts.cmake")
  set_tests_properties(test_end test_ends test_each_has_a_part PROPERTIES LABELS "Platform")
endfunction()

# Makes scfa_tests_<part> of <targets> for each part of cmake/settings/parts.cmake that has some, and writes the file
# tests-by-part.txt with a line "<part> <target>" for each, by which `scfa test <how> <part>` chooses.
function(_scfa_add_tests_by_part)
  include("${PROJECT_SOURCE_DIR}/cmake/launch/parts.cmake")
  set(lines "")
  set(homeless "")
  foreach(target IN LISTS ARGN)
    get_target_property(sources ${target} SOURCES)
    get_target_property(base ${target} SOURCE_DIR)
    set(paths "")
    foreach(source IN LISTS sources)
      cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${base}" NORMALIZE)
      cmake_path(RELATIVE_PATH source BASE_DIRECTORY "${PROJECT_SOURCE_DIR}")
      list(APPEND paths "${source}")
    endforeach()
    scfa_parts_of_program(parts none ${target} ${paths})
    foreach(home IN LISTS none)
      list(APPEND homeless "${home} (${target})")
    endforeach()
    foreach(part IN LISTS parts)
      list(APPEND of_${part} ${target})
      string(APPEND lines "${part} ${target}\n")
    endforeach()
  endforeach()
  if(homeless)
    list(JOIN homeless ", " homeless)
    message(FATAL_ERROR "No part of the project has these tests: ${homeless}. Name each in a scfa_tests_of row of "
      "cmake/settings/parts.cmake, so that `scfa test <how> <part>` runs it.")
  endif()
  foreach(part IN LISTS SCFA_PARTS)
    if(of_${part})
      add_custom_target(scfa_tests_${part})
      add_dependencies(scfa_tests_${part} ${of_${part}} scfa_test_watch) # ctest is started by it
      if(TARGET scfa_stackdump) # it reads the stacks for it on Windows
        add_dependencies(scfa_tests_${part} scfa_stackdump)
      endif()
      set_target_properties(scfa_tests_${part} PROPERTIES FOLDER "Tests")
    endif()
  endforeach()
  file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/tests-by-part.txt" CONTENT "${lines}" @ONLY)
endfunction()

# A test program that has no case, or whose --gtest_filter names none, fails: else a case that got another name, or whose
# file is no longer linked, passes without having run. ctest reads the file before it starts the tests, so it holds for
# each of them, and not for a program that somebody starts by hand.
# https://google.github.io/googletest/advanced.html#enforcing-having-at-least-one-test-case
# Guard: PartRules.ATestProgramThatRunsNothingFails in tests/launch/PartRules.cpp
function(_scfa_tests_fail_when_empty)
  set(file "${CMAKE_BINARY_DIR}/tests-fail-when-empty.cmake")
  file(CONFIGURE OUTPUT "${file}" @ONLY CONTENT
    "set(ENV{GTEST_FAIL_IF_NO_TEST_LINKED} 1)\nset(ENV{GTEST_FAIL_IF_NO_TEST_SELECTED} 1)\n")
  set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY TEST_INCLUDE_FILES "${file}")
endfunction()

# Sets <out> to the programs of our own below <directory> that a normal build leaves out and that are not in <tests>: the
# tools somebody builds by name, such as the server's test player. The client has builds of its own.
function(_scfa_collect_left_out directory tests out)
  set(found "")
  get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
  foreach(target IN LISTS targets)
    get_target_property(type ${target} TYPE)
    get_target_property(left_out ${target} EXCLUDE_FROM_ALL)
    if(type STREQUAL "EXECUTABLE" AND left_out AND NOT target IN_LIST tests AND NOT target STREQUAL "scfa_client")
      list(APPEND found ${target})
    endif()
  endforeach()
  get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
  foreach(child IN LISTS children)
    file(RELATIVE_PATH place "${PROJECT_SOURCE_DIR}" "${child}")
    if(place MATCHES "^(src|tests|tools)/") # dependencies/ and cmake/deps/ have programs of others
      _scfa_collect_left_out("${child}" "${tests}" child_found)
      list(APPEND found ${child_found})
    endif()
  endforeach()
  set(${out} "${found}" PARENT_SCOPE)
endfunction()

# Gives every test below <directory> a folder of this build for temporary files. Many tests write files of a fixed name
# there, and in the one of the computer two checkouts that test at once would read each other's.
# https://github.com/Draiget/scfa-re/issues/996
function(_scfa_tests_keep_their_files directory)
  set(temporary "${CMAKE_BINARY_DIR}/test-temp")
  file(MAKE_DIRECTORY "${temporary}")
  file(TO_NATIVE_PATH "${temporary}" temporary)
  get_property(tests DIRECTORY "${directory}" PROPERTY TESTS)
  foreach(test IN LISTS tests)
    get_property(environment TEST "${test}" DIRECTORY "${directory}" PROPERTY ENVIRONMENT)
    if(NOT environment MATCHES "TMPDIR=") # a part of a test has its own (cmake/ScfaTestParts.cmake)
      set_property(TEST "${test}" DIRECTORY "${directory}" APPEND PROPERTY ENVIRONMENT
        "TMPDIR=${temporary}" "TMP=${temporary}" "TEMP=${temporary}")
    endif()
  endforeach()
  get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
  foreach(child IN LISTS children)
    _scfa_tests_keep_their_files("${child}")
  endforeach()
endfunction()

function(scfa_add_tests_target directory)
  _scfa_add_test_end()
  _scfa_add_test_watch()
  _scfa_tests_fail_when_empty()
  _scfa_collect_gtest_targets("${directory}" targets)
  _scfa_tests_reach_their_end(${targets})
  # Tests ctest runs that aren't GoogleTest programs: the difffuzz golden check (tools/difffuzz/dump.cmake), and the
  # programs that count their checks themselves.
  foreach(extra scfa_math_dump scfa_light_tests scfa_shadow_tests scfa_ao_tests)
    if(TARGET ${extra})
      list(APPEND targets ${extra})
    endif()
  endforeach()
  list(REMOVE_DUPLICATES targets)
  if(WIN32)
    _scfa_load_direct3d_9_late(${targets})
  endif()
  # Target dependencies, not DEPENDS: the same build order, and the list stays readable as the target's
  # MANUALLY_ADDED_DEPENDENCIES (cmake/ScfaLegacyTargets.cmake links the old program names from it).
  add_custom_target(scfa_tests)
  add_dependencies(scfa_tests ${targets})
  set_target_properties(scfa_tests PROPERTIES FOLDER "Tests")
  _scfa_add_tests_by_part(${targets})
  # The Linux workflow builds the tests of every pull request, so these stop one that breaks them too.
  if(SCFA_PLATFORM_LINUX AND NOT SCFA_PLATFORM_ANDROID)
    _scfa_collect_left_out("${directory}" "${targets}" left_out)
    if(left_out)
      add_dependencies(scfa_tests ${left_out})
      list(JOIN left_out ", " names)
      message(STATUS "scfa_tests: also builds ${names}")
    endif()
  endif()
  # At the end of the configure, when each test is registered.
  cmake_language(DEFER DIRECTORY "${PROJECT_SOURCE_DIR}" CALL _scfa_tests_keep_their_files "${PROJECT_SOURCE_DIR}")
  list(LENGTH targets count)
  message(STATUS "scfa_tests: ${count} test executables")
endfunction()
