// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Issue #802: a server and a player whose routers let nobody in find each other: the STUN questions from the game's own
// socket (Stun.h), the server's knocks and the client's choice among several addresses (GameLinks.h), and the files the
// hosting game and its server share (MeetingFiles.h). Real sockets on the loopback address; the routers themselves are
// in tools/meeting-test.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "remote/net/GameLinks.h"
#include "remote/net/Handshake.h"
#include "remote/net/MeetingFiles.h"
#include "remote/net/Stun.h"
#include "remote/net/UdpSocket.h"

using namespace scfa::remote::net;

namespace
{
  constexpr std::uint32_t kLoopback = 0x7F000001u;
  constexpr std::int32_t kUid = 1001;

  [[nodiscard]] std::uint64_t NowUs()
  {
    static const auto start = std::chrono::steady_clock::now();
    return 1'000'000u +
      static_cast<std::uint64_t>(
             std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count()
      );
  }

  class CJoins final : public CServerLinks::IEvents
  {
  public:
    void OnJoined(
      const std::int32_t uid,
      const SEndpoint& from,
      bool
    ) override
    {
      joined.push_back(uid);
      last = from;
    }
    void OnMessage(
      std::int32_t,
      const std::vector<std::uint8_t>&
    ) override
    {}
    void OnLost(
      std::int32_t
    ) override
    {}
    std::vector<std::int32_t> joined;
    SEndpoint last;
  };

  /**
   * Pumps until `done` or 8 s pass; whether it was done.
   */
  [[nodiscard]] bool PumpUntil(
    const std::function<bool()>& done,
    const std::function<void(std::uint64_t)>& pump
  )
  {
    const std::uint64_t end = NowUs() + 8'000'000u;
    while (NowUs() < end) {
      pump(NowUs());
      if (done()) {
        return true;
      }
    }
    return false;
  }

  /**
   * A port nobody answers on: a socket that is open and never read.
   */
  struct SDeadEnd
  {
    SDeadEnd()
    {
      EXPECT_TRUE(socket.Open(SEndpoint(kLoopback, 0u)).has_value());
    }
    [[nodiscard]] SEndpoint At() const
    {
      return {kLoopback, socket.Local().port};
    }
    /**
     * The next datagram within `milliseconds`, or nothing.
     */
    [[nodiscard]] std::vector<std::uint8_t> Take(
      SEndpoint& from,
      const int milliseconds
    )
    {
      socket.Wait(milliseconds);
      std::array<std::uint8_t, 2048> buffer{};
      const int size = socket.ReceiveFrom(buffer.data(), buffer.size(), from);
      return size < 0 ? std::vector<std::uint8_t>{} : std::vector<std::uint8_t>(buffer.begin(), buffer.begin() + size);
    }
    CUdpSocket socket;
  };

  /**
   * A STUN server's answer that names `seen`.
   */
  [[nodiscard]] std::vector<std::uint8_t> StunAnswer(
    const std::vector<std::uint8_t>& request,
    const SEndpoint& seen
  )
  {
    std::vector<std::uint8_t> out(32u, 0u);
    out[0] = 0x01u;
    out[1] = 0x01u;
    out[3] = 12u;
    std::copy(request.begin() + 4, request.begin() + 20, out.begin() + 4); // the cookie and the transaction id
    out[21] = 0x01u;                                                       // MAPPED-ADDRESS, 8 bytes, IPv4
    out[23] = 8u;
    out[25] = 0x01u;
    out[26] = static_cast<std::uint8_t>(seen.port >> 8u);
    out[27] = static_cast<std::uint8_t>(seen.port);
    std::copy(seen.address.begin() + 12, seen.address.end(), out.begin() + 28);
    return out;
  }
} // namespace

