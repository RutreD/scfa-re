// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The network layer's small parts without a socket: moho/net/Common.h (the ping statistics, the names of player
// states and protocols, dotted addresses), the peer features announcement and rejoin bookkeeping
// (moho/net/PeerFeatures.h, issue #285), the seat key that proves a rejoining player (moho/net/RejoinKey.h,
// issue #275) and a player who leaves the game (CClientManagerImpl::Disconnect).

#include "moho/net/CClientManagerImpl.h"
#include "moho/net/CMessage.h"
#include "moho/net/CMessageStream.h"
#include "moho/net/CNetClient.h"
#include "moho/net/Common.h"
#include "moho/net/EClientMsg.h"
#include "moho/net/ECmdStreamOp.h"
#include "moho/net/IClientMgrUIInterface.h"
#include "moho/net/INetConnection.h"
#include "moho/net/MatchLobbyMsg.h"
#include "moho/net/NetConVars.h"
#include "moho/net/PeerFeatures.h"
#include "moho/net/RejoinKey.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/FafGameVersion.h"
#include "scfa/core/streams/PipeStream.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{
  std::string Str(
    const fa::string& value
  )
  {
    return value.c_str();
  }

  std::string StateName(
    const moho::ENetworkPlayerState state
  )
  {
    fa::string out;
    moho::ENetworkPlayerStateToStr(state, out);
    return out.c_str();
  }

  class QuietUi final : public moho::IClientMgrUIInterface
  {};

  /**
   * Keeps what a launcher is told about coming back.
   */
  class OfferUi final : public moho::IClientMgrUIInterface
  {
  public:
    std::vector<std::string> offers;
    bool optionsKnown = true;

    bool NoteRejoinOffer(
      const fa::string& localSource,
      const fa::string& seats
    ) override
    {
      if (optionsKnown) {
        offers.push_back(Str(localSource) + ": " + Str(seats));
      }
      return optionsKnown;
    }
  };

  /**
   * A link that counts what is sent over it.
   */
  class CountingLink final : public moho::INetConnection
  {
  public:
    int writes = 0;
    int destroyRequests = 0;

    u_long GetAddr() override
    {
      return 0x7F000001u;
    }
    u_short GetPort() override
    {
      return 7000;
    }
    float GetPing() override
    {
      return 0.0f;
    }
    float GetTime() override
    {
      return 0.0f;
    }
    void Write(
      moho::NetDataSpan* const
    ) override
    {
      ++writes;
    }
    void Close() override {}
    fa::string ToString() override
    {
      return "counting";
    }
    void ScheduleDestroy() override
    {
      ++destroyRequests;
    }
  };
} // namespace

// The ping ring: 25 slots with one kept free, so it holds the newest 24 samples;
// Append returns 1 on the write that wraps the ring. Median and jitter sort the
// held samples and take the element at count / 2; jitter first takes each sample's
// distance from the center.
TEST(
  NetCore,
  PingRingKeepsTheNewest24AndTakesTheMiddleElement
)
{
  moho::NetSpeeds speeds;
  int wraps = 0;
  for (int sample = 1; sample <= 30; ++sample) {
    const int wrapped = speeds.Append(static_cast<float>(sample));
    wraps += wrapped;
    if (sample == 25) {
      EXPECT_EQ(wrapped, 1) << "the 25th write is at the last slot";
    }
  }
  EXPECT_EQ(wraps, 1);
  // Held: 7..30, 24 samples; the element at 12 of them sorted is 19.
  EXPECT_EQ(speeds.Median(), 19.0f);
  // Distances from 19: 0, 1, 1, 2, 2, ... 11, 11, 12; the element at 12 is 6.
  EXPECT_EQ(speeds.Jitter(19.0f), 6.0f);

  moho::NetSpeeds even;
  for (const float sample : {40.0f, 10.0f, 30.0f, 20.0f}) {
    (void)even.Append(sample);
  }
  EXPECT_EQ(even.Median(), 30.0f);      // sorted 10 20 30 40, element 2: the upper middle
  EXPECT_EQ(even.Jitter(25.0f), 15.0f); // 15 5 5 15 sorted 5 5 15 15, element 2
}

/**
 * The player state names; a value past them prints as a number.
 */
TEST(
  NetCore,
  PlayerStateNames
)
{
  using moho::ENetworkPlayerState;
  EXPECT_EQ(StateName(ENetworkPlayerState::kUnknown), "Unknown");
  EXPECT_EQ(StateName(ENetworkPlayerState::kConnecting), "Connecting");
  EXPECT_EQ(StateName(ENetworkPlayerState::kConnected), "Connected");
  EXPECT_EQ(StateName(ENetworkPlayerState::kPending), "Pending");
  EXPECT_EQ(StateName(ENetworkPlayerState::kWaitingJoin), "WaitingJoin");
  EXPECT_EQ(StateName(ENetworkPlayerState::kEstablished), "Established");
  EXPECT_EQ(StateName(ENetworkPlayerState::kDisconnected), "Disconnected");
  EXPECT_EQ(StateName(static_cast<ENetworkPlayerState>(9)), "9");
}

