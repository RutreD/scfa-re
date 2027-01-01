// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: tests for how a player gets a channel on a game server
// (src/remote/net/Handshake.h, GameLinks.h, UdpSocket.h; plan WP10.1, WP10.5). The handshake in
// memory, then both ends over real sockets on the loopback address. Exit code = failures.
//
// Build: cmake --build --preset linux-clang-x64-release-plain --target scfa_gamelink_tests
// Run:   build/linux-clang-x64-release-plain/scfa_gamelink_tests

#include <utility>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "platform/PlatformDefines.h"
#include "remote/net/Datagram.h"
#include "remote/net/GameLinks.h"
#include "remote/net/Handshake.h"
#include "remote/net/NetChannel.h"
#include "remote/net/UdpSocket.h"

using namespace scfa::remote::net;

namespace
{
  void Check(
    const bool ok,
    const char* const what
  )
  {
    EXPECT_TRUE(ok) << what;
  }

  const AddressKey kAddress = SEndpoint(0x7F000001u, 1234u).Key();
  constexpr std::uint64_t kNow = 100'000'000ull;
  constexpr std::int32_t kUid = 1001;

  struct SMemoryHandshake
  {
    SMemoryHandshake()
      : token(MakeToken("secret"))
      , client(kUid, token)
    {
      Check(jar.Init(), "a random secret");
      const auto hello = WriteHello();
      const auto challenge = AnswerHello(hello.data(), hello.size(), jar, kAddress, kNow);
      connect = client.OnChallenge(challenge.data(), challenge.size());
    }

    Token token;
    CCookieJar jar;
    CClientHandshake client;
    std::vector<std::uint8_t> connect;
  };

  void HandshakeAgreesOnKeys()
  {
    SMemoryHandshake handshake;
    SConnectRequest request;
    Check(ReadConnect(handshake.connect.data(), handshake.connect.size(), request), "a Connect reads");
    Check(request.uid == kUid, "with its uid");
    Check(handshake.jar.Check(request.cookie, kAddress, kNow), "and a cookie that holds");

    const auto session = AnswerConnect(request, handshake.token);
    Check(session.has_value(), "the right token gets in");
    if (!session) {
      return;
    }
    const auto keys = handshake.client.OnAccept(session->accept.data(), session->accept.size());
    Check(keys.has_value(), "and the client trusts the answer");
    if (!keys) {
      return;
    }
    Check(keys->send == session->keys.receive && keys->receive == session->keys.send, "both ends hold the same keys");
    Check(keys->send != keys->receive, "one for each direction");

    NetChannel clientChannel;
    NetChannel serverChannel;
    (void)clientChannel.SetKeys(*keys);
    (void)serverChannel.SetKeys(session->keys);
    const char text[] = "hello";
    (void)clientChannel.SendReliable(text, sizeof(text));
    std::vector<std::vector<std::uint8_t>> out;
    clientChannel.Poll(1000u, out);
    Check(!out.empty(), "the channel sends");
    for (const auto& datagram : out) {
      Check(
        serverChannel.Receive(datagram.data(), datagram.size(), 2000u) == ReceiveResult::Accepted,
        "and the other end opens it"
      );
    }
    std::vector<std::uint8_t> got;
    Check(serverChannel.TakeReliable(got) && got.size() == sizeof(text), "the message arrives");
  }

  void HandshakeRefusals()
  {
    SMemoryHandshake handshake;
    SConnectRequest request;
    (void)ReadConnect(handshake.connect.data(), handshake.connect.size(), request);

    Check(!AnswerConnect(request, MakeToken("wrong")).has_value(), "a wrong token gets nothing");
    SConnectRequest changed = request;
    changed.uid = 1002;
    Check(!AnswerConnect(changed, handshake.token).has_value(), "the proof covers the uid");
    changed = request;
    changed.clientPublic[0] ^= 1u;
    Check(!AnswerConnect(changed, handshake.token).has_value(), "and the public key");
    changed = request;
    changed.cookie[0] ^= 1u;
    Check(!AnswerConnect(changed, handshake.token).has_value(), "and the cookie");

    // A token holder sending a low-order point would make the exchange predictable.
    CCookieJar jar;
    (void)jar.Init();
    SConnectRequest degenerate = request;
    degenerate.clientPublic.fill(0u);
    Check(!AnswerConnect(degenerate, handshake.token).has_value(), "a bad proof first");

    const auto session = AnswerConnect(request, handshake.token);
    if (session) {
      std::vector<std::uint8_t> forged = session->accept;
      forged[forged.size() - 1u] ^= 1u;
      Check(!handshake.client.OnAccept(forged.data(), forged.size()).has_value(), "a forged Accept is refused");
      forged = session->accept;
      forged[2] ^= 1u;
      Check(!handshake.client.OnAccept(forged.data(), forged.size()).has_value(), "and one with another key");
    }
    CClientHandshake stranger(kUid, MakeToken("wrong"));
    const auto hello = WriteHello();
    const auto challenge = AnswerHello(hello.data(), hello.size(), handshake.jar, kAddress, kNow);
    (void)stranger.OnChallenge(challenge.data(), challenge.size());
    if (session) {
      Check(
        !stranger.OnAccept(session->accept.data(), session->accept.size()).has_value(),
        "someone in the middle without the token gets no keys"
      );
    }
  }

  void CookiesAndHello()
  {
    CCookieJar jar;
    Check(jar.Init(), "a random secret");
    const Cookie cookie = jar.Make(kAddress, kNow);
    Check(jar.Check(cookie, kAddress, kNow), "a cookie holds at once");
    Check(jar.Check(cookie, kAddress, kNow + CCookieJar::kPeriodUs), "and through the next period");
    Check(!jar.Check(cookie, kAddress, kNow + 2u * CCookieJar::kPeriodUs), "and no longer");
    AddressKey otherAddress = kAddress;
    otherAddress[15] ^= 0x01u;
    Check(!jar.Check(cookie, otherAddress, kNow), "only for its address");
    CCookieJar other;
    (void)other.Init();
    Check(!other.Check(cookie, kAddress, kNow), "only from its server");

    std::vector<std::uint8_t> hello = WriteHello();
    Check(hello.size() == kHelloSize, "a Hello is padded");
    const auto answer = AnswerHello(hello.data(), hello.size(), jar, kAddress, kNow);
    Check(!answer.empty() && answer.size() < hello.size(), "and gets back less than it sent");
    Check(AnswerHello(hello.data(), hello.size() - 1u, jar, kAddress, kNow).empty(), "a short one gets nothing");
    hello[2] = 0xFFu;
    const auto version = AnswerHello(hello.data(), hello.size(), jar, kAddress, kNow);
    Check(
      version.size() == kRejectSize && version[2] == std::to_underlying(EHandshakeRefusal::Version),
      "another version is told so"
    );
  }

  void Endpoints()
  {
    SEndpoint endpoint;
    Check(
      ParseEndpoint("192.0.2.7:7777", endpoint) && endpoint.Ipv4() == 0xC0000207u && endpoint.port == 7777u,
      "an address reads"
    );
    Check(endpoint.Text() == "192.0.2.7:7777", "and writes back");
    for (const char* const bad :
         {"",
          "1.2.3",
          "203.0.113.4",
          "203.0.113.4:",
          "203.0.113.4:0",
          "203.0.113.4:70000",
          "1.2.3.256:80",
          "a.b.c.d:80",
          "203.0.113.4:80x"}) {
      SEndpoint ignored;
      Check(!ParseEndpoint(bad, ignored), "a bad address doesn't read");
    }
  }

  class CEvents final : public CServerLinks::IEvents
  {
  public:
    void OnJoined(
      const std::int32_t uid,
      const SEndpoint& at,
      const bool returning
    ) override
    {
      ++joined[uid];
      from[uid] = at;
      returns += returning ? 1 : 0;
    }
    void OnMessage(
      const std::int32_t uid,
      const std::vector<std::uint8_t>& message
    ) override
    {
      messages[uid].push_back(message);
    }
    void OnLost(
      const std::int32_t uid
    ) override
    {
      ++lost[uid];
    }