TEST(
  Meeting,
  AskedFromTheServersOwnSocketAndTheClients
)
{
  SDeadEnd stun;
  CServerLinks server;
  ASSERT_TRUE(server.Open(SEndpoint(kLoopback, 0u)).has_value());
  CClientLink client(kUid, MakeToken("secret"), SEndpoint(kLoopback, 9u));
  ASSERT_TRUE(client.Open(SEndpoint(kLoopback, 0u)).has_value());
  server.SetStunServers({stun.At()});
  client.SetStunServers({stun.At()});
  CJoins events;
  EXPECT_TRUE(PumpUntil([&] {
    return !server.OutsideAddresses().empty() && !client.OutsideAddresses().empty();
  }, [&](const std::uint64_t now) {
    server.Pump(now, events);
    client.Pump(now);
    SEndpoint from;
    if (const auto request = stun.Take(from, 5); request.size() == 20u) {
      const auto answer = StunAnswer(request, from);
      (void)stun.socket.SendTo(answer.data(), answer.size(), from);
    }
  }));
  ASSERT_EQ(server.OutsideAddresses().size(), 1u);
  EXPECT_EQ(server.OutsideAddresses()[0].outside.port, server.Local().port) << "it is the game's own port";
  EXPECT_EQ(server.OutsideAddresses()[0].server, stun.At());
  ASSERT_EQ(client.OutsideAddresses().size(), 1u);
  EXPECT_NE(client.OutsideAddresses()[0].outside.port, server.Local().port);
}

TEST(
  Meeting,
  AProbeAsksAgainAndTakesOnlyItsServersAnswers
)
{
  const SEndpoint server(0x01020304u, 3478u);
  const SEndpoint stranger(0x01020305u, 3478u);
  const SEndpoint outside(0xCB007107u, 40123u);
  CStunProbe probe;
  probe.SetServers({server, server});
  std::vector<std::vector<std::uint8_t>> sent;
  const auto send = [&](const std::vector<std::uint8_t>& datagram, const SEndpoint& to) {
    EXPECT_EQ(to, server);
    sent.push_back(datagram);
  };
  probe.Poll(1u, send);
  probe.Poll(2u, send);
  ASSERT_EQ(sent.size(), 1u) << "the same server named twice is asked once";
  probe.Poll(1u + CStunProbe::kRetryUs, send);
  ASSERT_EQ(sent.size(), 2u);

  auto answer = StunAnswer(sent[0], outside);
  EXPECT_FALSE(probe.Take(answer.data(), answer.size(), stranger, 10u));
  auto forged = answer;
  forged[10] ^= 1u;
  EXPECT_FALSE(probe.Take(forged.data(), forged.size(), server, 10u)) << "another transaction's";
  EXPECT_TRUE(probe.Answers().empty());
  EXPECT_TRUE(probe.Take(answer.data(), answer.size(), server, 1'000'000u));
  ASSERT_EQ(probe.Answers().size(), 1u);
  EXPECT_EQ(probe.Answers()[0].outside, outside);

  // Asked again before a quiet port is forgotten; an answer names a new one when it changed.
  probe.Poll(1'000'000u + CStunProbe::kAgainUs - 1u, send);
  EXPECT_EQ(sent.size(), 2u);
  probe.Poll(1'000'000u + CStunProbe::kAgainUs, send);
  ASSERT_EQ(sent.size(), 3u);
  const SEndpoint moved(0xCB007107u, 40999u);
  answer = StunAnswer(sent[2], moved);
  EXPECT_TRUE(probe.Take(answer.data(), answer.size(), server, 20'000'000u));
  EXPECT_EQ(probe.Answers()[0].outside, moved);

  probe.SetServers({server});
  EXPECT_EQ(probe.Answers().size(), 1u) << "a server named again keeps its answer";
  probe.SetServers({});
  EXPECT_TRUE(probe.Answers().empty());
}