/**
 * Protocol names both ways: case-insensitive on the way in, domain_error for
 * anything else.
 */
TEST(
  NetCore,
  ProtocolNamesRoundTrip
)
{
  using moho::ENetProtocolType;
  for (const ENetProtocolType protocol : {ENetProtocolType::kNone, ENetProtocolType::kTcp, ENetProtocolType::kUdp}) {
    EXPECT_EQ(moho::NET_ProtocolFromString(moho::NET_GetProtocolName(protocol).c_str()), protocol);
  }
  EXPECT_EQ(Str(moho::NET_GetProtocolName(ENetProtocolType::kUdp)), "UDP");
  EXPECT_EQ(moho::NET_ProtocolFromString("udp"), ENetProtocolType::kUdp);
  EXPECT_EQ(moho::NET_ProtocolFromString("Tcp"), ENetProtocolType::kTcp);
  EXPECT_THROW((void)moho::NET_ProtocolFromString("SCTP"), std::domain_error);
  EXPECT_THROW((void)moho::NET_GetProtocolName(static_cast<ENetProtocolType>(7)), std::domain_error);
}

/**
 * Dotted addresses.
 */
TEST(
  NetCore,
  DottedAddressesRoundTrip
)
{
  EXPECT_EQ(Str(moho::NET_GetDottedOctetFromUInt32(0xC0000201u)), "192.0.2.1");
  EXPECT_EQ(Str(moho::NET_GetDottedOctetFromUInt32(0u)), "0.0.0.0");
  EXPECT_EQ(moho::NET_GetUInt32FromDottedOcted(fa::string("192.0.2.1")), 0xC0000201u);
  EXPECT_EQ(moho::NET_GetUInt32FromDottedOcted(fa::string("198.51.100.255")), 0xC63364FFu);
  for (const std::uint32_t address : {0x7F000001u, 0xFFFFFFFFu, 0x01020304u}) {
    EXPECT_EQ(moho::NET_GetUInt32FromDottedOcted(moho::NET_GetDottedOctetFromUInt32(address)), address);
  }
}

/**
 * The peer features announcement: kind 0, a format byte, the mask, then this build's name; anything shorter or of
 * another kind is not one.
 */
TEST(
  NetCore,
  PeerAnnouncementRoundTrips
)
{
  const std::uint64_t mask = moho::PeerFeatureBit(moho::EPeerFeature::OrderStreamCheck) |
    moho::PeerFeatureBit(moho::EPeerFeature::Rejoin) | (std::uint64_t{1} << 63);
  moho::CMessage message(moho::EClientMsg::CLIMSG_PeerFeatures);
  {
    moho::CMessageStream stream(message);
    moho::WritePeerAnnouncement(stream, mask);
  }
  const char* const payload = &message.mBuff[3];
  const auto size = static_cast<std::size_t>(message.GetMessageSize());
  ASSERT_GE(size, 10u);

  moho::SPeerAnnouncement read;
  ASSERT_TRUE(moho::ReadPeerAnnouncement(payload, size, read));
  EXPECT_EQ(read.mask, mask);
  EXPECT_EQ(read.build.size(), size - 12u); // the name, its NUL and the word size follow the 10 fixed bytes
  EXPECT_EQ(read.bits, sizeof(void*) * 8u);

  EXPECT_FALSE(moho::ReadPeerAnnouncement(payload, 9u, read));
  std::string other(payload, size);
  other[0] = static_cast<char>(moho::EPeerMessageKind::RejoinKey);
  EXPECT_FALSE(moho::ReadPeerAnnouncement(other.data(), other.size(), read));
  // An older build doesn't say its word size.
  ASSERT_TRUE(moho::ReadPeerAnnouncement(payload, size - 1u, read));
  EXPECT_EQ(read.build.size(), size - 12u);
  EXPECT_EQ(read.bits, 0u);
  // A name without its NUL stops at the payload's end.
  ASSERT_TRUE(moho::ReadPeerAnnouncement(payload, size - 2u, read));
  EXPECT_EQ(read.build.size(), size - 12u);
}

/**
 * The names the lobby script reads in CLobby.GetPeers' `features`: one per known bit, none for a bit this build
 * doesn't know (a later build's).
 */