    std::map<std::int32_t, int> joined;
    std::map<std::int32_t, SEndpoint> from;
    std::map<std::int32_t, int> lost;
    std::map<std::int32_t, std::vector<std::vector<std::uint8_t>>> messages;
    int returns = 0;
  };

  constexpr SEndpoint kLoopbackAnyPort{0x7F000001u, 0u};

  /**
   * Runs both ends until `done` or `limitUs` of their shared clock has gone by; true when it's done.
   */
  template <class Done>
  [[nodiscard]] bool RunUntil(
    CServerLinks& server,
    CEvents& events,
    std::vector<CClientLink*> clients,
    std::uint64_t& nowUs,
    const std::uint64_t limitUs,
    Done done
  )
  {
    const std::uint64_t end = nowUs + limitUs;
    while (nowUs < end) {
      server.Pump(nowUs, events);
      for (CClientLink* const client : clients) {
        client->Pump(nowUs);
      }
      if (done()) {
        return true;
      }
      server.Wait(1);
      nowUs += 2000u;
    }
    return false;
  }

  void OverRealSockets()
  {
    CServerLinks server;
    Check(server.Open(kLoopbackAnyPort).has_value(), "the server binds");
    Check(server.Local().port != 0u, "and knows its port");
    server.AddPlayer(1, MakeToken("one"));
    server.AddPlayer(2, MakeToken("two"));
    CEvents events;
    std::uint64_t nowUs = 1000u;

    CClientLink one(1, MakeToken("one"), server.Local());
    CClientLink two(2, MakeToken("two"), server.Local());
    Check(one.Open() && two.Open(), "the clients open");
    Check(
      RunUntil(
        server,
        events,
        {&one, &two},
        nowUs,
        2'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected && two.State() == CClientLink::EState::Connected;
    }
      ),
      "two players join"
    );
    Check(events.joined[1] == 1 && events.joined[2] == 1 && events.returns == 0, "each once");

    const std::uint8_t text[] = {1, 2, 3};
    Check(one.SendReliable(text, sizeof(text)), "a player sends");
    Check(
      RunUntil(
        server,
        events,
        {&one, &two},
        nowUs,
        2'000'000u,
        [&] {
      return events.messages[1].size() == 1u;
    }
      ),
      "the server gets it"
    );
    Check(events.messages[2].empty(), "from that player only");

    server.SendUnreliableToAll(text, sizeof(text));
    std::vector<std::uint8_t> got;
    Check(
      RunUntil(
        server,
        events,
        {&one, &two},
        nowUs,
        2'000'000u,
        [&] {
      return two.TakeUnreliable(got);
    }
      ) &&
        got.size() == sizeof(text),
      "the server sends to everyone"
    );

    // The wrong token, an unknown uid.
    CClientLink wrong(1, MakeToken("guess"), server.Local());
    CClientLink stranger(99, MakeToken("one"), server.Local());
    Check(wrong.Open() && stranger.Open(), "more clients open");
    Check(
      RunUntil(
        server,
        events,
        {&one, &two, &wrong, &stranger},
        nowUs,
        2'000'000u,
        [&] {
      return wrong.State() == CClientLink::EState::Refused && stranger.State() == CClientLink::EState::Refused;
    }
      ),
      "a wrong token and a stranger are refused"
    );
    Check(wrong.Refusal() == EHandshakeRefusal::NotAdmitted, "as not admitted");
    Check(events.joined[1] == 1 && events.returns == 0, "and knock nobody out");

    // Noise, from a socket with no channel: nothing happens, and it's counted.
    CUdpSocket noise;
    Check(noise.Open(kLoopbackAnyPort).has_value(), "a noise socket opens");
    std::minstd_rand random(1234u);
    std::array<std::uint8_t, 1400> junk{};
    const std::uint64_t strangersBefore = server.Stats().strangersDropped;
    for (int i = 0; i < 2000; ++i) {
      std::generate(junk.begin(), junk.end(), [&] {
        return static_cast<std::uint8_t>(random());
      });
      const std::size_t size = random() % junk.size();
      if (i % 4 == 0 && size > 0u) {
        junk[0] = kDatagramTag;
      } else if (i % 4 == 1 && size > 1u) {
        junk[0] = kHandshakeTag;
        junk[1] = static_cast<std::uint8_t>(random() % 7u);
      }
      (void)noise.SendTo(junk.data(), size, server.Local());
      if (i % 64 == 0) {
        server.Pump(nowUs, events);
      }
    }
    Check(
      RunUntil(
        server,
        events,
        {&one, &two},
        nowUs,
        200'000u,
        [] {
      return false;
    }
      ) == false,
      "the game goes on through it"
    );
    Check(server.Stats().strangersDropped > strangersBefore, "noise is dropped");
    Check(
      one.State() == CClientLink::EState::Connected && two.State() == CClientLink::EState::Connected,
      "and both players stay"
    );