TEST(
  Meeting,
  ASilentStunServerIsAskedLessOften
)
{
  CStunProbe probe;
  probe.SetServers({SEndpoint(0x01020304u, 3478u)});
  int sent = 0;
  for (std::uint64_t now = 0; now < 60'000'000u; now += 100'000u) {
    probe.Poll(now, [&](const std::vector<std::uint8_t>&, const SEndpoint&) {
      ++sent;
    });
  }
  EXPECT_GE(sent, CStunProbe::kQuickTries);
  EXPECT_LE(sent, CStunProbe::kQuickTries + 4);
}

TEST(
  Meeting,
  TheAddressThatAnswersIsTheServers
)
{
  SDeadEnd listed;
  CServerLinks server;
  ASSERT_TRUE(server.Open(SEndpoint(kLoopback, 0u)).has_value());
  const Token token = MakeToken("secret");
  server.AddPlayer(kUid, token);
  CClientLink client(kUid, token, listed.At());
  ASSERT_TRUE(client.Open(SEndpoint(kLoopback, 0u)).has_value());
  const SEndpoint real(kLoopback, server.Local().port);
  client.AddServerAddresses({listed.At(), real, real});
  CJoins events;
  EXPECT_TRUE(PumpUntil([&] {
    return client.State() == CClientLink::EState::Connected;
  }, [&](const std::uint64_t now) {
    server.Pump(now, events);
    client.Pump(now);
    server.Wait(1);
  }));
  EXPECT_EQ(client.Server(), real);
  EXPECT_EQ(events.joined, std::vector<std::int32_t>{kUid});

  // A link that has had its channel takes no more addresses: a reconnect goes to the server it knows.
  client.AddServerAddresses({listed.At()});
  client.Reconnect();
  SEndpoint from;
  while (!listed.Take(from, 0).empty()) {}
  EXPECT_TRUE(PumpUntil([&] {
    return client.State() == CClientLink::EState::Connected;
  }, [&](const std::uint64_t now) {
    server.Pump(now, events);
    client.Pump(now);
    server.Wait(1);
  }));
  EXPECT_TRUE(listed.Take(from, 20).empty());
}

TEST(
  Meeting,
  AServerThatHasNoSeatForThePlayerIsNotTheOne
)
{
  CServerLinks other; // in the player's own network at the same private address, say
  ASSERT_TRUE(other.Open(SEndpoint(kLoopback, 0u)).has_value());
  CServerLinks server;
  ASSERT_TRUE(server.Open(SEndpoint(kLoopback, 0u)).has_value());
  const Token token = MakeToken("secret");
  server.AddPlayer(kUid, token);
  const SEndpoint wrong(kLoopback, other.Local().port);
  const SEndpoint real(kLoopback, server.Local().port);
  CClientLink client(kUid, token, wrong);
  ASSERT_TRUE(client.Open(SEndpoint(kLoopback, 0u)).has_value());
  client.AddServerAddresses({real});
  CJoins events;
  // The wrong one answers first: the right one is pumped only once the client was turned away.
  EXPECT_TRUE(PumpUntil([&] {
    return client.State() != CClientLink::EState::Connecting;
  }, [&](const std::uint64_t now) {
    other.Pump(now, events);
    client.Pump(now);
    if (client.Refusal()) {
      server.Pump(now, events);
    }
    other.Wait(1);
  }));
  EXPECT_EQ(client.State(), CClientLink::EState::Connected);
  EXPECT_EQ(client.Server(), real);

  // With no other address left, the refusal stands.
  CClientLink alone(kUid, token, wrong);
  ASSERT_TRUE(alone.Open(SEndpoint(kLoopback, 0u)).has_value());
  EXPECT_TRUE(PumpUntil([&] {
    return alone.State() == CClientLink::EState::Refused;
  }, [&](const std::uint64_t now) {
    other.Pump(now, events);
    alone.Pump(now);
    other.Wait(1);
  }));
  EXPECT_EQ(alone.Refusal(), EHandshakeRefusal::NotAdmitted);
}