TEST(
  NetCore,
  PeerFeatureNamesForTheLobbyScript
)
{
  using moho::EPeerFeature;
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::LobbyConnectionTest), "LobbyConnectionTest");
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::SessionSave), "SessionSave");
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::InstantAssist), "InstantAssist");
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::BuildFromReach), "BuildFromReach");
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::NativeLinks), "NativeLinks");
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::SimFixRecord), "SimFixRecord");
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::QueueOverReclaim), "QueueOverReclaim");
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::Takeover), "Takeover");
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::CarriedPlayers), "CarriedPlayers");
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::QueueOverDying), "QueueOverDying");
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::ResourceBonus), "ResourceBonus");
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::LanFiles), "LanFiles");
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::UnitRuleFixes), "UnitRuleFixes");
  // Every build announces the player handicap, so a lobby can tell whose games can play with the option on.
  EXPECT_NE(moho::PeerBuildMask() & moho::PeerFeatureBit(EPeerFeature::ResourceBonus), 0u);
  // Every build announces instant assist, so a lobby can tell whose games can play with the option on.
  EXPECT_NE(moho::PeerBuildMask() & moho::PeerFeatureBit(EPeerFeature::InstantAssist), 0u);
  // And that it records a game's sim fixes: a lobby game records them only when every player's build announces it.
  EXPECT_NE(moho::PeerBuildMask() & moho::PeerFeatureBit(EPeerFeature::SimFixRecord), 0u);
  // And Queue Over Reclaim: its placement works only in a game whose every player's build announces it.
  EXPECT_NE(moho::PeerBuildMask() & moho::PeerFeatureBit(EPeerFeature::QueueOverReclaim), 0u);
  // And Queue Over Dying Structures, on a bit of its own: builds that announce only the one above don't have it.
  EXPECT_NE(moho::PeerBuildMask() & moho::PeerFeatureBit(EPeerFeature::QueueOverDying), 0u);
  EXPECT_EQ(moho::PeerFeatureBit(EPeerFeature::QueueOverDying), std::uint64_t{1} << 15);
  EXPECT_EQ(moho::PeerFeatureBit(EPeerFeature::BuildFromReach), std::uint64_t{1} << 17);
  EXPECT_NE(moho::PeerBuildMask() & moho::PeerFeatureBit(EPeerFeature::BuildFromReach), 0u);
  // And the unit rule fixes, on a bit of their own: builds that announce only SimFixRecord don't have them.
  EXPECT_EQ(moho::PeerFeatureBit(EPeerFeature::UnitRuleFixes), std::uint64_t{1} << 19);
  EXPECT_NE(moho::PeerBuildMask() & moho::PeerFeatureBit(EPeerFeature::UnitRuleFixes), 0u);
  // A player on such a build keeps them out of the game's record; one on this build doesn't.
  EXPECT_EQ(moho::SimFixesPeerLacks(moho::PeerBuildMask()), 0u);
  EXPECT_NE(moho::SimFixesPeerLacks(moho::PeerFeatureBit(EPeerFeature::SimFixRecord)), 0u);
  // A build with the unit rule fixes but not the order checks keeps only the checks out.
  EXPECT_EQ(
    moho::SimFixesPeerLacks(moho::PeerBuildMask() & ~moho::PeerFeatureBit(EPeerFeature::OrderChecks)),
    std::uint32_t{1} << std::to_underlying(moho::EScfaSimFix::OrderChecks)
  );
  // The host's weather and time of day, which older builds don't draw: no sim fix, so nothing is left out for it.
  EXPECT_EQ(moho::PeerFeatureBit(EPeerFeature::LobbyWeather), std::uint64_t{1} << 22);
  EXPECT_NE(moho::PeerBuildMask() & moho::PeerFeatureBit(EPeerFeature::LobbyWeather), 0u);
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::LobbyWeather), "LobbyWeather");
  EXPECT_EQ(moho::SimFixesPeerLacks(moho::PeerBuildMask() & ~moho::PeerFeatureBit(EPeerFeature::LobbyWeather)), 0u);
  // The same for the balance fixes a host may switch on.
  EXPECT_STREQ(moho::PeerFeatureName(EPeerFeature::BalanceFixes), "BalanceFixes");
  EXPECT_EQ(
    moho::SimFixesPeerLacks(moho::PeerBuildMask() & ~moho::PeerFeatureBit(EPeerFeature::BalanceFixes)),
    std::uint32_t{1} << std::to_underlying(moho::EScfaSimFix::BalanceFixes)
  );
  std::set<std::string> names;
  for (unsigned bit = 0; bit <= static_cast<unsigned>(EPeerFeature::QueueOverDying); ++bit) {
    const char* const name = moho::PeerFeatureName(static_cast<EPeerFeature>(bit));
    ASSERT_NE(name, nullptr) << bit;
    EXPECT_TRUE(names.insert(name).second) << name;
  }
  EXPECT_EQ(moho::PeerFeatureName(static_cast<EPeerFeature>(63)), nullptr);
}

/**
 * A feature for a player's own client (Queue Over Reclaim) asks EveryPlayerSupports: a game alone has it, a player who
 * never announced (FAF's own exe) takes it away, and a server game's manager, which has no lockstep clients and so
 * leaves EveryoneSupports no one to ask, never has it.
 */
