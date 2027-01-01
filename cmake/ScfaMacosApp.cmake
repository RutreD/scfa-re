# Added in our engine implementation (macOS milestone, #272): the macOS app, "Forged Alliance (scfa-re).app", built
# on the Mac it runs on from a client build (SCFA_POSIX_CLIENT=ON), as docs/playing/MACOS.md describes:
#
#   cmake --preset macos-clang-arm64-release -DSCFA_POSIX_CLIENT=ON
#   cmake --build --preset macos-clang-arm64-release --target scfa_macos_app
#
# The app holds the client, its libraries (MoltenVK, DXC), the engine's own data (scfa/, scfa-lua.nx2, scfa-ui.nx2 when
# built), the server that hosts a game "On my PC", scfa-re-setup for FAF's game files, and its start script
# (tools/release/macos/launcher.sh) as the app's program: everything the engine looks for beside its program is in
# Contents/MacOS, the data as links to Contents/Resources. The icon is the project's logo (docs/images/logo.png); Info.plist carries the build's version
# (cmake/ScfaBuildInfo.cmake). The app is signed with SCFA_MACOS_SIGN_IDENTITY: "-" signs it for the Mac that built it
# only; a Developer ID identity also turns on the hardened runtime that notarization asks for (not tried yet, #272).
# tools/release/macos/build.sh builds it and copies it into Applications.
#
# The same file is the target's script (cmake -P), which assembles the app in a fresh folder and then replaces the
# old one, so a failed step leaves the previous app as it was.

include("${CMAKE_CURRENT_LIST_DIR}/ScfaGlob.cmake")
if(CMAKE_SCRIPT_MODE_FILE)
  # --- Script mode: APP, CLIENT, DATA_DIR, ICON, SETUP, SERVER (may be empty), SOURCE_DIR, BUILD_INFO, MIN_MACOS, IDENTITY -----------
  get_filename_component(_app_name "${APP}" NAME_WLE)
  set(_work "${APP}.new")
  set(_macos "${_work}/Contents/MacOS")
  set(_resources "${_work}/Contents/Resources")
  file(REMOVE_RECURSE "${_work}")
  file(MAKE_DIRECTORY "${_macos}" "${_resources}")

  # The engine finds its libraries, its data and the server beside its own program.
  file(COPY "${CLIENT}" DESTINATION "${_macos}" USE_SOURCE_PERMISSIONS)
  file(COPY "${SETUP}" DESTINATION "${_macos}" USE_SOURCE_PERMISSIONS)
  if(SERVER)
    file(COPY "${SERVER}" DESTINATION "${_macos}" USE_SOURCE_PERMISSIONS)
  endif()
  scfa_glob_pattern(pattern "${DATA_DIR}")
  file(GLOB _libraries "${pattern}/*.dylib")
  if(NOT _libraries)
    message(FATAL_ERROR "No libraries beside ${CLIENT}: the client's build copies MoltenVK and DXC there")
  endif()
  file(COPY ${_libraries} DESTINATION "${_macos}" FOLLOW_SYMLINK_CHAIN)
  # MoltenVK comes for Intel too, which the game is not built for: only what the client itself is for stays.
  execute_process(COMMAND xcrun lipo -archs "${CLIENT}" OUTPUT_VARIABLE _arch OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)
  foreach(_library IN LISTS _libraries)
    get_filename_component(_library "${_library}" NAME)
    execute_process(COMMAND xcrun lipo -archs "${_macos}/${_library}" OUTPUT_VARIABLE _archs
      OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    if(NOT _archs STREQUAL _arch AND NOT IS_SYMLINK "${_macos}/${_library}")
      execute_process(COMMAND xcrun lipo "${_macos}/${_library}" -thin "${_arch}" -output "${_macos}/${_library}"
        COMMAND_ERROR_IS_FATAL ANY)
    endif()
  endforeach()
  # macOS takes each file beside the programs for a program and keeps its signature in the file's attributes, which many
  # unpackers lose: the app was then "damaged". In Resources the data is sealed by the app's own list, and a link lets
  # the engine find it beside its program.
  foreach(_data scfa scfa-lua.nx2 scfa-ui.nx2)
    if(EXISTS "${DATA_DIR}/${_data}")
      file(COPY "${DATA_DIR}/${_data}" DESTINATION "${_resources}")
      file(CREATE_LINK "../Resources/${_data}" "${_macos}/${_data}" SYMBOLIC)
    else()
      message(FATAL_ERROR "No ${_data} beside ${CLIENT}")
    endif()
  endforeach()
  # FAF's client can update its game files independently of the app. Use the same list the engine reports.
  file(STRINGS "${BUILD_INFO}" _tested_line REGEX "^#define SCFA_TESTED_GAME_VERSIONS ")
  string(REGEX MATCH "[0-9,]+" SCFA_APP_GAME_VERSIONS "${_tested_line}")
  configure_file("${SOURCE_DIR}/tools/release/macos/launcher.sh" "${_macos}/ForgedAlliance" @ONLY)
  file(CHMOD "${_macos}/ForgedAlliance" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE
       WORLD_READ WORLD_EXECUTE)

  file(COPY_FILE "${ICON}" "${_resources}/AppIcon.icns")
  file(COPY "${DATA_DIR}/licenses" DESTINATION "${_resources}") # cmake/ScfaLicences.cmake

  # The version the build shows players (Finder's Get Info shows it), and its numbers for CFBundleVersion.
  file(STRINGS "${BUILD_INFO}" _shown_line REGEX "^#define SCFA_BUILD_SHOWN ")
  file(STRINGS "${BUILD_INFO}" _numbers_line REGEX "^#define SCFA_BUILD_VERSION_NUMBERS ")
  string(REGEX REPLACE "^#define SCFA_BUILD_SHOWN \"(.*)\"$" "\\1" SCFA_APP_SHOWN "${_shown_line}")
  string(REGEX REPLACE "^#define SCFA_BUILD_VERSION_NUMBERS ([0-9]+),([0-9]+),([0-9]+),[0-9]+$" "\\1.\\2.\\3"
         SCFA_APP_NUMBERS "${_numbers_line}")
  if(NOT SCFA_APP_SHOWN OR NOT SCFA_APP_NUMBERS MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "${BUILD_INFO} has no SCFA_BUILD_SHOWN or SCFA_BUILD_VERSION_NUMBERS")
  endif()
  set(SCFA_APP_NAME "${_app_name}")
  set(SCFA_APP_IDENTIFIER io.github.draiget.scfa-re)
  set(SCFA_APP_PROGRAM ForgedAlliance)
  set(SCFA_APP_MIN_MACOS "${MIN_MACOS}")
  configure_file("${SOURCE_DIR}/tools/release/macos/Info.plist.in" "${_work}/Contents/Info.plist" @ONLY)

  # Everything in the app at once (--deep): the programs and libraries, then the app with its data. A Developer ID gets the hardened runtime and a timestamp, as
  # notarization asks; "-" signs for this Mac only.
  set(_sign codesign --force --deep --sign "${IDENTITY}")
  if(NOT IDENTITY STREQUAL "-")
    list(APPEND _sign --options runtime --timestamp)
  endif()
  execute_process(COMMAND ${_sign} "${_work}" RESULT_VARIABLE _rc)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "codesign could not sign the app with \"${IDENTITY}\"")
  endif()

  file(REMOVE_RECURSE "${APP}")
  file(RENAME "${_work}" "${APP}")
  message(STATUS "Built ${APP} (${SCFA_APP_SHOWN})")
  return()