    // A Connect from an earlier session, sent again, can't take the channel over.
    CUdpSocket raw;
    Check(raw.Open(kLoopbackAnyPort).has_value(), "a raw socket opens");
    CClientHandshake earlier(1, MakeToken("one"));
    const auto hello = WriteHello();
    (void)raw.SendTo(hello.data(), hello.size(), server.Local());
    std::array<std::uint8_t, 256> buffer{};
    SEndpoint from;
    int size = -1;
    for (int i = 0; i < 200 && size < 0; ++i) {
      server.Pump(nowUs, events);
      raw.Wait(1);
      size = raw.ReceiveFrom(buffer.data(), buffer.size(), from);
    }
    Check(size == static_cast<int>(kChallengeSize), "the raw socket gets a challenge");
    const auto connect = earlier.OnChallenge(buffer.data(), static_cast<std::size_t>(size));
    (void)raw.SendTo(connect.data(), connect.size(), server.Local());
    Check(
      RunUntil(
        server,
        events,
        {&two},
        nowUs,
        2'000'000u,
        [&] {
      return events.returns == 1;
    }
      ),
      "a holder of the token takes the seat back"
    );
    Check(events.joined[1] == 2, "as a return");
    const int joinsBefore = events.joined[1];
    one.Reconnect();
    Check(
      RunUntil(
        server,
        events,
        {&one, &two},
        nowUs,
        2'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected;
    }
      ),
      "and the first client comes back with new keys"
    );
    Check(events.joined[1] == joinsBefore + 1, "once");
    (void)raw.SendTo(connect.data(), connect.size(), server.Local());
    Check(
      RunUntil(
        server,
        events,
        {&one, &two},
        nowUs,
        100'000u,
        [] {
      return false;
    }
      ) == false,
      "an old Connect goes around"
    );
    Check(events.joined[1] == joinsBefore + 1, "and takes nothing");
    Check(one.SendReliable(text, sizeof(text)), "the live client still sends");
    const std::size_t oneMessages = events.messages[1].size();
    Check(
      RunUntil(
        server,
        events,
        {&one, &two},
        nowUs,
        2'000'000u,
        [&] {
      return events.messages[1].size() == oneMessages + 1u;
    }
      ),
      "and the server still hears it"
    );

    // Removed: no way back in.
    server.RemovePlayer(2);
    two.Reconnect();
    Check(
      RunUntil(
        server,
        events,
        {&one, &two},
        nowUs,
        2'000'000u,
        [&] {
      return two.State() == CClientLink::EState::Refused;
    }
      ),
      "a removed player is refused"
    );
  }

  void TimeoutAndRateLimit()
  {
    ChannelConfig quick;
    quick.timeoutUs = 200'000u;
    CServerLinks server(quick);
    Check(server.Open(kLoopbackAnyPort).has_value(), "the server binds");
    server.AddPlayer(1, MakeToken("one"));
    CEvents events;
    std::uint64_t nowUs = 1000u;

    CClientLink one(1, MakeToken("one"), server.Local());
    Check(one.Open().has_value(), "a client opens");
    Check(
      RunUntil(
        server,
        events,
        {&one},
        nowUs,
        2'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected;
    }
      ),
      "joins"
    );
    Check(
      RunUntil(
        server,
        events,
        {},
        nowUs,
        2'000'000u,
        [&] {
      return events.lost[1] == 1;
    }
      ),
      "the server sees a silent player gone"
    );
    Check(
      RunUntil(
        server,
        events,
        {},
        nowUs,
        400'000u,
        [] {
      return false;
    }
      ) == false &&
        events.lost[1] == 1,
      "and says so once"
    );
    one.Reconnect();
    Check(
      RunUntil(
        server,
        events,
        {&one},
        nowUs,
        2'000'000u,
        [&] {
      return events.returns == 1;
    }
      ),
      "the player can come back"
    );

    // A burst of Hellos in one instant: past the budget they get nothing.
    CUdpSocket flood;
    Check(flood.Open(kLoopbackAnyPort).has_value(), "a flood socket opens");
    const auto hello = WriteHello();
    for (int i = 0; i < 1000; ++i) {
      (void)flood.SendTo(hello.data(), hello.size(), server.Local());
    }
    server.Wait(20);
    server.Pump(nowUs, events);
    Check(server.Stats().addressLimited > 0u, "a flood of Hellos from one address hits its own limit");
    Check(server.Stats().handshakesLimited == 0u, "before the server's");
    int answers = 0;
    std::array<std::uint8_t, 256> buffer{};
    SEndpoint from;
    while (flood.ReceiveFrom(buffer.data(), buffer.size(), from) >= 0) {
      ++answers;
    }
    Check(answers <= static_cast<int>(CServerLinks::kHandshakeBurstPerAddress), "and most get no answer");
  }

  /**
   * A raw Hello from `socket`; whether a Challenge comes back.
   */
  [[nodiscard]] bool GetsChallenge(
    CServerLinks& server,
    CEvents& events,
    CUdpSocket& socket,
    const std::uint64_t nowUs
  )
  {
    const auto hello = WriteHello();
    (void)socket.SendTo(hello.data(), hello.size(), server.Local());
    std::array<std::uint8_t, 256> buffer{};
    SEndpoint from;
    for (int i = 0; i < 100; ++i) {
      server.Pump(nowUs, events);
      socket.Wait(1);
      if (socket.ReceiveFrom(buffer.data(), buffer.size(), from) == static_cast<int>(kChallengeSize)) {
        return true;
      }
    }
    return false;
  }

  /**
   * Plan WPR.28, WPR.45, WPR.48: several loopback addresses stand for several machines. Linux routes all of 127/8
   * to the machine; macOS's lo0 has only 127.0.0.1 unless aliases are added (#622).
   */
  void AllowlistAndAddressLimits()
  {
    for (const std::uint32_t address : {0x7F000002u, 0x7F000003u, 0x7F000004u}) {
      CUdpSocket check;
      if (auto opened = check.Open(SEndpoint(address, 0u)); !opened) {
        GTEST_SKIP() << "127.0.0." << (address & 0xFFu) << " isn't this machine's (" << opened.error() << ")";
      }
    }
    CServerLinks server;
    Check(server.Open(kLoopbackAnyPort).has_value(), "the server binds");
    server.AddPlayer(1, MakeToken("one"));
    server.AllowAddress(MapIpv4(0x7F000002u)); // 127.0.0.2: the match's player address
    CEvents events;
    std::uint64_t nowUs = 1000u;

    CUdpSocket listed;
    CUdpSocket flood;
    CUdpSocket other;
    Check(listed.Open(SEndpoint{0x7F000002u, 0u}).has_value(), "a socket on the listed address opens");
    Check(flood.Open(SEndpoint{0x7F000003u, 0u}).has_value(), "a flood socket on an unlisted address opens");
    Check(other.Open(SEndpoint{0x7F000004u, 0u}).has_value(), "another unlisted socket opens");

    // Unlisted Hellos share a small budget: past it they get nothing, and nothing is kept for them.
    const auto hello = WriteHello();
    for (int i = 0; i < 1000; ++i) {
      (void)flood.SendTo(hello.data(), hello.size(), server.Local());
    }
    server.Wait(20);
    server.Pump(nowUs, events);
    int answers = 0;
    std::array<std::uint8_t, 256> buffer{};
    SEndpoint from;
    while (flood.ReceiveFrom(buffer.data(), buffer.size(), from) >= 0) {
      ++answers;
    }
    Check(
      answers <= static_cast<int>(CServerLinks::kUnlistedHandshakesPerSecond),
      "an unlisted flood gets at most the unlisted budget"
    );
    Check(server.Stats().unlistedDropped > 0u, "and the rest is dropped");
    Check(server.Stats().handshakesLimited == 0u, "without touching the server's budget");
    Check(GetsChallenge(server, events, listed, nowUs), "the listed address still gets its challenge at once");

    // A player whose address the match didn't know (a VPN) gets in with the token, once the shared budget refills.
    nowUs += 2'000'000u;
    CClientLink vpn(1, MakeToken("one"), server.Local());
    Check(vpn.Open().has_value(), "a client on 127.0.0.1, which isn't listed, opens");
    Check(
      RunUntil(
        server,
        events,
        {&vpn},
        nowUs,
        2'000'000u,
        [&] {
      return vpn.State() == CClientLink::EState::Connected;
    }
      ),
      "it gets in with its token"
    );
    // Its address is now listed: a flood from elsewhere doesn't keep it out when it comes back.
    for (int i = 0; i < 1000; ++i) {
      (void)other.SendTo(hello.data(), hello.size(), server.Local());
    }
    server.Wait(20);
    server.Pump(nowUs, events);
    vpn.Reconnect();
    Check(
      RunUntil(
        server,
        events,
        {&vpn},
        nowUs,
        2'000'000u,
        [&] {
      return vpn.State() == CClientLink::EState::Connected;
    }
      ),
      "and comes back through an unlisted flood"
    );
  }

  /**
   * Plan WP10.13: a message as a view might be, `size` bytes, its content from `seed`.
   */
  [[nodiscard]] std::vector<std::uint8_t> ViewLike(
    const std::size_t size,
    const std::uint32_t seed
  )
  {
    std::vector<std::uint8_t> message(size);
    std::minstd_rand random(seed / 8u); // eight in a row alike, as a beat's views are like the last beat's
    for (std::uint8_t& byte : message) {
      byte = static_cast<std::uint8_t>(random() % 23u);
    }
    message[0] = std::to_underlying(ESeatMessage::View);
    message[size / 2u] = static_cast<std::uint8_t>(seed);
    return message;
  }

  /**
   * Takes what has come for `client` into `got`.
   */
  void TakeAll(
    CClientLink& client,
    std::vector<std::vector<std::uint8_t>>& got
  )
  {
    std::vector<std::uint8_t> message;
    while (client.TakeReliable(message)) {
      got.push_back(message);
    }
  }

  void CompressionOverRealSockets()
  {
    CServerLinks server;
    server.SetCompression(3);
    Check(server.Open(kLoopbackAnyPort).has_value(), "the server binds");
    server.AddPlayer(1, MakeToken("one"));
    server.AddPlayer(2, MakeToken("two"));
    CEvents events;
    std::uint64_t nowUs = 1000u;

    CClientLink one(1, MakeToken("one"), server.Local());
    CClientLink two(2, MakeToken("two"), server.Local());
    two.SetCompressionOffer(false); // as a client from before compression
    Check(one.Open() && two.Open(), "the clients open");
    Check(
      RunUntil(
        server,
        events,
        {&one, &two},
        nowUs,
        2'000'000u,
        [&] {
      return server.Compresses(1) && two.State() == CClientLink::EState::Connected;
    }
      ),
      "the client that offers gets a compressed channel"
    );
    Check(!server.Compresses(2), "the one that doesn't, doesn't");
    Check(server.Stats().compressOffers == 1u, "one offer taken");
    Check(events.messages[1].empty(), "and the offer never reaches the server's owner");

    // Many messages to both, small ones among them, in order.
    std::vector<std::vector<std::uint8_t>> sent;
    for (std::uint32_t i = 0; i < 400u; ++i) {
      sent.push_back(
        i % 9u == 4u ? std::vector<std::uint8_t>{std::to_underlying(ESeatMessage::Beat), 1u, 2u}
                     : ViewLike(1500u + (i % 5u) * 300u, i)
      );
    }
    std::size_t streamBytes = 0;
    for (const std::vector<std::uint8_t>& message : sent) {
      std::size_t inStream = 0;
      Check(server.SendReliable(1, message.data(), message.size(), &inStream), "the server sends to one");
      streamBytes += inStream;
      Check(server.SendReliable(2, message.data(), message.size()), "and to two");
    }
    std::vector<std::vector<std::uint8_t>> gotOne;
    std::vector<std::vector<std::uint8_t>> gotTwo;
    Check(
      RunUntil(
        server,
        events,
        {&one, &two},
        nowUs,
        5'000'000u,
        [&] {
      TakeAll(one, gotOne);
      TakeAll(two, gotTwo);
      return gotOne.size() == sent.size() && gotTwo.size() == sent.size();
    }
      ),
      "everything arrives"
    );
    Check(gotOne == sent, "one gets every message as sent, in order");
    Check(gotTwo == sent, "and so does two");
    const SLinkTraffic toOne = server.TrafficOf(1);
    const SLinkTraffic toTwo = server.TrafficOf(2);
    Check(toOne.messages == sent.size() && toTwo.messages == sent.size(), "the server counts each message");
    Check(toOne.compressedMessages > 300u && toOne.compressedMessages < sent.size(), "the small ones go as they are");
    Check(toOne.streamBytes == streamBytes, "what went into the stream is what SendReliable said");
    Check(toOne.streamBytes * 2u < toOne.messageBytes, "the compressed stream is less than half");
    Check(toTwo.compressedMessages == 0u && toTwo.streamBytes == toTwo.messageBytes, "two's goes as it is");
    Check(toOne.compressorBytes > 0u && toTwo.compressorBytes == 0u, "only one's channel holds a compressor");
    Check(toOne.datagramBytesSent < toTwo.datagramBytesSent, "fewer bytes go to one");
    Check(
      one.CompressionStats().messages == toOne.compressedMessages && one.CompressionStats().failures == 0u,
      "one decoded each compressed message"
    );
    Check(two.CompressionStats().messages == 0u, "two got none");

    // A reconnect: a new channel, a new stream at both ends, and the messages after it decode.
    one.Reconnect();
    Check(
      RunUntil(
        server,
        events,
        {&one, &two},
        nowUs,
        2'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected && server.Compresses(1);
    }
      ),
      "one comes back, compressed again"
    );
    gotOne.clear();
    for (std::size_t i = 0; i < 50u; ++i) {
      Check(server.SendReliable(1, sent[i].data(), sent[i].size()), "the server sends after the return");
    }
    Check(
      RunUntil(
        server,
        events,
        {&one, &two},
        nowUs,
        3'000'000u,
        [&] {
      TakeAll(one, gotOne);
      return gotOne.size() == 50u;
    }
      ),
      "and they arrive"
    );
    Check(std::equal(gotOne.begin(), gotOne.end(), sent.begin()), "as sent");
    Check(one.CompressionStats().failures == 0u, "with nothing that didn't decode");
    Check(
      server.TrafficOf(1).channels == 2u && server.TrafficOf(1).compressedChannels == 2u,
      "two channels, both compressed"
    );
    Check(server.Stats().compressOffers == 2u && server.Stats().compressOffersIgnored == 0u, "one offer each");

    // Removed, the uid's traffic stays for the report.
    server.RemovePlayer(1);
    Check(server.TrafficOf(1).messages == sent.size() + 50u, "a removed player's counts stay");
  }

  void CompressionOffOnTheServer()
  {
    // A server with compression off (or one from before it): the offer is counted and nothing is compressed.
    CServerLinks server;
    Check(server.Open(kLoopbackAnyPort).has_value(), "the server binds");
    server.AddPlayer(1, MakeToken("one"));
    CEvents events;
    std::uint64_t nowUs = 1000u;
    CClientLink one(1, MakeToken("one"), server.Local());
    Check(one.Open().has_value(), "the client opens");
    Check(
      RunUntil(
        server,
        events,
        {&one},
        nowUs,
        2'000'000u,
        [&] {
      return server.Stats().compressOffersIgnored == 1u;
    }
      ),
      "the offer arrives and is set aside"
    );
    Check(!server.Compresses(1), "nothing is compressed");
    const std::vector<std::uint8_t> message = ViewLike(2000u, 1u);
    Check(server.SendReliable(1, message.data(), message.size()), "the server sends");
    std::vector<std::vector<std::uint8_t>> got;
    Check(
      RunUntil(
        server,
        events,
        {&one},
        nowUs,
        2'000'000u,
        [&] {
      TakeAll(one, got);
      return got.size() == 1u;
    }
      ),
      "the client gets it"
    );
    Check(got.size() == 1u && got[0] == message, "as it is");
    Check(events.messages[1].empty(), "and the server's owner never saw the offer");
  }

  /**
   * Issue #160: addresses as text, both ways.
   */
  void AddressTextAndParse()
  {
    const auto roundTrip = [](const char* const text, const char* const expected) {
      IpAddress address{};
      const bool parsed = ParseAddress(text, address);
      EXPECT_TRUE(parsed) << text;
      EXPECT_EQ(parsed ? AddressText(address) : std::string(), expected) << text;
    };
    roundTrip("192.0.2.7", "192.0.2.7");
    roundTrip("::", "::");
    roundTrip("::1", "::1");
    roundTrip("2001:db8::1", "2001:db8::1");
    roundTrip("[2001:db8::1]", "2001:db8::1");
    // RFC 5952: lower case, no leading zeros, the longest run of zero groups as ::, the first of equal runs.
    roundTrip("2001:0DB8:0000:0000:0000:0000:0002:0001", "2001:db8::2:1");
    roundTrip("2001:db8:0:0:1:0:0:1", "2001:db8::1:0:0:1");
    roundTrip("2001:db8:0:1:1:1:1:1", "2001:db8:0:1:1:1:1:1"); // one zero group stays
    roundTrip("1:2:3:4:5:6:7::", "1:2:3:4:5:6:7:0");
    roundTrip("::ffff:192.0.2.1", "192.0.2.1"); // IPv4-mapped is IPv4
    roundTrip("64:ff9b::192.0.2.1", "64:ff9b::c000:201");
    for (const char* const bad :
         {"",
          "1.2.3",
          "1.2.3.256",
          "1:2:3:4:5:6:7:8:9",
          "1::2::3",
          ":::",
          "1:2:3:4:5:6:7:8::",
          ":1::",
          "1::2:",
          "12345::",
          "g::1",
          "fe80::1%eth0",
          "::1.2.3",
          "192.0.2.4::",
          "[::1"}) {
      IpAddress ignored{};
      EXPECT_FALSE(ParseAddress(bad, ignored)) << bad;
    }
    IpAddress v4{};
    ASSERT_TRUE(ParseAddress("203.0.113.9", v4));
    EXPECT_TRUE(IsIpv4(v4));
    EXPECT_EQ(Ipv4Of(v4), 0xCB007109u);
    EXPECT_EQ(AddressPrefix(v4), v4) << "an IPv4 address is its own prefix";
    IpAddress v6{};
    ASSERT_TRUE(ParseAddress("2001:db8:aa:bb:1:2:3:4", v6));
    EXPECT_FALSE(IsIpv4(v6));
    EXPECT_EQ(Ipv4Of(v6), 0u);
    EXPECT_EQ(AddressText(AddressPrefix(v6)), "2001:db8:aa:bb::") << "an IPv6 address's prefix is its /64";
    IpAddress sameNet{};
    ASSERT_TRUE(ParseAddress("2001:db8:aa:bb:ffff::9", sameNet));
    EXPECT_EQ(AddressPrefix(sameNet), AddressPrefix(v6));
    EXPECT_TRUE(IsAnyAddress(IpAddress{}));
    EXPECT_TRUE(IsAnyAddress(MapIpv4(0u)));
    EXPECT_FALSE(IsAnyAddress(v4));
  }

  void EndpointsIpv6()
  {
    SEndpoint endpoint;
    ASSERT_TRUE(ParseEndpoint("[2001:db8::7]:27250", endpoint));
    EXPECT_FALSE(endpoint.IsIpv4());
    EXPECT_EQ(endpoint.port, 27250u);
    EXPECT_EQ(endpoint.Text(), "[2001:db8::7]:27250");
    ASSERT_TRUE(ParseEndpoint("[::]:1", endpoint));
    EXPECT_TRUE(IsAnyAddress(endpoint.address));
    ASSERT_TRUE(ParseEndpoint("[::ffff:192.0.2.7]:80", endpoint));
    EXPECT_TRUE(endpoint.IsIpv4()) << "the mapped form is IPv4";
    EXPECT_EQ(endpoint.Text(), "192.0.2.7:80");
    EXPECT_EQ(endpoint, SEndpoint(0xC0000207u, 80u));
    for (const char* const bad :
         {"2001:db8::7:27250",
          "[2001:db8::7]",
          "[2001:db8::7]:",
          "[2001:db8::7]:0",
          "[2001:db8::7]:70000",
          "[2001:db8::7:27250",
          "2001:db8::7]:27250",
          "[fe80::1%eth0]:27250",
          "[]:80"}) {
      SEndpoint ignored;
      EXPECT_FALSE(ParseEndpoint(bad, ignored)) << bad;
    }
    SEndpointHash hash;
    SEndpoint a;
    SEndpoint b;
    ASSERT_TRUE(ParseEndpoint("[2001:db8::7]:1", a) && ParseEndpoint("[2001:db8::7]:2", b));
    EXPECT_FALSE(a == b);
    EXPECT_NE(hash(a), hash(b));
  }

  /**
   * A host name and port: the text is checked without a lookup; an address resolves to itself, "localhost" through
   * the system's resolver (every system has it), a name under .invalid (RFC 6761) never.
   */
  void NamedEndpoints()
  {
    EXPECT_TRUE(IsEndpointText("games.example.org:27250"));
    EXPECT_TRUE(IsEndpointText("192.0.2.7:27250"));
    EXPECT_TRUE(IsEndpointText("[2001:db8::7]:27250"));
    for (const char* const bad : {"games.example.org", "games.example.org:0", "1.2.3:80", "a_b:80", "a:b:80", ":80"}) {
      EXPECT_FALSE(IsEndpointText(bad)) << bad;
    }
    const auto same = ResolveEndpoint("192.0.2.7:27250");
    ASSERT_TRUE(same) << same.error();
    EXPECT_EQ(*same, SEndpoint(0xC0000207u, 27250u));
    const auto local = ResolveEndpoint("localhost:27250");
    ASSERT_TRUE(local) << local.error();
    EXPECT_EQ(local->port, 27250u);
    EXPECT_TRUE(local->IsIpv4() ? local->Ipv4() == 0x7F000001u : AddressText(local->address) == "::1") << local->Text();
    const auto missing = ResolveEndpoint("no-such-host.invalid:27250");
    ASSERT_FALSE(missing);
    EXPECT_NE(missing.error().find("no-such-host.invalid"), std::string::npos) << missing.error();
    EXPECT_FALSE(ResolveEndpoint("a_b:80"));
  }

  /**
   * A cookie is bound to the whole address and the port: a bit anywhere in them changes it.
   */
  void CookiesBindTheWholeAddress()
  {
    CCookieJar jar;
    ASSERT_TRUE(jar.Init());
    SEndpoint player;
    ASSERT_TRUE(ParseEndpoint("[2001:db8:1:2:3:4:5:6]:4000", player));
    const Cookie cookie = jar.Make(player.Key(), kNow);
    EXPECT_TRUE(jar.Check(cookie, player.Key(), kNow));
    for (std::size_t byte = 0; byte < 16u; ++byte) {
      SEndpoint other = player;
      other.address[byte] ^= 0x01u;
      EXPECT_FALSE(jar.Check(cookie, other.Key(), kNow)) << "address byte " << byte;
    }
    SEndpoint otherPort = player;
    otherPort.port = 4001u;
    EXPECT_FALSE(jar.Check(cookie, otherPort.Key(), kNow));
  }

  /**
   * Two players join `server`, at `serverAt`, and one message each way goes through; what the server saw.
   */
  void JoinAndTalk(
    CServerLinks& server,
    const SEndpoint& serverAt,
    SEndpoint& seenFrom
  )
  {
    server.AddPlayer(1, MakeToken("one"));
    CEvents events;
    std::uint64_t nowUs = 1000u;
    CClientLink one(1, MakeToken("one"), serverAt);
    const auto opened = one.Open();
    ASSERT_TRUE(opened) << opened.error();
    ASSERT_TRUE(RunUntil(
      server,
      events,
      {&one},
      nowUs,
      2'000'000u,
      [&] {
      return one.State() == CClientLink::EState::Connected;
    }
    )) << "the player joins "
       << serverAt.Text();
    const std::uint8_t text[] = {7, 8, 9};
    ASSERT_TRUE(one.SendReliable(text, sizeof(text)));
    ASSERT_TRUE(
      RunUntil(server, events, {&one}, nowUs, 2'000'000u, [&] {
      return events.messages[1].size() == 1u;
    })
    ) << "the server gets its message";
    ASSERT_TRUE(server.SendReliable(1, text, sizeof(text)));
    std::vector<std::uint8_t> got;
    ASSERT_TRUE(
      RunUntil(server, events, {&one}, nowUs, 2'000'000u, [&] {
      return one.TakeReliable(got);
    })
    ) << "and the player gets the server's";
    seenFrom = events.from[1];
  }

  /**
   * Whether this machine speaks IPv6 on its loopback (a container may have it turned off).
   */
  [[nodiscard]] bool HasIpv6Loopback()
  {
    CUdpSocket probe;
    IpAddress loopback{};
    loopback[15] = 1;
    return probe.Open(SEndpoint(loopback, 0u)) && probe.DualStack();
  }

  void OverIpv6Loopback()
  {
    if (!HasIpv6Loopback()) {
      GTEST_SKIP() << "no IPv6 on this machine's loopback";
    }
    IpAddress loopback{};
    loopback[15] = 1;
    CServerLinks server;
    const auto opened = server.Open(SEndpoint(loopback, 0u));
    ASSERT_TRUE(opened) << opened.error();
    SEndpoint from;
    JoinAndTalk(server, SEndpoint(loopback, server.Local().port), from);
    EXPECT_EQ(AddressText(from.address), "::1");
  }

  /**
   * `[::]`: one dual-stack socket takes IPv4 players too, and sees them as IPv4.
   */
  void DualStackTakesIpv4()
  {
    CServerLinks server;
    const auto opened = server.Open(SEndpoint{});
    ASSERT_TRUE(opened) << opened.error();
    SEndpoint from;
    JoinAndTalk(server, SEndpoint(0x7F000001u, server.Local().port), from);
    EXPECT_TRUE(from.IsIpv4()) << from.Text();
    EXPECT_EQ(from.Ipv4(), 0x7F000001u);
  }

  /**
   * The measurements' bug (a server on 0.0.0.0 of a machine with two addresses answered from the wrong one, and no
   * player got in): the server listens on every address, the player sends to 127.0.0.3.
   */
  void AnswersFromTheAddressAsked(
    const SEndpoint& listen
  )
  {
#if SCFA_PLATFORM_WINDOWS
    (void)listen;
    GTEST_SKIP() << "the server answers from the address asked on POSIX only (it runs on Linux)";
#else
    {
      CUdpSocket check;
      if (auto opened = check.Open(SEndpoint(0x7F000003u, 0u)); !opened) {
        GTEST_SKIP() << "127.0.0.3 isn't this machine's (" << opened.error() << ")";
      }
    }
    CServerLinks server;
    const auto opened = server.Open(listen);
    ASSERT_TRUE(opened) << opened.error();
    SEndpoint from;
    JoinAndTalk(server, SEndpoint(0x7F000003u, server.Local().port), from);
#endif
  }
} // namespace