TEST(
  NetCore,
  EveryPlayerSupportsNeedsALockstepGame
)
{
  using moho::EPeerFeature;
  constexpr EPeerFeature feature = EPeerFeature::QueueOverReclaim;

  std::unique_ptr<moho::CClientManagerImpl> alone(moho::CLIENT_CreateClientManager(1, nullptr, 0, true));
  alone->CreateLocalClient("local", 0, 1, 0);
  EXPECT_TRUE(alone->mPeerFeatures->EveryPlayerSupports(*alone, feature));

  std::unique_ptr<moho::CClientManagerImpl> mixed(moho::CLIENT_CreateClientManager(2, nullptr, 0, true));
  mixed->CreateLocalClient("local", 0, 1, 0);
  mixed->CreateNullClient("retail", 1, 2, 1);
  EXPECT_FALSE(mixed->mPeerFeatures->EveryPlayerSupports(*mixed, feature));

  std::unique_ptr<moho::CClientManagerImpl> server(moho::CLIENT_CreateClientManager(0, nullptr, 0, false));
  EXPECT_TRUE(server->mPeerFeatures->EveryoneSupports(*server, feature));
  EXPECT_FALSE(server->mPeerFeatures->EveryPlayerSupports(*server, feature));
}

namespace
{
  /**
   * A game that lets players come back, as the launcher starts one. The switch is off by default.
   */
  class RejoinOn
  {
  public:
    RejoinOn() = default;
    ~RejoinOn()
    {
      moho::net_RejoinAccept = before_;
    }
    RejoinOn(const RejoinOn&) = delete;
    RejoinOn& operator=(const RejoinOn&) = delete;

  private:
    std::int32_t before_ = std::exchange(moho::net_RejoinAccept, 1);
  };
} // namespace

// Added for the way back after a crash (issue #275): the launcher only knows who still plays from the game, as FAF's
// server doesn't tell it who left a running match. A returning game that asks one who has left waits for nothing.
TEST(
  NetCore,
  TheLauncherHearsWhoStillPlaysWheneverSomeoneLeaves
)
{
  if (!moho::CFG_GetArgOption("/rejoinoffer", 0, nullptr)) {
    GTEST_SKIP() << "run with /rejoinoffer, as ctest does";
  }
  const RejoinOn rejoin;
  CountingLink links[2];
  OfferUi ui;
  const std::unique_ptr<moho::CClientManagerImpl> manager(moho::CLIENT_CreateClientManager(3, nullptr, 0, true));
  manager->mInterface = &ui;
  manager->CreateNetClient("first", 0, 101, 0, &links[0]);
  manager->CreateLocalClient("local", 1, 102, 1);
  manager->CreateNetClient("last", 2, 103, 2, &links[1]);
  const auto announce = [&manager](const int client) {
    moho::CMessage message(moho::EClientMsg::CLIMSG_PeerFeatures);
    moho::CMessageStream stream(message);
    moho::WritePeerAnnouncement(stream, moho::PeerFeatureBit(moho::EPeerFeature::Rejoin));
    manager->mPeerFeatures->Receive(*manager, static_cast<moho::CNetClient&>(*manager->mClients[client]), message);
  };

  announce(0);
  EXPECT_TRUE(ui.offers.empty()); // the last player's engine may not take anyone back
  ui.optionsKnown = false;        // this player still loads the map
  announce(2);
  EXPECT_TRUE(ui.offers.empty());
  ui.optionsKnown = true;
  manager->mPeerFeatures->NotePlayersLeft(*manager); // every beat
  EXPECT_EQ(ui.offers, (std::vector<std::string>{"1: 101=0,102=1,103=2"}));
  manager->mPeerFeatures->OfferRejoinToLauncher(*manager);
  EXPECT_EQ(ui.offers.size(), 1u); // nothing new

  // The last player is on the way back while the first leaves: that one hears it too, once.
  manager->mPeerFeatures->NotePlayersLeft(*manager);
  moho::CMessage status(moho::EClientMsg::CLIMSG_PeerFeatures);
  moho::CMessageStream statusStream(status);
  statusStream.Write(std::to_underlying(moho::EPeerMessageKind::RejoinProgress));
  statusStream.Write(std::to_underlying(moho::ERejoinStage::Transfer));
  statusStream.Write(0.5f);
  manager->mPeerFeatures->Receive(*manager, static_cast<moho::CNetClient&>(*manager->mClients[2]), status);
  const int before = links[1].writes;
  manager->mClients[0]->mEjectPending = true;
  manager->mPeerFeatures->NotePlayersLeft(*manager);
  EXPECT_EQ(links[1].writes, before + 1);
  manager->mPeerFeatures->NotePlayersLeft(*manager);
  EXPECT_EQ(links[1].writes, before + 1);
  ASSERT_EQ(ui.offers.size(), 2u);
  EXPECT_EQ(ui.offers.back(), "1: 102=1,103=2");
  manager->mClients[0]->mEjected = true;
  manager->mPeerFeatures->OfferRejoinToLauncher(*manager);
  EXPECT_EQ(ui.offers.size(), 2u); // the same player, now out for good

  manager->mClients[2]->mEjected = true;
  manager->mPeerFeatures->OfferRejoinToLauncher(*manager);
  EXPECT_EQ(ui.offers.size(), 2u); // nobody is left to come back to
}

/**
 * A lost link keeps the player's seat for a return; a player who quits is out. Both also when the message waited for a
 * returning client to catch up, which asks the same question afterwards. A try to come back that fails closes its link
 * as a player who quits does, and must not cost the seat.
 */
