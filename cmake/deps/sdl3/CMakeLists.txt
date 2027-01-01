# SDL (zlib), static, for the Windows client (issue #407): the windows, input, clipboard,
# message boxes, file and folder pickers (platform/Window.h, src/platform/sdl) and the renderer
# the developer windows draw Dear ImGui with (src/platform/sdl/ToolWindow.cpp). dependencies/SDL3
# is the release archive, its row in cmake/settings/tools.cmake. The Linux client
# builds the same tree with its audio, for FAudio (cmake/ScfaPosixClient.cmake).

set(_sdl "${SCFA_DEPENDENCIES_DIR}/SDL3")
if(NOT EXISTS "${_sdl}/CMakeLists.txt")
  message(FATAL_ERROR "SDL3 sources not found in ${_sdl} (configure with SCFA_FETCH_DEPENDENCIES=ON)")
endif()

include(ScfaSdl)
scfa_choose_sdl_parts()
add_subdirectory("${_sdl}" "${CMAKE_BINARY_DIR}/deps/SDL3" EXCLUDE_FROM_ALL SYSTEM)
set_target_properties(SDL3-static PROPERTIES FOLDER "dependencies")