TEST(
  Meeting,
  AnAddressThatStopsAnsweringGivesWay
)
{
  SDeadEnd half; // answers the first question and nothing after it
  CServerLinks server;
  ASSERT_TRUE(server.Open(SEndpoint(kLoopback, 0u)).has_value());
  const Token token = MakeToken("secret");
  server.AddPlayer(kUid, token);
  CCookieJar jar;
  ASSERT_TRUE(jar.Init());
  CClientLink client(kUid, token, half.At());
  ASSERT_TRUE(client.Open(SEndpoint(kLoopback, 0u)).has_value());
  client.AddServerAddresses({SEndpoint(kLoopback, server.Local().port)});
  CJoins events;
  bool answered = false;
  EXPECT_TRUE(PumpUntil([&] {
    return client.State() == CClientLink::EState::Connected;
  }, [&](const std::uint64_t now) {
    client.Pump(now);
    SEndpoint from;
    const auto asked = half.Take(from, 1);
    if (!answered && HandshakeTypeOf(asked.data(), asked.size()) == EHandshakeType::Hello) {
      const auto challenge = AnswerHello(asked.data(), asked.size(), jar, from.Key(), now);
      answered = half.socket.SendTo(challenge.data(), challenge.size(), from);
    }
    if (answered) {
      server.Pump(now, events);
    }
  }));
  EXPECT_TRUE(answered);
  EXPECT_EQ(client.Server().port, server.Local().port);
}

TEST(
  Meeting,
  AKnockFromAnUnnamedPortShowsWhereTheServerIs
)
{
  // The host's router gave the way to this player a port no STUN server saw: only the knock itself names it.
  SDeadEnd listed;
  SDeadEnd stun;
  CServerLinks server;
  ASSERT_TRUE(server.Open(SEndpoint(kLoopback, 0u)).has_value());
  const Token token = MakeToken("secret");
  server.AddPlayer(kUid, token);
  CClientLink client(kUid, token, listed.At());
  ASSERT_TRUE(client.Open(SEndpoint(kLoopback, 0u)).has_value());
  client.SetStunServers({stun.At()});
  SEndpoint own;
  CJoins events;
  EXPECT_TRUE(PumpUntil([&] {
    return client.State() == CClientLink::EState::Connected;
  }, [&](const std::uint64_t now) {
    client.Pump(now);
    if (own.port == 0u) {
      (void)listed.Take(own, 5);
      server.SetComingPlayers({own});
    }
    server.Pump(now, events);
    server.Wait(1);
  }));
  EXPECT_EQ(client.Server().port, server.Local().port);
}

TEST(
  Meeting,
  AKnockIsNothingToAClientThatMeetsNobody
)
{
  SDeadEnd listed;
  SDeadEnd knocker;
  CClientLink client(kUid, MakeToken("secret"), listed.At());
  ASSERT_TRUE(client.Open(SEndpoint(kLoopback, 0u)).has_value());
  client.Pump(NowUs());
  SEndpoint own;
  ASSERT_FALSE(listed.Take(own, 1000).empty());
  const auto knock = WriteKnock();
  ASSERT_TRUE(knocker.socket.SendTo(knock.data(), knock.size(), own));
  client.Wait(1000);
  client.Pump(NowUs());
  SEndpoint from;
  EXPECT_TRUE(knocker.Take(from, 50).empty());
}