TEST(
  NetCore,
  OnlyALostLinkKeepsTheSeat
)
{
  const RejoinOn rejoin;
  CountingLink link;
  OfferUi ui;
  const std::unique_ptr<moho::CClientManagerImpl> manager(moho::CLIENT_CreateClientManager(2, nullptr, 0, true));
  manager->mInterface = &ui;
  manager->CreateLocalClient("local", 0, 101, 0);
  manager->CreateNetClient("remote", 1, 102, 1, &link);
  auto& remote = static_cast<moho::CNetClient&>(*manager->mClients[1]);
  moho::CMessage lost(moho::EMatchLobbyMsg::LOBMSG_ConnLostErrored);
  moho::CMessage goodbye(moho::EMatchLobbyMsg::LOBMSG_ConnLostEof);

  EXPECT_FALSE(remote.HoldsSeat(lost)); // that player's engine couldn't come back

  moho::CMessage message(moho::EClientMsg::CLIMSG_PeerFeatures);
  moho::CMessageStream stream(message);
  moho::WritePeerAnnouncement(stream, moho::PeerFeatureBit(moho::EPeerFeature::Rejoin));
  manager->mPeerFeatures->Receive(*manager, remote, message);
  EXPECT_TRUE(remote.HoldsSeat(lost));
  EXPECT_FALSE(remote.mEjectPending);
  EXPECT_FALSE(remote.HoldsSeat(goodbye));

  const auto progress = [&](const moho::ERejoinStage stage) {
    moho::CMessage status(moho::EClientMsg::CLIMSG_PeerFeatures);
    moho::CMessageStream statusStream(status);
    statusStream.Write(std::to_underlying(moho::EPeerMessageKind::RejoinProgress));
    statusStream.Write(std::to_underlying(stage));
    statusStream.Write(0.5f);
    manager->mPeerFeatures->Receive(*manager, remote, status);
  };
  manager->mPeerFeatures->NoteRejoinStarted(1);
  EXPECT_TRUE(remote.HoldsSeat(goodbye));
  EXPECT_FALSE(remote.HoldsSeat(goodbye)); // that try is over
  for (const auto stage : {moho::ERejoinStage::Transfer, moho::ERejoinStage::Loading, moho::ERejoinStage::CatchingUp}) {
    progress(stage);
    EXPECT_TRUE(remote.HoldsSeat(goodbye));
  }
  progress(moho::ERejoinStage::CatchingUp);
  progress(moho::ERejoinStage::Back);
  EXPECT_FALSE(remote.HoldsSeat(goodbye)); // plays again, and quits
}

/**
 * A save only loads in the build that wrote it. Where nobody else plays a player's build, that seat isn't kept and that
 * player's launcher hears of no way back; the others' seats are kept as ever.
 */
TEST(
  NetCore,
  ASeatIsKeptOnlyForAPlayerWhoseBuildSomeoneElsePlays
)
{
  const RejoinOn rejoin;
  CountingLink links[2];
  OfferUi ui;
  const std::unique_ptr<moho::CClientManagerImpl> manager(moho::CLIENT_CreateClientManager(3, nullptr, 0, true));
  manager->mInterface = &ui;
  manager->CreateLocalClient("local", 0, 101, 0);
  manager->CreateNetClient("same", 1, 102, 1, &links[0]);
  manager->CreateNetClient("other", 2, 103, 2, &links[1]);
  const auto announce = [&manager](const int client, const bool sameBits) {
    moho::CMessage message(moho::EClientMsg::CLIMSG_PeerFeatures);
    moho::CMessageStream stream(message);
    moho::WritePeerAnnouncement(stream, moho::PeerFeatureBit(moho::EPeerFeature::Rejoin));
    if (!sameBits) {
      message.mBuff[message.mBuff.Size() - 1u] = 16;
    }
    manager->mPeerFeatures->Receive(*manager, static_cast<moho::CNetClient&>(*manager->mClients[client]), message);
  };
  announce(1, true);
  announce(2, false);

  moho::CMessage lost(moho::EMatchLobbyMsg::LOBMSG_ConnLostErrored);
  EXPECT_TRUE(static_cast<moho::CNetClient&>(*manager->mClients[1]).HoldsSeat(lost));
  EXPECT_FALSE(static_cast<moho::CNetClient&>(*manager->mClients[2]).HoldsSeat(lost));
  EXPECT_TRUE(manager->mPeerFeatures->CanComeBack(*manager, 0));
  manager->mClients[1]->mEjected = true;
  EXPECT_FALSE(manager->mPeerFeatures->CanComeBack(*manager, 0)); // the one who plays this build has left
  // The launcher was told of the way back while that player was there, and now hears that there is none.
  if (moho::CFG_GetArgOption("/rejoinoffer", 0, nullptr)) {
    EXPECT_EQ(ui.offers, (std::vector<std::string>{"0: 101=0,102=1,103=2"}));
    manager->mPeerFeatures->OfferRejoinToLauncher(*manager);
    EXPECT_EQ(ui.offers.back(), "0: 101=0");
    manager->mPeerFeatures->OfferRejoinToLauncher(*manager);
    EXPECT_EQ(ui.offers.size(), 2u);
  }
  const std::int32_t keyframes = std::exchange(moho::net_RejoinKeyframes, 0);
  EXPECT_TRUE(
    manager->mPeerFeatures->CanComeBack(*manager, 0)
  ); // without saves the game is played again from the start
  moho::net_RejoinKeyframes = keyframes;
}

