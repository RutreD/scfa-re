# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
include("${PROJECT_SOURCE_DIR}/src/platform/sdl/scripted-input/sources.cmake")
list(TRANSFORM SCFA_SCRIPTED_INPUT_SOURCES PREPEND "${PROJECT_SOURCE_DIR}/src/")
add_executable(scfa_scripted_input_tests EXCLUDE_FROM_ALL
  TestInputQueueTests.cpp TestInputScriptTests.cpp TestInputTargetsTests.cpp
  TestInputKeyboardTests.cpp TestInputPointerTests.cpp TestInputDialogsTests.cpp
  "${PROJECT_SOURCE_DIR}/tests/shell/TouchTimersTests.cpp"
  ${SCFA_SCRIPTED_INPUT_SOURCES})
target_include_directories(scfa_scripted_input_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(WIN32)
  target_compile_definitions(scfa_scripted_input_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  target_include_directories(scfa_scripted_input_tests PRIVATE "${PROJECT_SOURCE_DIR}/src/platform/posix/win32")
endif()
if(MSVC)
  target_compile_options(scfa_scripted_input_tests PRIVATE /EHsc /FIplatform/PlatformDefines.h /FIWindows.h)
else()
  target_compile_options(scfa_scripted_input_tests PRIVATE "SHELL:-include platform/PlatformDefines.h -include Windows.h")
endif()
target_compile_definitions(scfa_scripted_input_tests PRIVATE SDL_MAIN_HANDLED)

# Match the pinned SDL mouse layout. Only this test adapter sees its private headers and generated configuration.
add_library(scfa_dummy_mouse_capture OBJECT EXCLUDE_FROM_ALL DummyMouseCapture.cpp)
target_include_directories(scfa_dummy_mouse_capture SYSTEM PRIVATE "$<TARGET_PROPERTY:SDL3::SDL3-static,INCLUDE_DIRECTORIES>")
target_compile_definitions(scfa_dummy_mouse_capture PRIVATE SDL_STATIC_LIB USING_GENERATED_CONFIG_H)
target_link_libraries(scfa_dummy_mouse_capture PRIVATE scfa_codegen SDL3::SDL3-static)
set_target_properties(scfa_dummy_mouse_capture PROPERTIES FOLDER "Tests/Shell")

target_link_libraries(scfa_scripted_input_tests PRIVATE scfa_codegen scfa_scripted_mouse_source SDL3::SDL3-static gtest_main)
# The test compiles the real script producers. Give both them and the driver adapter the project's own settings.
scfa_ours(scfa_scripted_input_tests scfa_dummy_mouse_capture)
set_target_properties(scfa_scripted_input_tests PROPERTIES FOLDER "Tests/Shell")
add_test(NAME scripted_input COMMAND scfa_scripted_input_tests)
set_tests_properties(scripted_input PROPERTIES LABELS "Shell")
