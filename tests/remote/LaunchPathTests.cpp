// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Plan WP12.2 (the FAF client's launch path): a game a launcher started with /gpgnet joins a game server from one
// connection string, given as launcher link's `JoinServer address token uid` or as /connectserver /servertoken
// /serveruid. Both are checked by MakeServerConnectRequest; a game on a game server ignores the launcher's peer lobby
// and link commands (IsPeerLinkCommand); a server-mode build says so in its peer announcement
// (EPeerFeature::ServerSession).

#include <bit>
#include <cstring>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "moho/net/PeerFeatures.h"
#include "remote/client/ServerConnect.h"
#include "remote/client/ServerViewClient.h"
#include "remote/net/GameLinks.h"
#include "platform/NanSign.h"
#include "remote/FocusAndCameras.h"

namespace
{
  using scfa::remote::IsPeerLinkCommand;
  using scfa::remote::MakeServerConnectRequest;
  using scfa::remote::SServerConnectRequest;

  TEST(
    LaunchPath,
    ConnectionStringIsTaken
  )
  {
    SServerConnectRequest request;
    const auto made = MakeServerConnectRequest("203.0.113.7:27050", "token-of-seat-one", 1001, request);
    ASSERT_TRUE(made) << made.error();
    EXPECT_EQ(request.endpoint, "203.0.113.7:27050");
    EXPECT_EQ(request.address, scfa::remote::net::MapIpv4((203u << 24) | (0u << 16) | (113u << 8) | 7u));
    EXPECT_EQ(request.port, 27050);
    EXPECT_EQ(request.token, "token-of-seat-one");
    EXPECT_EQ(request.uid, 1001);
  }

  /**
   * Issue #160: a game server on IPv6.
   */
  TEST(
    LaunchPath,
    Ipv6ConnectionStringIsTaken
  )
  {
    SServerConnectRequest request;
    const auto made = MakeServerConnectRequest("[2001:db8::7]:27050", "token-of-seat-one", 1001, request);
    ASSERT_TRUE(made) << made.error();
    EXPECT_EQ(request.endpoint, "[2001:db8::7]:27050");
    EXPECT_EQ(scfa::remote::net::AddressText(request.address), "2001:db8::7");
    EXPECT_EQ(request.port, 27050);
    SServerConnectRequest refused;
    EXPECT_FALSE(MakeServerConnectRequest("2001:db8::7:27050", "token", 1001, refused))
      << "an IPv6 address without brackets leaves the port unclear";
  }

  /**
   * A host name in the join line: taken as text, looked up when the session's channel opens.
   */
  TEST(
    LaunchPath,
    NamedConnectionStringIsTaken
  )
  {
    for (const char* const endpoint : {"games.example.org:27050", "server:27050", "game-1.lan:1"}) {
      SServerConnectRequest request;
      const auto made = MakeServerConnectRequest(endpoint, "token-of-seat-one", 1001, request);
      ASSERT_TRUE(made) << endpoint << ": " << made.error();
      EXPECT_EQ(request.endpoint, endpoint);
      EXPECT_EQ(request.address, scfa::remote::net::IpAddress{}) << "nothing looked up yet";
      EXPECT_EQ(request.port, std::string(endpoint).ends_with(":1") ? 1 : 27050);
    }
  }

