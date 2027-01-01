# The net channel (plan §7.1, D1; WP10.2, WP10.3, WP10.6, WP10.8): datagram header and acks,
# the reliable stream, AEAD, keepalive and statistics. No engine dependency and no I/O, so
# every build has it: the dedicated server on Linux, and the client for links between our
# engines (issue #240). Tests: tests/remote/net (scfa_netchannel_tests).

add_library(scfa_netchannel STATIC
  CarryTunnel.cpp
  Datagram.cpp
  DatagramCipher.cpp
  GameLinks.cpp
  Handshake.cpp
  MeetingFiles.cpp
  RoomSignals.cpp
  NetChannel.cpp
  ReliableStream.cpp
  StreamCompression.cpp
  Stun.cpp
  StyleProof.cpp
  TcpSocket.cpp
  UdpSocket.cpp
)
scfa_ours(scfa_netchannel)
target_include_directories(scfa_netchannel PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_compile_features(scfa_netchannel PUBLIC cxx_std_20)
# zstd: the server's player channels compress what they send (StreamCompression.h, plan WP10.13).
target_link_libraries(scfa_netchannel PRIVATE scfa_monocypher scfa_zstd scfa_codegen)
if(SCFA_PLATFORM_WINDOWS)
  target_compile_options(scfa_netchannel PRIVATE /EHsc)
  target_link_libraries(scfa_netchannel PRIVATE ws2_32 bcrypt)
endif()
