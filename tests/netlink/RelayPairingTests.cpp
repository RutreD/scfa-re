// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Our relayed-candidate pairing rule: a relayed candidate on a public address is not paired with a remote address the
// internet doesn't route to (private, shared, loopback, link-local, unspecified, special-purpose, multicast, reserved),
// since coturn deletes the whole allocation when its send to an address it can't route fails. The rule is ours, carried
// as dependencies/patches/libjuice_scfa_skip_private_relay_pairs.patch because the pairing happens inside
// libjuice. Addresses are built from their bytes: the repository takes no LAN address as a dotted literal.
#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>

#include <gtest/gtest.h>

/**
 * The rule's two C functions, which our patch adds to libjuice's src/addr.c (src/addr.h isn't a public header).
 */
extern "C" bool addr_is_private(const sockaddr* sa);
extern "C" bool addr_relay_can_reach(const sockaddr* relayed, const sockaddr* remote);
/**
 * RelayPairingProbe.c: the pairs libjuice itself makes from a relayed candidate.
 */
extern "C" int scfa_relay_pairing_probe(
  const char* relayed_host,
  const char* relayed_port,
  const char* remote_sdp,
  int relayed_first,
  const char* prflx_host,
  const char* prflx_port,
  char* out,
  std::size_t out_size
);

namespace
{
  sockaddr_storage V4(
    const std::uint8_t a,
    const std::uint8_t b,
    const std::uint8_t c,
    const std::uint8_t d
  )
  {
    sockaddr_storage ss{};
    auto* sin = reinterpret_cast<sockaddr_in*>(&ss);
    sin->sin_family = AF_INET;
    sin->sin_port = htons(3478);
    const std::uint8_t bytes[4] = {a, b, c, d};
    std::memcpy(&sin->sin_addr, bytes, sizeof(bytes));
    return ss;
  }

  sockaddr_storage V6(
    const std::initializer_list<std::uint8_t> leading,
    const std::initializer_list<std::uint8_t> trailing = {}
  )
  {
    sockaddr_storage ss{};
    auto* sin6 = reinterpret_cast<sockaddr_in6*>(&ss);
    sin6->sin6_family = AF_INET6;
    sin6->sin6_port = htons(3478);
    std::uint8_t bytes[16] = {};
    std::size_t i = 0;
    for (const std::uint8_t b : leading) {
      bytes[i++] = b;
    }
    i = 16 - trailing.size();
    for (const std::uint8_t b : trailing) {
      bytes[i++] = b;
    }
    std::memcpy(&sin6->sin6_addr, bytes, sizeof(bytes));
    return ss;
  }

  /**
   * ::ffff:a.b.c.d
   */
  sockaddr_storage V4Mapped(
    const std::uint8_t a,
    const std::uint8_t b,
    const std::uint8_t c,
    const std::uint8_t d
  )
  {
    return V6({}, {0xFF, 0xFF, a, b, c, d});
  }

  const sockaddr* Sa(
    const sockaddr_storage& ss
  )
  {
    return reinterpret_cast<const sockaddr*>(&ss);
  }

  bool Pairs(
    const sockaddr_storage& relayed,
    const sockaddr_storage& remote
  )
  {
    return addr_relay_can_reach(Sa(relayed), Sa(remote));
  }
} // namespace