  /**
   * The launcher's stepped start looks a host name up on a thread of its own: each frame's poll returns at once while
   * the lookup runs, and a name that doesn't exist fails the start with why; a later start may begin.
   */
  TEST(
    LaunchPath,
    SteppedStartLooksNamesUpOffTheGameThread
  )
  {
    SServerConnectRequest request;
    ASSERT_TRUE(MakeServerConnectRequest("no-such-host.invalid:27050", "token-of-seat-one", 1001, request));
    std::string error;
    ASSERT_TRUE(scfa::remote::BeginServerSession(request, error)) << error;
    std::string again;
    EXPECT_FALSE(scfa::remote::BeginServerSession(request, again)) << "one start at a time";

    const auto start = std::chrono::steady_clock::now();
    double longestPollMs = 0.0;
    auto result = scfa::remote::EServerSessionStart::NotRequested;
    while (result == scfa::remote::EServerSessionStart::NotRequested &&
           std::chrono::steady_clock::now() - start < std::chrono::seconds(20)) {
      const auto before = std::chrono::steady_clock::now();
      result = scfa::remote::PollServerSession(nullptr, error);
      longestPollMs = std::max(
        longestPollMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before).count()
      );
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_EQ(result, scfa::remote::EServerSessionStart::Failed);
    EXPECT_NE(error.find("Can't find the game server no-such-host.invalid:27050"), std::string::npos) << error;
    EXPECT_LT(longestPollMs, 50.0) << "a poll waited on the lookup";
    EXPECT_FALSE(scfa::remote::ServerSessionStarted());

    // Given up while looking up: the next start may begin at once.
    ASSERT_TRUE(scfa::remote::BeginServerSession(request, error)) << error;
    scfa::remote::EndServerSession(0);
    EXPECT_TRUE(scfa::remote::BeginServerSession(request, error)) << error;
    scfa::remote::EndServerSession(0);
  }

  /**
   * The server's GameInfo says whether the game has fog of war (the client's beats carry it into ren_FogOfWar); a
   * server from before that byte sends the shorter message, read as fog on.
   */
  TEST(
    LaunchPath,
    GameInfoCarriesFogOfWar
  )
  {
    std::vector<std::uint8_t> message(1u + 4u * 4u + 1u, 0u);
    message[0] = static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::GameInfo);
    message.back() = 0u; // a game set to FogOfWar "none"
    scfa::remote::client::SServerGameInfo info;
    ASSERT_TRUE(scfa::remote::client::ReadGameInfo(message, info));
    EXPECT_FALSE(info.fogOfWar);
    message.back() = 1u;
    ASSERT_TRUE(scfa::remote::client::ReadGameInfo(message, info));
    EXPECT_TRUE(info.fogOfWar);

    message.pop_back(); // an older server
    scfa::remote::client::SServerGameInfo older;
    older.fogOfWar = false;
    ASSERT_TRUE(scfa::remote::client::ReadGameInfo(message, older));
    EXPECT_TRUE(older.fogOfWar);