TEST(
  Existing_GameLink,
  HandshakeAgreesOnKeys
)
{
  HandshakeAgreesOnKeys();
}
TEST(
  Existing_GameLink,
  HandshakeRefusals
)
{
  HandshakeRefusals();
}
TEST(
  Existing_GameLink,
  CookiesAndHello
)
{
  CookiesAndHello();
}
TEST(
  Existing_GameLink,
  Endpoints
)
{
  Endpoints();
}
TEST(
  Existing_GameLink,
  OverRealSockets
)
{
  OverRealSockets();
}
TEST(
  Existing_GameLink,
  TimeoutAndRateLimit
)
{
  TimeoutAndRateLimit();
}
TEST(
  Existing_GameLink,
  AllowlistAndAddressLimits
)
{
  AllowlistAndAddressLimits();
}
TEST(
  Existing_GameLink,
  CompressionOverRealSockets
)
{
  CompressionOverRealSockets();
}
TEST(
  Existing_GameLink,
  CompressionOffOnTheServer
)
{
  CompressionOffOnTheServer();
}
TEST(
  GameLinkIpv6,
  AddressTextAndParse
)
{
  AddressTextAndParse();
}
TEST(
  GameLinkIpv6,
  Endpoints
)
{
  EndpointsIpv6();
}
TEST(
  GameLink,
  NamedEndpoints
)
{
  NamedEndpoints();
}
TEST(
  GameLinkIpv6,
  CookiesBindTheWholeAddress
)
{
  CookiesBindTheWholeAddress();
}
TEST(
  GameLinkIpv6,
  OverIpv6Loopback
)
{
  OverIpv6Loopback();
}
TEST(
  GameLinkIpv6,
  DualStackTakesIpv4
)
{
  DualStackTakesIpv4();
}
TEST(
  GameLinkIpv6,
  AnswersFromTheAddressAskedOnIpv4Any
)
{
  AnswersFromTheAddressAsked(SEndpoint(0u, 0u));
}
TEST(
  GameLinkIpv6,
  AnswersFromTheAddressAskedOnDualStackAny
)
{
  AnswersFromTheAddressAsked(SEndpoint{});
}

