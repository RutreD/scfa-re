# scfa_steampipe: Forged Alliance's files from Steam's content servers, with the player's own Steam account (issue
# #1355), for scfa-re-setup (tools/setup) and the Android app's setup page: the sign-in by QR code or password, the
# connection to Steam, the file lists and the download. Built on scfa_online (HTTP and WebSocket, JSON, zip). Added in
# our engine implementation.

if(NOT TARGET scfa_lzma)
  add_subdirectory("${PROJECT_SOURCE_DIR}/cmake/deps/xz" "${CMAKE_BINARY_DIR}/deps/xz" EXCLUDE_FROM_ALL)
endif()

add_library(scfa_steampipe STATIC
  Content.cpp
  Game.cpp
  Session.cpp
  SignIn.cpp
  Wire.cpp)
scfa_ours(scfa_steampipe)
target_include_directories(scfa_steampipe PUBLIC "${PROJECT_SOURCE_DIR}/src")
# Mbed TLS: AES, SHA-1 and the password's RSA; zlib, liblzma and zstd: what the parts of a file are packed with.
target_link_libraries(scfa_steampipe PUBLIC scfa_online
  PRIVATE scfa_mbedtls scfa_zlib scfa_zstd scfa_lzma scfa_codegen)
set_target_properties(scfa_steampipe PROPERTIES FOLDER "net")

# scfa-steam-probe: a download from the live Steam, of a free app without an account or of a game with one.
add_executable(scfa_steam_probe EXCLUDE_FROM_ALL probe/SteamProbe.cpp)
scfa_ours(scfa_steam_probe)
target_link_libraries(scfa_steam_probe PRIVATE scfa_steampipe scfa_codegen)
set_target_properties(scfa_steam_probe PROPERTIES OUTPUT_NAME "scfa-steam-probe" FOLDER "net")