    message.push_back(0u);
    message.push_back(0u); // too long
    EXPECT_FALSE(scfa::remote::client::ReadGameInfo(message, info));
  }

  TEST(
    LaunchPath,
    BadAddressIsRefused
  )
  {
    for (const char* const endpoint :
         {"",
          "203.0.113.7",
          "203.0.113.7:0",
          "203.0.113.7:70000",
          "1.2.3:27050",
          " 203.0.113.4:27050",
          "server",
          "server:0",
          "-server:27050",
          ".server:27050",
          "ser ver:27050",
          "server_1:27050",
          "server:27050:1"}) {
      SServerConnectRequest request;
      const auto made = MakeServerConnectRequest(endpoint, "token", 1001, request);
      ASSERT_FALSE(made) << endpoint;
      EXPECT_NE(made.error().find("IPv4 address and port"), std::string::npos) << made.error();
      EXPECT_NE(made.error().find("[address]:port"), std::string::npos) << made.error();
      EXPECT_NE(made.error().find("name:port"), std::string::npos) << made.error();
      EXPECT_TRUE(request.token.empty()) << "a refused request keeps nothing";
    }
  }

  TEST(
    LaunchPath,
    BadTokenIsRefusedWithoutShowingIt
  )
  {
    const std::string tooLong(1025, 'a');
    for (const std::string& token :
         {std::string(), std::string("two words"), std::string("tab\there"), tooLong, std::string("caf\xC3\xA9")}) {
      SServerConnectRequest request;
      const auto made = MakeServerConnectRequest("192.0.2.1:27050", token, 1001, request);
      ASSERT_FALSE(made) << token;
      EXPECT_FALSE(made.error().empty());
      if (!token.empty()) {
        EXPECT_EQ(made.error().find(token), std::string::npos) << "the error must not repeat the token";
      }
    }
    SServerConnectRequest longest;
    const auto made = MakeServerConnectRequest("192.0.2.1:27050", std::string(1024, 'a'), 1001, longest);
    EXPECT_TRUE(made) << made.error();
  }

  TEST(
    LaunchPath,
    UidMustBePositive
  )
  {
    for (const std::int32_t uid : {0, -1, -1001}) {
      SServerConnectRequest request;
      const auto made = MakeServerConnectRequest("192.0.2.1:27050", "token", uid, request);
      ASSERT_FALSE(made) << uid;
      EXPECT_NE(made.error().find("above 0"), std::string::npos) << made.error();
    }
  }

  TEST(
    LaunchPath,
    PeerLobbyAndLinkCommandsAreIgnoredOnAServer
  )
  {
    for (const char* const command :
         {"CreateLobby",
          "HostGame",
          "JoinGame",
          "ConnectToPeer",
          "DisconnectFromPeer",
          "SendNatPacket",
          "EjectPlayer",
          "IceServers",
          "IceMsg",
          "NetlinkConfig",
          "NetlinkPeer"}) {
      EXPECT_TRUE(IsPeerLinkCommand(command)) << command;
    }
    for (const char* const command :
         {"JoinServer",
          "GameState",
          "Test",
          "Connected",
          "ConnectionShutdown",
          "Stats",
          "GameResult",
          "Chat",
          "createlobby",
          ""}) {
      EXPECT_FALSE(IsPeerLinkCommand(command)) << command;
    }
  }

  TEST(
    LaunchPath,
    ServerModeBuildAnnouncesServerSessions
  )
  {
    // Bits travel as positions and never change (docs/modding/PEER_FEATURES.md).
    EXPECT_EQ(moho::PeerFeatureBit(moho::EPeerFeature::ServerSession), std::uint64_t{1} << 5);
#if SCFA_SERVER_MODE
    EXPECT_NE(moho::PeerBuildMask() & moho::PeerFeatureBit(moho::EPeerFeature::ServerSession), 0u);
#else
    EXPECT_EQ(moho::PeerBuildMask() & moho::PeerFeatureBit(moho::EPeerFeature::ServerSession), 0u);
#endif
  }
  /**
   * The server's messages hold floats as a PC does (src/platform/NanSign.h).
   */
  TEST(
    LaunchPath,
    TheMapsSizeAndACameraComeAsAPcHoldsThem
  )
  {
    const auto bits = [](const float value) {
      return std::bit_cast<std::uint32_t>(value);
    };
    const std::uint32_t invalid = 0xFFC00000u; // what a PC's processor makes
    std::vector<std::uint8_t> message(1u + 4u * 4u + 1u, 0u);
    message[0] = static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::GameInfo);
    std::memcpy(message.data() + 1u, &invalid, sizeof(invalid));
    scfa::remote::client::SServerGameInfo info;
    ASSERT_TRUE(scfa::remote::client::ReadGameInfo(message, info));
    EXPECT_EQ(bits(info.mapSizeX), bits(platform::NanFromPc(std::bit_cast<float>(invalid))));

    scfa::remote::SCameraReport camera;
    camera.viewProjection[3] = platform::kPositiveNaN;
    camera.lodScale = platform::NanFromPc(std::bit_cast<float>(invalid));
    const std::vector<std::uint8_t> sent = scfa::remote::EncodeCameras({&camera, 1u});
    std::uint32_t onPc[17];
    ASSERT_EQ(sent.size(), 2u + sizeof(onPc));
    std::memcpy(onPc, sent.data() + 2u, sizeof(onPc));
    EXPECT_EQ(onPc[3], 0x7FC00000u);
    EXPECT_EQ(onPc[16], invalid);
    std::vector<scfa::remote::SCameraReport> back;
    ASSERT_TRUE(scfa::remote::DecodeCameras(sent, back));
    EXPECT_EQ(bits(back.at(0).viewProjection[3]), bits(camera.viewProjection[3]));
    EXPECT_EQ(bits(back.at(0).lodScale), bits(camera.lodScale));
  }

} // namespace