endif()

# --- Configure mode -----------------------------------------------------------------------------------------------
set(SCFA_MACOS_APP_NAME "Forged Alliance (scfa-re)" CACHE STRING "The macOS app's name, without .app")
string(TOLOWER "${SCFA_MACOS_APP_NAME}" _scfa_macos_app_name) # most Mac disks take both cases for one name
if(_scfa_macos_app_name STREQUAL "scfa_client")
  message(FATAL_ERROR "SCFA_MACOS_APP_NAME: scfa_client.app is the client's own bundle in the build folder")
endif()
set(SCFA_MACOS_SIGN_IDENTITY "-" CACHE STRING
    "codesign identity for the macOS app: \"-\" signs it for this Mac only; a Developer ID signs it for others")
option(SCFA_MACOS_APP_SERVER "Put the server, which hosts a game On my PC, into the macOS app" ON)

set(_scfa_macos_app "${CMAKE_BINARY_DIR}/${SCFA_MACOS_APP_NAME}.app")
set(_scfa_macos_app_server "")
if(SCFA_MACOS_APP_SERVER)
  set(_scfa_macos_app_server "$<TARGET_FILE:server>")
endif()
add_custom_target(scfa_macos_app
  COMMAND "${CMAKE_COMMAND}"
    "-DAPP=${_scfa_macos_app}"
    "-DCLIENT=$<TARGET_FILE:scfa_client>"
    "-DDATA_DIR=${CMAKE_BINARY_DIR}" # the bundle of the client has only links to them
    "-DICON=${SCFA_CLIENT_ICON}"
    "-DSETUP=$<TARGET_FILE:scfa_re_setup>"
    "-DSERVER=${_scfa_macos_app_server}"
    "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
    "-DBUILD_INFO=${CMAKE_BINARY_DIR}/generated/commit/faf/BuildInfoGenerated.h"
    "-DMIN_MACOS=${CMAKE_OSX_DEPLOYMENT_TARGET}"
    "-DIDENTITY=${SCFA_MACOS_SIGN_IDENTITY}"
    -P "${CMAKE_CURRENT_LIST_FILE}"
  COMMENT "Making ${SCFA_MACOS_APP_NAME}.app"
  VERBATIM)
add_dependencies(scfa_macos_app scfa_client scfa_re_setup)
if(SCFA_MACOS_APP_SERVER)
  add_dependencies(scfa_macos_app server)
endif()
set_target_properties(scfa_macos_app PROPERTIES FOLDER "Package")
