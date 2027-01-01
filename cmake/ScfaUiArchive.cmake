# scfa-ui.nx2: what the engine's own interface takes as files and data/scfa does not have: its typeface Exo 2 with the
# licence (a pinned dependency) and the project's logo (docs/images/logo.png). Everything else of the interface the
# engine draws itself (moho/ui/UiDrawings.h, issue #960). The Windows executables carry the files inside, in scfa.nx2
# (cmake/ScfaDataArchive.cmake); a development build and the other systems mount the archive next to the executable at
# /scfa (moho/misc/StartupHelpers.cpp, AppendEngineHookFolder).

include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/ScfaLuaArchive.cmake") # scfa_pack_zip
include("${CMAKE_CURRENT_LIST_DIR}/ScfaUiFonts.cmake")
set(SCFA_UI_FILES "${CMAKE_BINARY_DIR}/ui-archive/files" CACHE INTERNAL "The files of scfa-ui.nx2, by their names in it")
set(SCFA_UI_ARCHIVE "${CMAKE_BINARY_DIR}/ui-archive/scfa-ui.nx2" CACHE INTERNAL "scfa-ui.nx2 as the build packs it")

set(_scfa_ui_faces "")
foreach(_font IN LISTS SCFA_UI_FONTS)
  set(_face "${SCFA_DEPENDENCIES_DIR}/exo2/${_font}")
  # Without a face the interface would show another one and say nothing.
  if(NOT EXISTS "${_face}")
    message(FATAL_ERROR "${_face} is missing, a file of the interface's typeface. Delete the folder "
      "${SCFA_DEPENDENCIES_DIR}/exo2 and configure again: that unpacks it anew.")
  endif()
  list(APPEND _scfa_ui_faces "${_face}")
endforeach()
set(_scfa_ui_logo "${PROJECT_SOURCE_DIR}/docs/images/logo.png")
add_custom_command(
  OUTPUT "${SCFA_UI_ARCHIVE}"
  COMMAND "${CMAKE_COMMAND}" -E rm -rf "${SCFA_UI_FILES}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${SCFA_UI_FILES}/fonts" "${SCFA_UI_FILES}/textures/ui/launcher"
  COMMAND "${CMAKE_COMMAND}" -E copy ${_scfa_ui_faces} "${SCFA_UI_FILES}/fonts"
  COMMAND "${CMAKE_COMMAND}" -E copy "${_scfa_ui_logo}" "${SCFA_UI_FILES}/textures/ui/launcher/logo.png"
  COMMAND "${SCFA_PACK_ZIP}" "${SCFA_UI_ARCHIVE}" --tree "${SCFA_UI_FILES}"
  DEPENDS scfa_pack_zip "${SCFA_PACK_ZIP}" ${_scfa_ui_faces} "${_scfa_ui_logo}"
  COMMENT "Packing scfa-ui.nx2"
  VERBATIM)
add_custom_target(scfa_ui_archive DEPENDS "${SCFA_UI_ARCHIVE}")

# Puts scfa-ui.nx2 in `directory`, the folder `target`'s executable is built into.
function(scfa_stage_ui_archive target directory)
  set(_staged "${directory}/scfa-ui.nx2")
  add_custom_command(
    OUTPUT "${_staged}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SCFA_UI_ARCHIVE}" "${_staged}"
    DEPENDS "${SCFA_UI_ARCHIVE}"
    VERBATIM)
  add_custom_target(${target}_ui_archive DEPENDS "${_staged}")
  add_dependencies(${target}_ui_archive scfa_ui_archive)
  add_dependencies(${target} ${target}_ui_archive)
endfunction()
