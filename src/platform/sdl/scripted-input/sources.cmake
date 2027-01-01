# https://github.com/Draiget/scfa-re/blob/master/docs/development/SCRIPTED_INPUT.md#how-to-change-it
# Paths relative to src/. The client, the macOS loader probe and the scripted-input fixture
# compile the same providers. Keep their order at the original registration in src/sources.cmake.
set(SCFA_SCRIPTED_INPUT_SOURCES
  platform/sdl/TestInput.cpp
  platform/sdl/scripted-input/Arguments.cpp
  platform/sdl/scripted-input/Clipboard.cpp
  platform/sdl/scripted-input/Keyboard.cpp
  platform/sdl/scripted-input/NativeMouse.cpp
  platform/sdl/scripted-input/Pointer.cpp
  platform/sdl/scripted-input/Targets.cpp)