/**
 * A player who leaves closes every link. The others then send no more beats, and the player's own game still has to
 * reach the end that leaving asks for: the score screen waits for it. A paused game goes on first, as a paused sim runs
 * no tick and so sends no score.
 */
TEST(
  NetCore,
  LeavingEndsThePlayersOwnGame
)
{
  CountingLink links[2];
  const std::unique_ptr<moho::CClientManagerImpl> manager(moho::CLIENT_CreateClientManager(3, nullptr, 0, true));
  manager->CreateNetClient("first", 0, 1, 0, &links[0]);
  manager->CreateLocalClient("leaver", 1, 2, 1);
  manager->CreateNetClient("last", 2, 3, 2, &links[1]);
  const auto advance = [&manager](const std::size_t from) {
    moho::CMessage message(moho::ECmdStreamOp::CMDST_Advance);
    moho::CMessageStream stream(message, moho::CMessageStream::Access::kReadWrite);
    stream.Write(std::int32_t{1});
    manager->mClients[from]->moho::CClientBase::Process(message);
  };

  constexpr int kPlayed = 3;
  for (int beat = 0; beat < kPlayed; ++beat) {
    for (std::size_t client = 0; client < manager->mClients.size(); ++client) {
      advance(client);
    }
  }
  const int sent = links[0].writes + links[1].writes;
  manager->Disconnect();
  EXPECT_EQ(links[0].destroyRequests, 1);
  EXPECT_EQ(links[1].destroyRequests, 1);
  EXPECT_EQ(links[0].writes + links[1].writes, sent); // nobody is told to put anyone out of the game

  advance(1); // the leaver's own beat, which nobody else answers
  manager->DoBeat();
  int available = 0;
  manager->GetAvailableBeat(available);
  ASSERT_EQ(available, kPlayed + 1);

  moho::CommandSourceId lastEmitted = 0u;
  scfa::PipeStream merged;
  for (moho::CClientBase* const client : manager->mClients) {
    client->UpdateState(kPlayed + 1, &lastEmitted, &merged);
  }
  merged.VirtFlush();
  (void)merged.Close(scfa::Stream::ModeSend); // the reads below stop at the end instead of waiting for more
  std::string end;
  moho::CMessage message{};
  while (message.ReadMessage(&merged)) {
    const auto type = message.GetType().raw();
    if (type == std::to_underlying(moho::ECmdStreamOp::CMDST_Resume)) {
      end += "resume ";
    } else if (type == std::to_underlying(moho::ECmdStreamOp::CMDST_EndGame)) {
      end += "end ";
    }
    message.Clear();
  }
  EXPECT_EQ(end, "resume end ");
}

TEST(
  NetCore,
  RejoinStageNames
)
{
  using moho::ERejoinStage;
  EXPECT_STREQ(moho::RejoinStageName(ERejoinStage::None), "");
  EXPECT_STREQ(moho::RejoinStageName(ERejoinStage::Lost), "lost");
  EXPECT_STREQ(moho::RejoinStageName(ERejoinStage::Transfer), "transfer");
  EXPECT_STREQ(moho::RejoinStageName(ERejoinStage::Loading), "loading");
  EXPECT_STREQ(moho::RejoinStageName(ERejoinStage::CatchingUp), "catchingUp");
  EXPECT_STREQ(moho::RejoinStageName(ERejoinStage::Back), "back");
}

/**
 * How long a match has waited for a player: every absence that ended with a rejoin counts, the next one goes on from
 * there, and a pause of the link that ended by itself doesn't.
 */
TEST(
  NetCore,
  AbsencesOfAPlayerAddUp
)
{
  using namespace std::chrono_literals;
  moho::CPeerFeatures peers(2u);
  const auto start = std::chrono::steady_clock::now();
  EXPECT_FLOAT_EQ(peers.NoteAway(1, false, 0.0f, start), 0.0f);
  EXPECT_FLOAT_EQ(peers.NoteAway(1, true, 6.0f, start + 10s), 6.0f); // noticed 6 s into the silence
  EXPECT_FLOAT_EQ(peers.NoteAway(1, true, 9.0f, start + 13s), 9.0f);
  EXPECT_FLOAT_EQ(peers.NoteAway(1, false, 0.0f, start + 14s), 0.0f); // the link was only slow

  EXPECT_FLOAT_EQ(peers.NoteAway(1, true, 6.0f, start + 100s), 6.0f);
  peers.NoteRejoinStarted(1);
  EXPECT_FLOAT_EQ(peers.NoteAway(1, true, 0.0f, start + 130s), 36.0f); // receiving and loading count
  EXPECT_FLOAT_EQ(peers.NoteAway(1, false, 0.0f, start + 134s), 40.0f);
  EXPECT_FLOAT_EQ(peers.NoteAway(1, false, 0.0f, start + 500s), 40.0f);

  EXPECT_FLOAT_EQ(peers.NoteAway(1, true, 5.0f, start + 600s), 45.0f); // the second crash goes on from there
  EXPECT_FLOAT_EQ(peers.NoteAway(1, true, 65.0f, start + 660s), 105.0f);
  EXPECT_FLOAT_EQ(peers.NoteAway(0, true, 0.0f, start + 660s), 0.0f); // each player on their own
  EXPECT_FLOAT_EQ(peers.NoteAway(2, true, 9.0f, start), 0.0f);        // no such player
}