TEST(
  RelayPairing,
  PrivateRangesAndTheirEdges
)
{
  for (const sockaddr_storage& ss :
       {V4(10, 0, 0, 5),
        V4(10, 255, 255, 255),
        V4(172, 16, 0, 1),
        V4(172, 31, 255, 254),
        V4(192, 168, 1, 100),
        V4(100, 64, 0, 1),
        V4(100, 127, 255, 254),
        V4(127, 0, 0, 1),
        V4(169, 254, 10, 20),
        V4(0, 0, 0, 0),
        V4(0, 1, 2, 3),
        V4(192, 0, 0, 8),
        V4(198, 18, 0, 1),
        V4(198, 19, 255, 255),
        V4(224, 0, 0, 1),
        V4(239, 255, 255, 250),
        V4(240, 0, 0, 1),
        V4(255, 255, 255, 255),
        V6({0xFD, 0x00}, {0x01}),
        V6({0xFC, 0x00}, {0x01}),
        V6({0xFE, 0x80}, {0x01}),
        V6({0xFE, 0xBF}, {0x01}),
        V6({0xFE, 0xC0}, {0x01}),
        V6({0xFE, 0xFF}, {0x01}),
        V6({0xFF, 0x02}, {0x01}),
        V6({}, {0x01}),
        V6({}),
        V4Mapped(192, 168, 1, 100),
        V4Mapped(127, 0, 0, 1)}) {
    EXPECT_TRUE(addr_is_private(Sa(ss)));
  }
  // Just outside each range, and the documentation ranges, which stand for public addresses here.
  for (const sockaddr_storage& ss :
       {V4(11, 0, 0, 1),
        V4(172, 15, 255, 255),
        V4(172, 32, 0, 1),
        V4(192, 169, 0, 1),
        V4(100, 63, 255, 255),
        V4(100, 128, 0, 1),
        V4(1, 0, 0, 1),
        V4(192, 0, 1, 1),
        V4(198, 17, 255, 255),
        V4(198, 20, 0, 1),
        V4(223, 255, 255, 255),
        V4(203, 0, 113, 10),
        V4(198, 51, 100, 7),
        V6({0x20, 0x01, 0x0D, 0xB8}, {0x01}),
        V6({0xFE, 0x00}, {0x01}),
        V6({0xFE, 0x7F}, {0x01}), // just below fe80::/10; fe80 to feff is link-local or site-local
        V4Mapped(203, 0, 113, 10)}) {
    EXPECT_FALSE(addr_is_private(Sa(ss)));
  }
}

TEST(
  RelayPairing,
  PublicRelaySkipsPrivateRemotes
)
{
  const sockaddr_storage relay = V4(203, 0, 113, 10);
  EXPECT_TRUE(Pairs(relay, V4(198, 51, 100, 7)));   // the peer's server-reflexive or relayed address
  EXPECT_FALSE(Pairs(relay, V4(192, 168, 1, 100))); // the peer's LAN host candidate
  EXPECT_FALSE(Pairs(relay, V4(10, 0, 0, 5)));
  EXPECT_FALSE(Pairs(relay, V4(172, 20, 0, 3)));
  EXPECT_FALSE(Pairs(relay, V4(100, 64, 0, 1))); // carrier-grade NAT, or a VPN in that range
  EXPECT_FALSE(Pairs(relay, V4(127, 0, 0, 1)));
  EXPECT_FALSE(Pairs(relay, V4(169, 254, 10, 20)));

  const sockaddr_storage relay6 = V6({0x20, 0x01, 0x0D, 0xB8}, {0x01});
  EXPECT_TRUE(Pairs(relay6, V6({0x20, 0x01, 0x0D, 0xB8}, {0x02})));
  EXPECT_FALSE(Pairs(relay6, V6({0xFD, 0x00}, {0x01})));
  EXPECT_FALSE(Pairs(relay6, V6({0xFE, 0x80}, {0x01})));
  EXPECT_FALSE(Pairs(relay6, V6({}, {0x01})));
  EXPECT_FALSE(Pairs(relay6, V4Mapped(192, 168, 1, 100)));
  EXPECT_TRUE(Pairs(relay6, V4Mapped(203, 0, 113, 20)));
}

TEST(
  RelayPairing,
  PrivateRelayPairsWithEverything
)
{
  // A TURN server on the LAN or on loopback (the tests' own) reaches private addresses.
  for (const sockaddr_storage& relay : {V4(127, 0, 0, 1), V4(192, 168, 1, 2), V4(10, 1, 2, 3)}) {
    EXPECT_TRUE(Pairs(relay, V4(192, 168, 1, 100)));
    EXPECT_TRUE(Pairs(relay, V4(127, 0, 0, 1)));
    EXPECT_TRUE(Pairs(relay, V4(198, 51, 100, 7)));
  }
  EXPECT_TRUE(Pairs(V6({0xFD, 0x00}, {0x02}), V6({0xFD, 0x00}, {0x01})));
}

TEST(
  RelayPairing,
  FamiliesNeverMix
)
{
  EXPECT_FALSE(Pairs(V4(203, 0, 113, 10), V6({0x20, 0x01, 0x0D, 0xB8}, {0x01})));
  EXPECT_FALSE(Pairs(V6({0x20, 0x01, 0x0D, 0xB8}, {0x01}), V4(198, 51, 100, 7)));
  EXPECT_FALSE(Pairs(V4(127, 0, 0, 1), V6({}, {0x01})));
}