namespace
{
  /**
   * A home router in miniature, for issue #529's reconnect: the client talks to `front`; what it sends leaves by
   * `back` for the server and the answers come back the same way. `Rebind` gives the home a new outward address (a
   * router restart, a mobile handover): the old one drops what still comes to it. `cut` drops everything both ways.
   */
  struct SMiniNat
  {
    explicit SMiniNat(
      const SEndpoint& serverAt
    )
      : server(serverAt)
    {
      Check(front.Open(kLoopbackAnyPort).has_value(), "the router's inside opens");
      Rebind();
    }

    void Rebind()
    {
      auto next = std::make_unique<CUdpSocket>();
      Check(next->Open(kLoopbackAnyPort).has_value(), "the router's outside opens");
      if (back) {
        old.push_back(std::move(back));
      }
      back = std::move(next);
    }

    void Pump()
    {
      std::array<std::uint8_t, 2048> buffer{};
      SEndpoint from;
      int size = 0;
      while ((size = front.ReceiveFrom(buffer.data(), buffer.size(), from)) >= 0) {
        client = from;
        if (!cut) {
          (void)back->SendTo(buffer.data(), static_cast<std::size_t>(size), server);
        }
      }
      while ((size = back->ReceiveFrom(buffer.data(), buffer.size(), from)) >= 0) {
        if (!cut && from == server && client.port != 0u) {
          (void)front.SendTo(buffer.data(), static_cast<std::size_t>(size), client);
        }
      }
      for (const auto& socket : old) {
        while (socket->ReceiveFrom(buffer.data(), buffer.size(), from) >= 0) {}
      }
    }