TEST(
  Meeting,
  KnocksAreSmallAndEnd
)
{
  SDeadEnd player;
  CServerLinks server;
  ASSERT_TRUE(server.Open(SEndpoint(kLoopback, 0u)).has_value());
  CJoins events;
  server.SetComingPlayers({player.At(), player.At()});
  int knocks = 0;
  SEndpoint from;
  const auto count = [&] {
    for (auto got = player.Take(from, 2); !got.empty(); got = player.Take(from, 0)) {
      EXPECT_EQ(got, WriteKnock());
      ++knocks;
    }
  };
  // More steps than knocks, on a clock of the test's own; the player is told again and goes away in between.
  std::uint64_t now = 1'000'000u;
  for (std::uint32_t step = 0; step < CServerLinks::kMostKnocks + 50u; ++step) {
    server.Pump(now, events);
    count();
    now += CServerLinks::kKnockUs;
    if (step % 100u == 50u) {
      server.SetComingPlayers({});
      server.SetComingPlayers({player.At()});
    }
  }
  EXPECT_EQ(knocks, static_cast<int>(CServerLinks::kMostKnocks));
}

TEST(
  Meeting,
  TheFilesReadBackAndOneCutShortIsNone
)
{
  SEndpoint v6;
  ASSERT_TRUE(ParseEndpoint("[2001:db8::7]:3478", v6));
  SMeetingAsk ask;
  ask.stunServers = {SEndpoint(0x01020304u, 3478u), v6};
  ask.players = {SEndpoint(0xCB007107u, 40123u)};
  const std::string text = WriteMeetingAsk(ask);
  EXPECT_EQ(ReadMeetingAsk(text), ask);
  EXPECT_EQ(ReadMeetingAsk(WriteMeetingAsk({})), SMeetingAsk{});
  for (std::size_t length = 0; length < text.size(); ++length) {
    EXPECT_FALSE(ReadMeetingAsk(std::string_view(text).substr(0, length)).has_value()) << length;
  }
  EXPECT_EQ(ReadMeetingAsk("player nonsense\nother 203.0.113.4:5\nend\n"), SMeetingAsk{});

  const std::vector<CStunProbe::SAnswer> answers{{v6, SEndpoint(0xCB007107u, 40123u)}};
  const auto read = ReadMeetingOutside(WriteMeetingOutside(answers));
  ASSERT_TRUE(read.has_value());
  ASSERT_EQ(read->size(), 1u);
  EXPECT_EQ((*read)[0].server, v6);
  EXPECT_EQ((*read)[0].outside, answers[0].outside);
  EXPECT_FALSE(ReadMeetingOutside("").has_value());
}

TEST(
  Meeting,
  TheServerReadsItsFolderAndWritesItsAddress
)
{
  const std::filesystem::path folder = std::filesystem::temp_directory_path() / "scfa-meeting-folder";
  std::filesystem::create_directories(folder);
  std::filesystem::remove(folder / kMeetingAskFile);
  std::filesystem::remove(folder / kMeetingOutsideFile);
  SDeadEnd stun;
  SDeadEnd player;
  CServerLinks server;
  ASSERT_TRUE(server.Open(SEndpoint(kLoopback, 0u)).has_value());
  CMeetingFolder meeting(folder);
  CJoins events;
  SMeetingAsk ask;
  ask.stunServers = {stun.At()};
  ask.players = {player.At()};
  const auto outside = [&]() -> std::optional<std::vector<CStunProbe::SAnswer>> {
    std::ifstream file(folder / kMeetingOutsideFile, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    return ReadMeetingOutside(text);
  };
  bool knocked = false;
  bool written = false;
  EXPECT_TRUE(PumpUntil([&] {
    const auto found = outside();
    return knocked && found && found->size() == 1u && found->front().outside.port == server.Local().port;
  }, [&](const std::uint64_t now) {
    meeting.Tick(now, server);
    server.Pump(now, events);
    if (!written) {
      std::ofstream(folder / kMeetingAskFile, std::ios::binary) << WriteMeetingAsk(ask);
      written = true;
    }
    SEndpoint from;
    if (const auto request = stun.Take(from, 2); request.size() == 20u) {
      const auto answer = StunAnswer(request, from);
      (void)stun.socket.SendTo(answer.data(), answer.size(), from);
    }
    knocked = knocked || player.Take(from, 2) == WriteKnock();
  }));
}