namespace
{
  std::string Dotted(
    const std::uint8_t a,
    const std::uint8_t b,
    const std::uint8_t c,
    const std::uint8_t d
  )
  {
    return std::to_string(a) + "." + std::to_string(b) + "." + std::to_string(c) + "." + std::to_string(d);
  }

  /**
   * A remote description with a LAN host candidate, a loopback host candidate and a public server-reflexive one.
   */
  std::string RemoteSdp(
    const std::string& lan
  )
  {
    return "a=ice-ufrag:rmte\r\na=ice-pwd:0123456789abcdefghijkl\r\n"
           "a=candidate:1 1 UDP 2122317823 " +
      lan +
      " 6001 typ host\r\n"
      "a=candidate:2 1 UDP 2122317567 127.0.0.1 6002 typ host\r\n"
      "a=candidate:3 1 UDP 1686052607 198.51.100.7 6003 typ srflx raddr 0.0.0.0 rport 0\r\n";
  }

  std::string ProbePairs(
    const char* relayedHost,
    const std::string& sdp,
    const bool relayedFirst,
    int& count,
    const std::string& prflx = {}
  )
  {
    char out[1024] = {};
    count = scfa_relay_pairing_probe(
      relayedHost,
      "5000",
      sdp.c_str(),
      relayedFirst ? 1 : 0,
      prflx.empty() ? nullptr : prflx.c_str(),
      "6004",
      out,
      sizeof(out)
    );
    return out;
  }
} // namespace

// libjuice's two pairing sites, through its own code: a relayed candidate that arrives after the remote description
// (agent_add_local_relayed_candidate) and one that was there before it (agent_add_candidate_pairs_for_remote).
TEST(
  RelayPairing,
  LibjuicePairsPublicRelayOnlyWithPublicRemotes
)
{
  const std::string lan = Dotted(192, 168, 1, 100);
  for (const bool relayedFirst : {false, true}) {
    int count = 0;
    const std::string pairs = ProbePairs("203.0.113.10", RemoteSdp(lan), relayedFirst, count);
    EXPECT_EQ(count, 1) << "relayed first: " << relayedFirst << "\n" << pairs;
    EXPECT_EQ(pairs, "198.51.100.7:6003\n") << "relayed first: " << relayedFirst;
  }
}

TEST(
  RelayPairing,
  LibjuicePairsPrivateRelayWithEveryRemote
)
{
  const std::string lan = Dotted(192, 168, 1, 100);
  for (const bool relayedFirst : {false, true}) {
    int count = 0;
    const std::string pairs = ProbePairs("127.0.0.1", RemoteSdp(lan), relayedFirst, count);
    EXPECT_EQ(count, 3) << "relayed first: " << relayedFirst << "\n" << pairs;
    EXPECT_NE(pairs.find(lan + ":6001\n"), std::string::npos) << pairs;
    EXPECT_NE(pairs.find("127.0.0.1:6002\n"), std::string::npos) << pairs;
    EXPECT_NE(pairs.find("198.51.100.7:6003\n"), std::string::npos) << pairs;
  }
}

/**
 * The third way in: a check from the peer arrives from an address not in its description, and libjuice adds it as a
 * peer-reflexive candidate (agent_dispatch_stun, agent_add_remote_reflexive_candidate). Two players on one LAN see each
 * other's LAN address this way.
 */
TEST(
  RelayPairing,
  LibjuicePairsPeerReflexiveByTheSameRule
)
{
  const std::string lan = Dotted(192, 168, 1, 100);
  const std::string otherLan = Dotted(192, 168, 1, 50);
  int count = 0;
  std::string pairs = ProbePairs("203.0.113.10", RemoteSdp(lan), false, count, otherLan);
  EXPECT_EQ(count, 1) << pairs;
  EXPECT_EQ(pairs, "198.51.100.7:6003\n");

  pairs = ProbePairs("203.0.113.10", RemoteSdp(lan), false, count, "198.51.100.8");
  EXPECT_EQ(count, 2) << pairs;
  EXPECT_NE(pairs.find("198.51.100.8:6004\n"), std::string::npos) << pairs;

  pairs = ProbePairs("127.0.0.1", RemoteSdp(lan), false, count, otherLan);
  EXPECT_EQ(count, 4) << pairs;
  EXPECT_NE(pairs.find(otherLan + ":6004\n"), std::string::npos) << pairs;
}