    SEndpoint server;
    SEndpoint client{};
    CUdpSocket front;
    std::unique_ptr<CUdpSocket> back;
    std::vector<std::unique_ptr<CUdpSocket>> old;
    bool cut = false;
  };

  /**
   * Runs the server, the router and the client until `done` or `limitUs` of their shared clock; true when done.
   */
  template <class Done>
  [[nodiscard]] bool RunThroughNat(
    CServerLinks& server,
    CEvents& events,
    SMiniNat& nat,
    CClientLink& client,
    std::uint64_t& nowUs,
    const std::uint64_t limitUs,
    Done done
  )
  {
    const std::uint64_t end = nowUs + limitUs;
    while (nowUs < end) {
      server.Pump(nowUs, events);
      nat.Pump();
      client.Pump(nowUs);
      nat.Pump();
      if (done()) {
        return true;
      }
      server.Wait(1);
      nowUs += 2000u;
    }
    return false;
  }

  /**
   * A game that doesn't know a kind of message gets it from its link as any other and passes over it (the default of
   * `CNetworkSimDriver::Take`), so a newer server or host can say more.
   */
  void AnUnknownKindLeavesTheLinkUp()
  {
    CServerLinks server;
    Check(server.Open(kLoopbackAnyPort).has_value(), "the server binds");
    server.AddPlayer(1, MakeToken("one"));
    CEvents events;
    std::uint64_t nowUs = 1000u;
    CClientLink one(1, MakeToken("one"), server.Local());
    Check(one.Open().has_value(), "a client opens");
    std::vector<std::vector<std::uint8_t>> taken;
    const auto pump = [&](const std::size_t messages) {
      return RunUntil(server, events, {&one}, nowUs, 2'000'000u, [&] {
        std::vector<std::uint8_t> message;
        while (one.TakeReliable(message)) {
          taken.push_back(std::move(message));
          Check(one.ReadySession() == 0u, "over the first session");
        }
        return one.State() == CClientLink::EState::Connected && taken.size() >= messages;
      });
    };
    Check(pump(0u), "joins");
    constexpr std::uint8_t kUnknown = 0xF0u;
    const std::vector<std::vector<std::uint8_t>> sent = {
      {static_cast<std::uint8_t>(ESeatMessage::Beat), 1u},
      {kUnknown, 1u, 2u, 3u},
      {static_cast<std::uint8_t>(ESeatMessage::OrdersIn), 5u},
      {static_cast<std::uint8_t>(ESeatMessage::Beat), 2u},
    };
    for (const std::vector<std::uint8_t>& message : sent) {
      Check(server.SendReliable(1, message.data(), message.size()), "the server says it");
    }
    Check(pump(sent.size()) && taken == sent, "what comes after an unknown kind still comes, in order");
    Check(one.State() == CClientLink::EState::Connected && one.Reconnects() == 0u, "over the same link");
  }

