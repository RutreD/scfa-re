# scfa-re-setup and what it shares with the game (tools/setup, src/update; issue #648): its install, update and
# uninstall with their undo, the signed release.json, the FAF sign-in it hands to the game and FAF's game files, against
# a stand-in server on 127.0.0.1, and the release key. Ported from the Go installer's tests. Also the Android app's
# import of Forged Alliance's files from an archive (src/update/FaArchive.cpp, compiled in here: only the Android build
# has it in a library), FAF's client starting the engine (FafClient.cpp, FafWrap.cpp), and the download of the game's
# files from Steam (src/steampipe, issue #1355). Added from tests/CMakeLists.txt (Windows) and cmake/ScfaPosix.cmake
# (Linux and macOS).

add_executable(scfa_setup_tests EXCLUDE_FROM_ALL
  "${CMAKE_CURRENT_LIST_DIR}/FaArchiveTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/FafClientTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/FafWrapTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/HttpKeepTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/HttpRedirectTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/SetupDesktopEntryTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/SetupGameFilesTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/SetupInstallTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/SetupSteamTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/SteamPipeTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/UpdateLibraryTests.cpp"
  "${PROJECT_SOURCE_DIR}/src/update/FaArchive.cpp")
target_link_libraries(scfa_setup_tests PRIVATE scfa_setup_core scfa_steampipe scfa_mbedtls scfa_zlib scfa_zstd
  gtest_main)
# The release key's PEM file and the Linux package's script are read from the source tree.
set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/UpdateLibraryTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/SetupDesktopEntryTests.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
  "SCFA_SOURCE_DIR=\"${PROJECT_SOURCE_DIR}\"")
if(SCFA_PLATFORM_WINDOWS)
  target_compile_options(scfa_setup_tests PRIVATE /EHsc)
  target_compile_definitions(scfa_setup_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
  add_dependencies(scfa_setup_tests scfa_faf_wrap)
  set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/FafWrapTests.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
    "SCFA_FAF_WRAP=\"$<TARGET_FILE:scfa_faf_wrap>\"")
endif()
set_target_properties(scfa_setup_tests PROPERTIES FOLDER "Tests/Setup")
add_test(NAME setup COMMAND scfa_setup_tests)
set_tests_properties(setup PROPERTIES LABELS "Setup")