/**
 * Two players who crash in turn: a game that was started again has counted nothing, so the one that stayed tells it how
 * long everybody was away, itself included. The shortest count wins, and no number from outside breaks the count.
 */
TEST(
  NetCore,
  AReturnedPlayerLearnsHowLongTheOthersWereAway
)
{
  using namespace std::chrono_literals;
  const auto start = std::chrono::steady_clock::now();
  moho::CPeerFeatures stayed(2u);
  (void)stayed.NoteAway(1, true, 5.0f, start);
  EXPECT_FLOAT_EQ(stayed.AwayTotal(1, start + 10s), 0.0f); // it may be a pause of the link
  stayed.NoteRejoinStarted(1);
  EXPECT_FLOAT_EQ(stayed.AwayTotal(1, start + 45s), 50.0f);

  moho::CPeerFeatures returned(2u); // player 1's new game, which hears its own time from player 0
  returned.TakeAwayTotal(1, stayed.AwayTotal(1, start + 45s));
  EXPECT_FLOAT_EQ(returned.AwayTotal(1, start + 45s), 50.0f);

  moho::CPeerFeatures second(2u); // then player 0 crashes, and player 1 tells its new game
  second.TakeAwayTotal(1, returned.AwayTotal(1, start + 300s));
  EXPECT_FLOAT_EQ(second.NoteAway(1, true, 5.0f, start + 400s), 55.0f); // not from 0 again

  second.TakeAwayTotal(1, 5000.0f); // from a player who wants player 1 out
  second.TakeAwayTotal(1, -1.0f);
  second.TakeAwayTotal(1, std::numeric_limits<float>::quiet_NaN());
  second.TakeAwayTotal(2, 90.0f); // no such player
  EXPECT_FLOAT_EQ(second.NoteAway(1, true, 5.0f, start + 400s), 55.0f);
  second.TakeAwayTotal(0, std::numeric_limits<float>::infinity());
  EXPECT_FLOAT_EQ(second.AwayTotal(0, start), 86400.0f);
  second.TakeAwayTotal(0, 12.0f); // player 0's own word
  EXPECT_FLOAT_EQ(second.AwayTotal(0, start), 12.0f);
}

/**
 * What a client knows of its peers before any announcement: no features, the seats it ejected found by address,
 * a rejoin's stage as noted, the first ready time kept, and no proof accepted from a seat whose key never came.
 */
TEST(
  NetCore,
  PeerBookkeepingWithoutAnnouncements
)
{
  moho::CPeerFeatures peers(3u);
  EXPECT_FALSE(peers.PeerSupports(1, moho::EPeerFeature::Rejoin));
  EXPECT_FALSE(peers.PeerSupports(-1, moho::EPeerFeature::Rejoin));
  EXPECT_FALSE(peers.PeerSupports(3, moho::EPeerFeature::Rejoin));

  EXPECT_EQ(peers.FindEjectedSeat(0x0A000002u, 6000u), -1);
  peers.NoteRejoinEjected(2, 0x0A000002u, 6000u);
  EXPECT_EQ(peers.FindEjectedSeat(0x0A000002u, 6000u), 2);
  EXPECT_EQ(peers.FindEjectedSeat(0x0A000002u, 6001u), -1);

  EXPECT_EQ(peers.RejoinStatus(1).stage, moho::ERejoinStage::None);
  peers.NoteRejoinLost(1);
  EXPECT_EQ(peers.RejoinStatus(1).stage, moho::ERejoinStage::Lost);
  peers.NoteRejoinStarted(1);
  EXPECT_EQ(peers.RejoinStatus(1).stage, moho::ERejoinStage::Transfer);
  EXPECT_LT(peers.RejoinSilenceSeconds(1), 5.0f);
  EXPECT_EQ(peers.RejoinStatus(7).stage, moho::ERejoinStage::None);

  peers.NoteReady(0, 1500);
  peers.NoteReady(0, 9000); // the first one stays
  EXPECT_EQ(peers.ReadyUs(0), 1500);
  EXPECT_EQ(peers.ReadyUs(1), 0);

  EXPECT_FALSE(peers.HasRejoinKey(1));
  const moho::SRejoinNonce nonce = peers.StartRejoinChallenge(1);
  (void)nonce;
  EXPECT_FALSE(peers.CheckRejoinProof(1, 0, moho::SRejoinSignature{}));
  EXPECT_FALSE(peers.RejoinProven(1));
  EXPECT_FALSE(peers.CheckRejoinProof(5, 0, moho::SRejoinSignature{}));
}