  void ReconnectsAfterALoss()
  {
    ChannelConfig quick;
    quick.timeoutUs = 200'000u;
    CServerLinks server(quick);
    Check(server.Open(kLoopbackAnyPort).has_value(), "the server binds");
    server.AddPlayer(1, MakeToken("one"));
    CEvents events;
    std::uint64_t nowUs = 1000u;

    CClientLink one(1, MakeToken("one"), server.Local(), quick);
    one.SetReconnectWindow(2'000'000u);
    Check(one.Open().has_value(), "a client opens");
    Check(
      RunUntil(
        server,
        events,
        {&one},
        nowUs,
        2'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected;
    }
      ),
      "joins"
    );
    const std::uint8_t before[] = {0x41u};
    Check(!one.SendReliableIn(1u, before, sizeof(before)), "nothing goes to a session that isn't there yet");
    Check(one.SendReliableIn(0u, before, sizeof(before)), "a message on the first channel");
    // The server stops (a cut, from the client's side): the client's channel times out and it starts again at once.
    for (int step = 0; step < 200 && one.Reconnects() == 0u; ++step) {
      one.Pump(nowUs);
      server.Wait(1);
      nowUs += 2000u;
    }
    Check(one.Reconnects() == 1u && !one.LastReconnectForAddress(), "a lost channel starts a new session by itself");
    Check(one.State() == CClientLink::EState::Connecting, "and is connecting, not lost");
    Check(one.ReconnectingSinceUs() != 0u, "since the loss");
    Check(
      one.SinceLastReceivedUs(nowUs) >= 200'000u, "the server stays quiet meanwhile (issue #190 counts across channels)"
    );
    const std::uint8_t held[] = {0x42u, 7u};
    Check(!one.SendReliableIn(0u, held, sizeof(held)), "a message for the old session isn't taken (issue #721)");
    Check(!one.SendReliableIn(1u, held, sizeof(held)), "nor one for the new session, before it is up");
    Check(one.SendReliable(held, sizeof(held)), "what is sent meanwhile is taken");
    Check(one.ReliableSendsAtLoss() == 1u && one.ReliableSends() == 2u, "the sends are counted: one before the loss");
    Check(
      RunUntil(
        server,
        events,
        {&one},
        nowUs,
        2'000'000u,
        [&] {
      return !events.messages[1].empty() &&
        events.messages[1].back() == std::vector<std::uint8_t>(held, held + sizeof(held));
    }
      ),
      "and reaches the server once the new session is up"
    );
    Check(events.returns == 1, "the server sees the player come back");
    Check(one.State() == CClientLink::EState::Connected && one.ReconnectingSinceUs() == 0u, "connected again");
    Check(events.messages[1].back() == std::vector<std::uint8_t>(held, held + sizeof(held)), "the same message");
  }

  void GivesUpAfterTheWindow()
  {
    ChannelConfig quick;
    quick.timeoutUs = 200'000u;
    CServerLinks server(quick);
    Check(server.Open(kLoopbackAnyPort).has_value(), "the server binds");
    server.AddPlayer(1, MakeToken("one"));
    CEvents events;
    std::uint64_t nowUs = 1000u;

    CClientLink one(1, MakeToken("one"), server.Local(), quick);
    one.SetReconnectWindow(600'000u);
    Check(one.Open().has_value(), "a client opens");
    Check(
      RunUntil(
        server,
        events,
        {&one},
        nowUs,
        2'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected;
    }
      ),
      "joins"
    );
    // The server is gone for good: tries for the window, then lost, and stays lost.
    for (int step = 0; step < 1000 && one.State() != CClientLink::EState::Lost; ++step) {
      one.Pump(nowUs);
      server.Wait(1);
      nowUs += 2000u;
    }
    Check(one.State() == CClientLink::EState::Lost, "lost once the window passed");
    const std::uint8_t late[] = {1u};
    Check(!one.SendReliable(late, sizeof(late)), "and takes nothing more");
    for (int step = 0; step < 100; ++step) {
      one.Pump(nowUs);
      nowUs += 2000u;
    }
    Check(one.State() == CClientLink::EState::Lost && one.Reconnects() == 1u, "no new try after it");
  }

  void MovesToAnotherServerAndGivesUpWhenBothAreGone()
  {
    ChannelConfig quick;
    quick.timeoutUs = 200'000u;
    CServerLinks first(quick);
    CServerLinks second(quick);
    Check(first.Open(kLoopbackAnyPort).has_value(), "the first server binds");
    Check(second.Open(kLoopbackAnyPort).has_value(), "the second server binds");
    first.AddPlayer(1, MakeToken("one"));
    second.AddPlayer(1, MakeToken("one"));
    CEvents events;
    std::uint64_t nowUs = 1000u;

    CClientLink one(1, MakeToken("one"), first.Local(), quick);
    one.SetReconnectWindow(600'000u);
    Check(one.Open().has_value(), "a client opens");
    Check(
      RunUntil(
        first,
        events,
        {&one},
        nowUs,
        2'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected;
    }
      ),
      "joins the first"
    );
    // The first server falls silent and the client is moved: it has a session with the second.
    one.MoveTo(second.Local(), nowUs);
    Check(
      RunUntil(
        second,
        events,
        {&one},
        nowUs,
        2'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected;
    }
      ),
      "joins the second"
    );
    // Now neither answers: moved from one to the other again and again, the link is lost once the window from the
    // first loss has passed, and a later move doesn't bring it back.
    const std::uint32_t before = one.Reconnects();
    bool toFirst = true;
    for (int step = 0; step < 1000 && one.State() != CClientLink::EState::Lost; ++step) {
      if (step % 50 == 0) {
        one.MoveTo(toFirst ? first.Local() : second.Local(), nowUs);
        toFirst = !toFirst;
      }
      one.Pump(nowUs);
      nowUs += 2000u;
    }
    Check(one.State() == CClientLink::EState::Lost, "lost once the window passed, whichever server it was on");
    Check(one.Reconnects() > before + 1u, "it was moved more than once before that");
    const std::uint32_t atLoss = one.Reconnects();
    one.MoveTo(first.Local(), nowUs);
    for (int step = 0; step < 100; ++step) {
      one.Pump(nowUs);
      nowUs += 2000u;
    }
    Check(one.State() == CClientLink::EState::Lost && one.Reconnects() == atLoss, "no move after it");
  }

  /**
   * The link's own thread read its time just before the game's thread moved the link, and pumps just after it.
   */
  void AMoveOutlivesAPumpWithAnOlderTime()
  {
    CServerLinks first;
    CServerLinks second;
    Check(first.Open(kLoopbackAnyPort).has_value(), "the first server binds");
    Check(second.Open(kLoopbackAnyPort).has_value(), "the second server binds");
    first.AddPlayer(1, MakeToken("one"));
    second.AddPlayer(1, MakeToken("one"));
    CEvents events;
    std::uint64_t nowUs = 1000u;

    CClientLink one(1, MakeToken("one"), first.Local());
    one.SetReconnectWindow(60'000'000u);
    Check(one.Open().has_value(), "a client opens");
    const auto joined = [&one] {
      return one.State() == CClientLink::EState::Connected;
    };
    Check(RunUntil(first, events, {&one}, nowUs, 2'000'000u, joined), "joins the first");
    one.MoveTo(second.Local(), nowUs + 50u);
    one.Pump(nowUs);
    Check(one.State() == CClientLink::EState::Connecting, "the move isn't given up at once");
    Check(RunUntil(second, events, {&one}, nowUs, 2'000'000u, joined), "joins the second");
  }

  void ReconnectsAfterAnAddressChange()
  {
    CServerLinks server; // the usual 10 s timeout on both ends: the change is found well before it
    Check(server.Open(kLoopbackAnyPort).has_value(), "the server binds");
    server.AddPlayer(1, MakeToken("one"));
    CEvents events;
    std::uint64_t nowUs = 1000u;
    SMiniNat nat(server.Local());

    CClientLink one(1, MakeToken("one"), nat.front.Local());
    one.SetReconnectWindow(60'000'000u);
    Check(one.Open().has_value(), "a client opens");
    Check(
      RunThroughNat(
        server,
        events,
        nat,
        one,
        nowUs,
        2'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected;
    }
      ),
      "joins through the router"
    );
    const SEndpoint before = events.from[1];
    nat.Rebind();
    const std::uint64_t changedAt = nowUs;
    Check(
      RunThroughNat(
        server,
        events,
        nat,
        one,
        nowUs,
        6'000'000u,
        [&] {
      return events.returns == 1;
    }
      ),
      "the server sees the player come back from the new address"
    );
    Check(one.Reconnects() == 1u && one.LastReconnectForAddress(), "found by the server's answer, not the timeout");
    Check(nowUs - changedAt < 4'000'000u, "within 2 s of silence, the grace and a handshake");
    Check(!(events.from[1] == before), "from the new address");
    Check(
      RunThroughNat(
        server,
        events,
        nat,
        one,
        nowUs,
        1'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected;
    }
      ),
      "connected again"
    );
  }

  void ACutIsNoAddressChange()
  {
    CServerLinks server;
    Check(server.Open(kLoopbackAnyPort).has_value(), "the server binds");
    server.AddPlayer(1, MakeToken("one"));
    CEvents events;
    std::uint64_t nowUs = 1000u;
    SMiniNat nat(server.Local());

    CClientLink one(1, MakeToken("one"), nat.front.Local());
    one.SetReconnectWindow(60'000'000u);
    Check(one.Open().has_value(), "a client opens");
    Check(
      RunThroughNat(
        server,
        events,
        nat,
        one,
        nowUs,
        2'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected;
    }
      ),
      "joins through the router"
    );
    // 3 s with nothing through either way, then the line is back: the same session goes on.
    nat.cut = true;
    (void)RunThroughNat(server, events, nat, one, nowUs, 3'000'000u, [] {
      return false;
    });
    nat.cut = false;
    (void)RunThroughNat(server, events, nat, one, nowUs, 3'000'000u, [] {
      return false;
    });
    Check(one.Reconnects() == 0u, "a cut that ends is not taken for a new address");
    Check(events.returns == 0 && one.State() == CClientLink::EState::Connected, "the session goes on");
  }
} // namespace

TEST(
  GameLinkReconnect,
  AnUnknownKindLeavesTheLinkUp
)
{
  AnUnknownKindLeavesTheLinkUp();
}
TEST(
  GameLinkReconnect,
  ReconnectsAfterALoss
)
{
  ReconnectsAfterALoss();
}
TEST(
  GameLinkReconnect,
  GivesUpAfterTheWindow
)
{
  GivesUpAfterTheWindow();
}
TEST(
  GameLinkReconnect,
  MovesToAnotherServerAndGivesUpWhenBothAreGone
)
{
  MovesToAnotherServerAndGivesUpWhenBothAreGone();
}

TEST(
  GameLinkReconnect,
  AMoveOutlivesAPumpWithAnOlderTime
)
{
  AMoveOutlivesAPumpWithAnOlderTime();
}
TEST(
  GameLinkReconnect,
  ReconnectsAfterAnAddressChange
)
{
  ReconnectsAfterAnAddressChange();
}
TEST(
  GameLinkReconnect,
  ACutIsNoAddressChange
)
{
  ACutIsNoAddressChange();
}

namespace
{
  [[nodiscard]] std::uint64_t SteadyUs()
  {
    return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()
    );
  }

  void PumpsOnItsOwnThread()
  {
    // The server's clock runs up to twice as fast as the client thread's real one: its timeout leaves room for that.
    ChannelConfig quick;
    quick.timeoutUs = 1'500'000u;
    CServerLinks server(quick);
    Check(server.Open(kLoopbackAnyPort).has_value(), "the server binds");
    server.AddPlayer(1, MakeToken("one"));
    CEvents events;
    std::uint64_t nowUs = 1000u;

    CClientLink one(1, MakeToken("one"), server.Local());
    Check(one.Open().has_value(), "a client opens");
    one.StartPumpThread(SteadyUs, 200'000u, {});
    // The caller never pumps: the thread connects, takes what comes and answers.
    Check(
      RunUntil(
        server,
        events,
        {},
        nowUs,
        2'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected;
    }
      ),
      "connects with nobody else pumping"
    );
    const std::uint8_t hello[] = {9u, 8u, 7u};
    Check(server.SendReliable(1, hello, sizeof(hello)), "the server sends");
    std::vector<std::uint8_t> got;
    Check(
      RunUntil(
        server,
        events,
        {},
        nowUs,
        2'000'000u,
        [&] {
      return one.TakeReliable(got);
    }
      ),
      "and the message is there to take"
    );
    Check(got == std::vector<std::uint8_t>(hello, hello + sizeof(hello)), "the same message");
    // Longer than the channel's timeout with nobody pumping: the thread's keepalives hold the link.
    (void)RunUntil(server, events, {}, nowUs, 2'500'000u, [] {
      return false;
    });
    Check(events.lost[1] == 0 && one.State() == CClientLink::EState::Connected, "kept up by the thread alone");

    // Once its owner has pumped and then stops for longer than the limit, the thread lets the link go quiet.
    one.Pump(SteadyUs());
    Check(
      RunUntil(
        server,
        events,
        {},
        nowUs,
        6'000'000u,
        [&] {
      return events.lost[1] == 1;
    }
      ),
      "a silent owner past the limit: the server sees the player gone"
    );
    one.StopPumpThread();
  }

  /**
   * Issue #717: a view's lateness is measured where the link reads it, so each message keeps when that was and how long
   * the socket had gone unread before it.
   */
  void MessagesKeepWhenTheLinkReadThem()
  {
    CServerLinks server;
    Check(server.Open(kLoopbackAnyPort).has_value(), "the server binds");
    server.AddPlayer(1, MakeToken("one"));
    CEvents events;
    std::uint64_t nowUs = 1000u;
    CClientLink one(1, MakeToken("one"), server.Local());
    Check(one.Open().has_value(), "a client opens");
    Check(
      RunUntil(
        server,
        events,
        {&one},
        nowUs,
        2'000'000u,
        [&] {
      return one.State() == CClientLink::EState::Connected;
    }
      ),
      "connects"
    );
    // Two messages come while the client doesn't read its link for 300 ms: both are read at its next pass, after that
    // gap.
    const std::uint8_t first[] = {9u, 1u};
    const std::uint8_t second[] = {9u, 2u};
    Check(server.SendReliable(1, first, sizeof(first)), "the server sends");
    Check(server.SendReliable(1, second, sizeof(second)), "and again");
    (void)RunUntil(server, events, {}, nowUs, 300'000u, [] {
      return false;
    });
    one.Pump(nowUs);
    const std::uint64_t readAtUs = nowUs;
    // The caller takes them later still, with the link read in the meantime.
    (void)RunUntil(server, events, {&one}, nowUs, 100'000u, [] {
      return false;
    });
    std::vector<std::uint8_t> got;
    for (int i = 0; i < 2; ++i) {
      Check(one.TakeReliable(got), "a message is there");
      EXPECT_EQ(one.ReadyAtUs(), readAtUs);
      EXPECT_GE(one.ReadyGapUs(), 300'000u);
    }
    // Read every 2 ms, a message has no gap before it worth the name.
    const std::uint8_t third[] = {9u, 3u};
    Check(server.SendReliable(1, third, sizeof(third)), "a third");
    Check(
      RunUntil(
        server,
        events,
        {&one},
        nowUs,
        2'000'000u,
        [&] {
      return one.TakeReliable(got);
    }
      ),
      "comes"
    );
    EXPECT_EQ(one.ReadyAtUs(), nowUs);
    EXPECT_LE(one.ReadyGapUs(), 2'000u);
  }
} // namespace

TEST(
  GameLink,
  MessagesKeepWhenTheLinkReadThem
)
{
  MessagesKeepWhenTheLinkReadThem();
}

TEST(
  GameLinkReconnect,
  PumpsOnItsOwnThread
)
{
  PumpsOnItsOwnThread();
}