/**
 * The seat key (issue #275). Run with `/rejoinkeyfile <file>` (ctest passes one in the build folder), so the test
 * never touches the key a real game keeps in the temp folder. A signature answers its own challenge, seat and peer
 * only, and a key read back from the file signs as the one made.
 */
TEST(
  NetCore,
  SeatKeySignsOnlyItsOwnChallenge
)
{
  fa::vector<fa::string> args;
  if (!moho::CFG_GetArgOption("/rejoinkeyfile", 1, &args) || args.empty()) {
    GTEST_SKIP() << "run with /rejoinkeyfile <file>, as ctest does";
  }
  const std::filesystem::path file(args[0].c_str());
  std::error_code ignored;
  std::filesystem::remove(file, ignored);

  EXPECT_FALSE(moho::REJOIN_LoadKey()) << "no key file yet";
  ASSERT_TRUE(moho::REJOIN_CreateKey());
  ASSERT_TRUE(moho::REJOIN_HasKey());
  EXPECT_EQ(std::filesystem::file_size(file, ignored), 32u);
  const moho::SRejoinPublicKey key = moho::REJOIN_PublicKey();

  const moho::SRejoinNonce nonce = moho::REJOIN_MakeNonce();
  EXPECT_NE(nonce, moho::REJOIN_MakeNonce());
  const moho::SRejoinSignature signature = moho::REJOIN_SignChallenge(nonce, 2, 0);
  EXPECT_TRUE(moho::REJOIN_CheckProof(key, nonce, 2, 0, signature));
  EXPECT_FALSE(moho::REJOIN_CheckProof(key, nonce, 3, 0, signature)) << "another seat";
  EXPECT_FALSE(moho::REJOIN_CheckProof(key, nonce, 2, 1, signature)) << "another peer";
  moho::SRejoinNonce otherNonce = nonce;
  otherNonce[0] ^= 1u;
  EXPECT_FALSE(moho::REJOIN_CheckProof(key, otherNonce, 2, 0, signature)) << "another challenge";
  moho::SRejoinPublicKey otherKey = key;
  otherKey[5] ^= 0x40u;
  EXPECT_FALSE(moho::REJOIN_CheckProof(otherKey, nonce, 2, 0, signature)) << "another player's key";

  ASSERT_TRUE(moho::REJOIN_LoadKey());
  EXPECT_EQ(moho::REJOIN_PublicKey(), key);
  EXPECT_TRUE(moho::REJOIN_CheckProof(key, nonce, 2, 0, moho::REJOIN_SignChallenge(nonce, 2, 0)));

  std::filesystem::resize_file(file, 10u, ignored); // damaged
  EXPECT_FALSE(moho::REJOIN_LoadKey());
  EXPECT_FALSE(moho::REJOIN_HasKey());
  std::filesystem::remove(file, ignored);
}

/**
 * A match's seat key is the one its players were given: a game with nobody else in it (the menu's speed test, its
 * battle, a replay) runs in the same program while the player is on the way back, and must not make another.
 */
TEST(
  NetCore,
  AGameWithoutOtherPlayersLeavesTheSeatKeyAlone
)
{
  fa::vector<fa::string> args;
  if (!moho::CFG_GetArgOption("/rejoinkeyfile", 1, &args) || args.empty()) {
    GTEST_SKIP() << "run with /rejoinkeyfile <file>, as ctest does";
  }
  const std::filesystem::path file(args[0].c_str());
  const std::int32_t features = std::exchange(moho::net_PeerFeatures, 1);
  const std::int32_t rejoin = std::exchange(moho::net_RejoinAccept, 1);
  ASSERT_TRUE(moho::REJOIN_CreateKey());
  const moho::SRejoinPublicKey key = moho::REJOIN_PublicKey();

  QuietUi ui;
  const std::unique_ptr<moho::CClientManagerImpl> alone(moho::CLIENT_CreateClientManager(1, nullptr, 0, true));
  alone->mInterface = &ui;
  alone->CreateLocalClient("local", 0, 1, 0);
  alone->mPeerFeatures->Announce(*alone);
  EXPECT_EQ(moho::REJOIN_PublicKey(), key);
  EXPECT_TRUE(moho::REJOIN_LoadKey());
  EXPECT_EQ(moho::REJOIN_PublicKey(), key) << "the file holds another key";

  // With another player it is a match of its own, and that one gets its own key. Left alive on purpose, as its link.
  auto* const link = new CountingLink();
  moho::CClientManagerImpl* const match = moho::CLIENT_CreateClientManager(2, nullptr, 0, true);
  match->mInterface = new QuietUi();
  match->CreateLocalClient("local", 0, 1, 0);
  match->CreateNetClient("remote", 1, 2, 1, link);
  match->mPeerFeatures->Announce(*match);
  EXPECT_NE(moho::REJOIN_PublicKey(), key);

  moho::net_PeerFeatures = features;
  moho::net_RejoinAccept = rejoin;
  std::error_code ignored;
  std::filesystem::remove(file, ignored);
}
