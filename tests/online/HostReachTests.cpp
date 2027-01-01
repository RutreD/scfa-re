// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Whether other players can reach a server game the player hosts (src/online/HostReach.h, issue #802): the STUN
// Binding messages against RFC 5769's test vectors, the address kinds, and what the listing and the player are told
// for each answer of the router and the STUN servers.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <expected>
#include <string>
#include <thread>
#include <vector>

#include "online/HostReach.h"
#include "online/SeatMeeting.h"
#include "online/PortMapping.h"
#include "remote/net/UdpSocket.h"

namespace
{
  using namespace scfa::online;
  using scfa::remote::net::ParseStunBindingResponse;
  using scfa::remote::net::StunBindingRequest;
  using scfa::remote::net::StunTransactionId;

  constexpr StunTransactionId kVectorId{0xb7, 0xe7, 0xa7, 0x01, 0xbc, 0x34, 0xd6, 0x86, 0xfa, 0x87, 0xdf, 0xae};

  /**
   * RFC 5769 2.2: a Binding Response with XOR-MAPPED-ADDRESS 192.0.2.1:32853.
   */
  const std::vector<std::uint8_t> kIpv4Response{
    0x01, 0x01, 0x00, 0x3c, 0x21, 0x12, 0xa4, 0x42, 0xb7, 0xe7, 0xa7, 0x01, 0xbc, 0x34, 0xd6, 0x86,
    0xfa, 0x87, 0xdf, 0xae, 0x80, 0x22, 0x00, 0x0b, 0x74, 0x65, 0x73, 0x74, 0x20, 0x76, 0x65, 0x63,
    0x74, 0x6f, 0x72, 0x20, 0x00, 0x20, 0x00, 0x08, 0x00, 0x01, 0xa1, 0x47, 0xe1, 0x12, 0xa6, 0x43,
    0x00, 0x08, 0x00, 0x14, 0x2b, 0x91, 0xf5, 0x99, 0xfd, 0x9e, 0x90, 0xc3, 0x8c, 0x74, 0x89, 0xf9,
    0x2a, 0xf9, 0xba, 0x53, 0xf0, 0x6b, 0xe7, 0xd7, 0x80, 0x28, 0x00, 0x04, 0xc0, 0x7d, 0x4c, 0x96,
  };

  /**
   * RFC 5769 2.3: the same with XOR-MAPPED-ADDRESS [2001:db8:1234:5678:11:2233:4455:6677]:32853.
   */
  const std::vector<std::uint8_t> kIpv6Response{
    0x01, 0x01, 0x00, 0x48, 0x21, 0x12, 0xa4, 0x42, 0xb7, 0xe7, 0xa7, 0x01, 0xbc, 0x34, 0xd6, 0x86, 0xfa, 0x87, 0xdf,
    0xae, 0x80, 0x22, 0x00, 0x0b, 0x74, 0x65, 0x73, 0x74, 0x20, 0x76, 0x65, 0x63, 0x74, 0x6f, 0x72, 0x20, 0x00, 0x20,
    0x00, 0x14, 0x00, 0x02, 0xa1, 0x47, 0x01, 0x13, 0xa9, 0xfa, 0xa5, 0xd3, 0xf1, 0x79, 0xbc, 0x25, 0xf4, 0xb5, 0xbe,
    0xd2, 0xb9, 0xd9, 0x00, 0x08, 0x00, 0x14, 0xa3, 0x82, 0x95, 0x4e, 0x4b, 0xe6, 0x7b, 0xf1, 0x17, 0x84, 0xc9, 0x7c,
    0x82, 0x92, 0xc2, 0x75, 0xbf, 0xe3, 0xed, 0x41, 0x80, 0x28, 0x00, 0x04, 0xc8, 0xfb, 0x0b, 0x4c,
  };

  /**
   * a.b.c.d, made from its parts: private and shared address ranges, which the classification needs.
   */
  std::string Ip(
    const int a,
    const int b,
    const int c,
    const int d
  )
  {
    return std::to_string(a) + "." + std::to_string(b) + "." + std::to_string(c) + "." + std::to_string(d);
  }

  SStunAnswer Answered(
    const std::string& host,
    const std::uint16_t port
  )
  {
    SStunAnswer answer;
    answer.server = "stun.example:3478";
    answer.answered = true;
    answer.mapped.host = host;
    answer.mapped.port = port;
    return answer;
  }

  SPortMappingResult Forwarded(
    const std::string& outside,
    const std::uint16_t port
  )
  {
    return SPortMappingResult{EPortMapping::Mapped, "UPnP", outside, port};
  }
} // namespace

TEST(
  HostReach,
  BindingRequestIsAHeaderWithTheCookieAndTheId
)
{
  const auto request = StunBindingRequest(kVectorId);
  ASSERT_EQ(request.size(), 20u);
  EXPECT_EQ(request[0], 0x00);
  EXPECT_EQ(request[1], 0x01);
  EXPECT_EQ(request[2], 0x00) << "no attributes";
  EXPECT_EQ(request[3], 0x00);
  EXPECT_EQ(request[4], 0x21);
  EXPECT_EQ(request[5], 0x12);
  EXPECT_EQ(request[6], 0xa4);
  EXPECT_EQ(request[7], 0x42);
  EXPECT_TRUE(std::equal(kVectorId.begin(), kVectorId.end(), request.begin() + 8));
}

TEST(
  HostReach,
  ReadsTheMappedAddressOfTheRfcVectors
)
{
  const auto v4 = ParseStunBindingResponse(kIpv4Response, kVectorId);
  ASSERT_TRUE(v4.has_value());
  EXPECT_EQ(v4->host, "192.0.2.1");
  EXPECT_EQ(v4->port, 32853u);
  const auto v6 = ParseStunBindingResponse(kIpv6Response, kVectorId);
  ASSERT_TRUE(v6.has_value());
  EXPECT_EQ(v6->host, "2001:db8:1234:5678:11:2233:4455:6677");
  EXPECT_EQ(v6->port, 32853u);
}

TEST(
  HostReach,
  RefusesAnAnswerToAnotherRequestOrACutOne
)
{
  StunTransactionId other = kVectorId;
  other[11] ^= 1u;
  EXPECT_FALSE(ParseStunBindingResponse(kIpv4Response, other).has_value()) << "another transaction";
  std::vector<std::uint8_t> cut(kIpv4Response.begin(), kIpv4Response.begin() + 40);
  EXPECT_FALSE(ParseStunBindingResponse(cut, kVectorId).has_value()) << "shorter than its length says";
  std::vector<std::uint8_t> request = StunBindingRequest(kVectorId);
  EXPECT_FALSE(ParseStunBindingResponse(request, kVectorId).has_value()) << "a request, not a response";
  std::vector<std::uint8_t> overrun = kIpv4Response;
  overrun[23] = 0x40; // SOFTWARE's length past the message's end
  EXPECT_FALSE(ParseStunBindingResponse(overrun, kVectorId).has_value());
}

TEST(
  HostReach,
  ReadsAPlainMappedAddressWhenThereIsNoXorOne
)
{
  // A response with only MAPPED-ADDRESS 198.51.100.4:4000 (servers from before RFC 5389).
  std::vector<std::uint8_t> plain{0x01, 0x01, 0x00, 0x0c, 0x21, 0x12, 0xa4, 0x42};
  plain.insert(plain.end(), kVectorId.begin(), kVectorId.end());
  const std::vector<std::uint8_t> attribute{0x00, 0x01, 0x00, 0x08, 0x00, 0x01, 0x0f, 0xa0, 198, 51, 100, 4};
  plain.insert(plain.end(), attribute.begin(), attribute.end());
  const auto mapped = ParseStunBindingResponse(plain, kVectorId);
  ASSERT_TRUE(mapped.has_value());
  EXPECT_EQ(mapped->host, "198.51.100.4");
  EXPECT_EQ(mapped->port, 4000u);
}

TEST(
  HostReach,
  ClassifiesAddresses
)
{
  EXPECT_EQ(ClassifyAddress("203.0.113.7"), EAddressKind::Public);
  EXPECT_EQ(ClassifyAddress(Ip(10, 0, 0, 1)), EAddressKind::Private);
  EXPECT_EQ(ClassifyAddress(Ip(172, 16, 0, 1)), EAddressKind::Private);
  EXPECT_EQ(ClassifyAddress(Ip(172, 31, 255, 255)), EAddressKind::Private);
  EXPECT_EQ(ClassifyAddress(Ip(172, 32, 0, 1)), EAddressKind::Public);
  EXPECT_EQ(ClassifyAddress(Ip(192, 168, 0, 1)), EAddressKind::Private);
  EXPECT_EQ(ClassifyAddress(Ip(100, 64, 0, 1)), EAddressKind::CarrierGrade);
  EXPECT_EQ(ClassifyAddress(Ip(100, 127, 255, 255)), EAddressKind::CarrierGrade);
  EXPECT_EQ(ClassifyAddress(Ip(100, 128, 0, 1)), EAddressKind::Public);
  EXPECT_EQ(ClassifyAddress(Ip(169, 254, 1, 1)), EAddressKind::LinkLocal);
  EXPECT_EQ(ClassifyAddress("127.0.0.1"), EAddressKind::Loopback);
  EXPECT_EQ(ClassifyAddress("2001:db8::1"), EAddressKind::Ipv6);
  EXPECT_EQ(ClassifyAddress("::1"), EAddressKind::Loopback);
  EXPECT_EQ(ClassifyAddress("::"), EAddressKind::Invalid);
  EXPECT_EQ(ClassifyAddress("fe80::1"), EAddressKind::LinkLocal);
  EXPECT_EQ(ClassifyAddress("fd00::1"), EAddressKind::Private);
  EXPECT_EQ(ClassifyAddress("ff02::1"), EAddressKind::Invalid);
  EXPECT_EQ(ClassifyAddress("::ffff:" + Ip(10, 0, 0, 1)), EAddressKind::Private) << "an IPv4 address in IPv6's form";
  EXPECT_EQ(ClassifyAddress("::ffff:203.0.113.7"), EAddressKind::Public);
  EXPECT_EQ(ClassifyAddress("not:an:address"), EAddressKind::Invalid);
  EXPECT_EQ(ClassifyAddress(""), EAddressKind::Invalid);
  EXPECT_EQ(ClassifyAddress("0.0.0.0"), EAddressKind::Invalid);
  EXPECT_EQ(ClassifyAddress("224.0.0.1"), EAddressKind::Invalid);
  EXPECT_EQ(ClassifyAddress("1.2.3"), EAddressKind::Invalid);
  EXPECT_EQ(ClassifyAddress("1.2.3.4.5"), EAddressKind::Invalid);
  EXPECT_EQ(ClassifyAddress(Ip(1, 2, 3, 256)), EAddressKind::Invalid);
  EXPECT_EQ(ClassifyAddress("a.b.c.d"), EAddressKind::Invalid);
}

TEST(
  HostReach,
  AForwardTheStunServersAgreeWithIsOpen
)
{
  const SHostReach reach =
    DecideHostReach(27300, "", true, Forwarded("203.0.113.7", 27300), {Answered("203.0.113.7", 50000)});
  EXPECT_EQ(reach.reach, EHostReach::Open);
  EXPECT_EQ(reach.host, "203.0.113.7");
  EXPECT_EQ(reach.port, 27300u);
  EXPECT_NE(reach.text.find("UPnP"), std::string::npos) << reach.text;
}

TEST(
  HostReach,
  ListsThePortTheRouterHandedOut
)
{
  const SHostReach reach =
    DecideHostReach(27300, "", true, Forwarded("203.0.113.7", 41000), {Answered("203.0.113.7", 50000)});
  EXPECT_EQ(reach.reach, EHostReach::Open);
  EXPECT_EQ(reach.port, 41000u) << "the router may forward another outside port than the one asked for";
}

TEST(
  HostReach,
  ARouterWithAPrivateOutsideAddressIsBehindAnother
)
{
  const SHostReach reach =
    DecideHostReach(27300, "", true, Forwarded(Ip(192, 168, 0, 2), 27300), {Answered("203.0.113.7", 50000)});
  EXPECT_EQ(reach.reach, EHostReach::Behind);
  EXPECT_EQ(reach.host, "203.0.113.7") << "the address the STUN servers saw";
  EXPECT_EQ(reach.cause, EReachCause::ForwardedDoubleNat);
  EXPECT_NE(reach.text.find("another router"), std::string::npos) << reach.text;
}

TEST(
  HostReach,
  AStunAddressOtherThanTheRoutersIsBehindAnother
)
{
  const SHostReach reach =
    DecideHostReach(27300, "", true, Forwarded("198.51.100.9", 27300), {Answered("203.0.113.7", 50000)});
  EXPECT_EQ(reach.reach, EHostReach::Behind);
}

TEST(
  HostReach,
  ASharedProviderAddressIsCarrierGradeNat
)
{
  const SHostReach reach =
    DecideHostReach(27300, "", true, Forwarded(Ip(100, 64, 12, 34), 27300), {Answered("203.0.113.7", 50000)});
  EXPECT_EQ(reach.reach, EHostReach::Behind);
  EXPECT_EQ(reach.cause, EReachCause::ForwardedCarrierNat);
  EXPECT_NE(reach.text.find("our servers"), std::string::npos) << reach.text;
}

TEST(
  HostReach,
  BehindASharedAddressTheMasterMayListIpv6
)
{
  const SHostReach reach =
    DecideHostReach(27300, "", true, Forwarded(Ip(100, 64, 12, 34), 41000), {Answered("203.0.113.7", 50000)});
  EXPECT_EQ(reach.host, "") << "the provider's IPv4 address helps nobody; the master can see an IPv6 one";
  EXPECT_EQ(reach.port, 27300u) << "the router's port is one of its IPv4 address";
  const SHostReach byHand =
    DecideHostReach(27300, "game.example", true, Forwarded(Ip(100, 64, 12, 34), 41000), {Answered("203.0.113.7", 1)});
  EXPECT_EQ(byHand.host, "game.example");
  EXPECT_EQ(byHand.port, 41000u);
}

TEST(
  HostReach,
  SeveralOutsideAddressesNoneOfThemTheRoutersIsBehindAnother
)
{
  const std::vector<SStunAnswer> stun{Answered("203.0.113.7", 50000), Answered("203.0.113.8", 50000)};
  const SHostReach reach = DecideHostReach(27300, "", true, Forwarded("198.51.100.9", 27300), stun);
  EXPECT_EQ(reach.reach, EHostReach::Behind);
  EXPECT_EQ(reach.cause, EReachCause::ForwardedDoubleNat);
  EXPECT_EQ(reach.host, "") << "the router's address is not the one that players would reach";

  const SHostReach twoLines = DecideHostReach(27300, "", true, Forwarded("203.0.113.8", 27300), stun);
  EXPECT_EQ(twoLines.reach, EHostReach::Open) << "one of the two is the router's own";
  EXPECT_EQ(twoLines.host, "203.0.113.8");
}

TEST(
  HostReach,
  JoinsAnIpv6AddressInBrackets
)
{
  using scfa::online::JoinHostPort;
  EXPECT_EQ(JoinHostPort("203.0.113.7", 27300), "203.0.113.7:27300");
  EXPECT_EQ(JoinHostPort("game.example", 27300), "game.example:27300");
  EXPECT_EQ(JoinHostPort("", 27300), ":27300");
  EXPECT_EQ(JoinHostPort("[2001:db8::1]", 27300), "[2001:db8::1]:27300");
  const std::string joined = JoinHostPort("2001:db8::1", 27300);
  EXPECT_EQ(joined, "[2001:db8::1]:27300");
  scfa::remote::net::SEndpoint read;
  ASSERT_TRUE(scfa::remote::net::ParseEndpoint(joined, read));
  EXPECT_EQ(read.port, 27300u);
}

TEST(
  HostReach,
  NoForwardIsClosedWhenTheOutsideAddressIsKnown
)
{
  const SPortMappingResult failed{EPortMapping::Failed, {}, {}, 0};
  const SHostReach reach = DecideHostReach(27300, "", true, failed, {Answered("203.0.113.7", 50000)});
  EXPECT_EQ(reach.reach, EHostReach::Closed);
  EXPECT_EQ(reach.host, "203.0.113.7");
  EXPECT_EQ(reach.port, 27300u);
  EXPECT_EQ(reach.cause, EReachCause::NotForwarded);
  EXPECT_NE(reach.text.find("unless you forwarded it"), std::string::npos)
    << "a forward made by hand still works: " << reach.text;
}

TEST(
  HostReach,
  NothingAnsweredLeavesTheAddressToTheMaster
)
{
  SStunAnswer silent;
  silent.server = "stun.example:3478";
  silent.error = "no answer";
  const SHostReach reach =
    DecideHostReach(27300, "", true, SPortMappingResult{EPortMapping::Failed, {}, {}, 0}, {silent});
  EXPECT_EQ(reach.reach, EHostReach::Unknown);
  EXPECT_EQ(reach.host, "") << "the listing's \":port\" has the master fill in the address";
  EXPECT_EQ(reach.port, 27300u);
}

TEST(
  HostReach,
  StunServersThatDisagreeGiveNoAddress
)
{
  const SHostReach reach = DecideHostReach(
    27300,
    "",
    true,
    SPortMappingResult{EPortMapping::Failed, {}, {}, 0},
    {Answered("203.0.113.7", 50000), Answered("198.51.100.9", 50000)}
  );
  EXPECT_EQ(reach.host, "");
}

TEST(
  HostReach,
  OneOutsideAddressForEveryServerGetsPlayersThrough
)
{
  using scfa::online::OneOutsideAddress;
  using scfa::online::WithMeeting;
  const SPortMappingResult failed{EPortMapping::Failed, {}, {}, 0};
  const std::vector<SStunAnswer> same{Answered("203.0.113.7", 50000), Answered("203.0.113.7", 50000)};
  const std::vector<SStunAnswer> otherPort{Answered("203.0.113.7", 50000), Answered("203.0.113.7", 50001)};
  EXPECT_TRUE(OneOutsideAddress(same));
  EXPECT_FALSE(OneOutsideAddress(otherPort)) << "a port of its own for every destination";
  EXPECT_FALSE(OneOutsideAddress({Answered("203.0.113.7", 50000)})) << "one answer says nothing about the next";
  EXPECT_FALSE(OneOutsideAddress({}));

  // The spare server counts when it is needed for the second answer, and only then.
  using scfa::online::WithoutUnneededSpare;
  const auto from = [](const char* const server, SStunAnswer answer) {
    answer.server = server;
    return answer;
  };
  const SStunAnswer a = from("a:1", Answered("203.0.113.7", 50000));
  const SStunAnswer b = from("b:1", Answered("203.0.113.7", 50000));
  const SStunAnswer spare = from("spare:1", Answered("203.0.113.7", 50000));
  const SStunAnswer around = from("spare:1", Answered("198.51.100.4", 50000));
  SStunAnswer silent;
  silent.server = "b:1";
  silent.error = "no answer";
  EXPECT_TRUE(OneOutsideAddress(WithoutUnneededSpare({a, silent, spare}, "spare:1")));
  EXPECT_FALSE(OneOutsideAddress({a, b, around}));
  EXPECT_TRUE(OneOutsideAddress(WithoutUnneededSpare({a, b, around}, "spare:1"))) << "seen around the VPN";
  EXPECT_EQ(WithoutUnneededSpare({a, b, spare}, "").size(), 3u) << "no spare named";

  SHostReach reach = WithMeeting(DecideHostReach(27300, "", true, failed, same), same);
  EXPECT_EQ(reach.reach, EHostReach::Through);
  EXPECT_EQ(reach.cause, EReachCause::Meeting);
  EXPECT_EQ(reach.host, "203.0.113.7") << "the listing stays as it was";
  reach = WithMeeting(DecideHostReach(27300, "", true, Forwarded(Ip(100, 64, 12, 34), 27300), same), same);
  EXPECT_EQ(reach.cause, EReachCause::Meeting) << "behind the provider's shared address too";
  reach = WithMeeting(DecideHostReach(27300, "", true, Forwarded(Ip(100, 64, 12, 34), 27300), otherPort), otherPort);
  EXPECT_EQ(reach.cause, EReachCause::ForwardedCarrierNat);
  reach = WithMeeting(DecideHostReach(27300, "", true, Forwarded("203.0.113.7", 27300), same), same);
  EXPECT_EQ(reach.cause, EReachCause::Forwarded) << "a forwarded port needs no meeting";
}

TEST(
  HostReach,
  SendsOnlyWhereAnotherPlayerCanBe
)
{
  using scfa::online::MeetingEndpoints;
  const std::string lan = Ip(192, 168, 1, 5) + ":27300";
  const std::vector<std::string> texts{
    "203.0.113.7:40001",
    "203.0.113.7:40001",
    "[2001:db8::7]:27300",
    lan,
    Ip(100, 64, 3, 4) + ":27300",
    "224.0.0.1:5000",
    "127.0.0.1:5000",
    "[::1]:5000",
    "203.0.113.7:53",
    "name.example:5000",
    ""
  };
  const auto text = [](const std::vector<scfa::remote::net::SEndpoint>& all) {
    std::vector<std::string> out;
    for (const auto& at : all) {
      out.push_back(at.Text());
    }
    return out;
  };
  EXPECT_EQ(
    text(MeetingEndpoints(texts, false)), (std::vector<std::string>{"203.0.113.7:40001", "[2001:db8::7]:27300"})
  );
  EXPECT_EQ(
    text(MeetingEndpoints(texts, true)), (std::vector<std::string>{"203.0.113.7:40001", "[2001:db8::7]:27300", lan})
  );
}

namespace
{
  /**
   * Waits up to 10 s for `done`.
   */
  [[nodiscard]] bool Within10s(
    const std::function<bool()>& done
  )
  {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!done()) {
      if (std::chrono::steady_clock::now() > until) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
  }
} // namespace

// A joining game claims its seat again with its outside address as soon as it knows it, then every 2 s, and takes the
// host's newest address from each answer (issue #802).
TEST(
  SeatMeeting,
  TellsItsAddressAndKeepsTheHostsNewest
)
{
  using scfa::online::SeatMeeting;
  std::mutex lock;
  std::vector<std::vector<std::string>> claims;
  std::vector<std::chrono::steady_clock::time_point> when;
  auto meeting = SeatMeeting::Start({"127.0.0.1:3478"}, {"203.0.113.7:40001"}, [&](const auto& outside) {
    const std::lock_guard<std::mutex> guard(lock);
    claims.push_back(outside);
    when.push_back(std::chrono::steady_clock::now());
    // The second claim's answer fails: what is known stays.
    return claims.size() == 2u
      ? std::expected<std::vector<std::string>, std::string>(std::unexpected(std::string("no answer")))
      : std::expected<std::vector<std::string>, std::string>({"203.0.113.7:40002", "nonsense"});
  });
  ASSERT_EQ(meeting->Host().size(), 1u);
  EXPECT_EQ(meeting->Host()[0].Text(), "203.0.113.7:40001") << "from the first claim";
  ASSERT_TRUE(Within10s([&] {
    return !meeting->StunServers().empty();
  }));
  EXPECT_EQ(meeting->StunServers()[0].Text(), "127.0.0.1:3478");
  const scfa::remote::net::SEndpoint own(0xC6336402u, 51000u);
  const auto told = std::chrono::steady_clock::now();
  meeting->SetOutside({own});
  const auto count = [&] {
    const std::lock_guard<std::mutex> guard(lock);
    return claims.size();
  };
  ASSERT_TRUE(Within10s([&] {
    return count() >= 3u;
  }));
  meeting->Finish();
  {
    const std::lock_guard<std::mutex> guard(lock);
    EXPECT_EQ(claims[0], (std::vector<std::string>{"198.51.100.2:51000"}));
    EXPECT_EQ(claims[1], claims[0]) << "again: the host learns that this player still waits";
    EXPECT_LT(when[0] - told, std::chrono::milliseconds(1500)) << "an address nobody knows yet goes out at once";
    EXPECT_GE(when[1] - when[0], std::chrono::milliseconds(1900));
  }
  EXPECT_EQ(meeting->Host()[0].Text(), "203.0.113.7:40002");
  const std::size_t before = count();
  std::this_thread::sleep_for(SeatMeeting::kClaimEvery + std::chrono::milliseconds(200));
  EXPECT_EQ(count(), before) << "finished: no more claims";
}

TEST(
  HostReach,
  AnAddressSetByHandWins
)
{
  const SHostReach reach =
    DecideHostReach(27300, "game.example", true, Forwarded("203.0.113.7", 27300), {Answered("203.0.113.7", 50000)});
  EXPECT_EQ(reach.host, "game.example");
}

TEST(
  HostReach,
  APublicAddressOnThisComputerIsOpen
)
{
  const SHostReach reach =
    DecideHostReach(27300, "", true, SPortMappingResult{EPortMapping::Direct, {}, "203.0.113.7", 27300}, {});
  EXPECT_EQ(reach.reach, EHostReach::Open);
  EXPECT_EQ(reach.host, "203.0.113.7");
}

TEST(
  HostReach,
  MappingTurnedOffSaysSo
)
{
  const SHostReach reach = DecideHostReach(27300, "", false, SPortMappingResult{}, {Answered("203.0.113.7", 50000)});
  EXPECT_NE(reach.text.find("net_PortMapping 0"), std::string::npos) << reach.text;
  EXPECT_EQ(reach.host, "203.0.113.7");
}

TEST(
  HostReach,
  AFailedStunLookupIsReported
)
{
  // A name that can't resolve (the .invalid domain, RFC 2606): the check returns at once with the reason.
  const auto answers = RunStunCheck({"stun.invalid:3478"}, std::chrono::milliseconds(200));
  ASSERT_EQ(answers.size(), 1u);
  EXPECT_FALSE(answers[0].answered);
  EXPECT_FALSE(answers[0].error.empty());
}

TEST(
  HostReach,
  AsksAStunServerAndReadsItsAnswer
)
{
  // A STUN server of its own on the loopback address answers with the address the request came from.
  scfa::remote::net::CUdpSocket server;
  ASSERT_TRUE(server.Open(scfa::remote::net::SEndpoint(0x7F000001u, 0u)).has_value());
  const std::uint16_t serverPort = server.Local().port;
  std::atomic<bool> done{false};
  std::thread answering([&] {
    std::array<std::uint8_t, 1500> buffer{};
    while (!done.load()) {
      server.Wait(50);
      scfa::remote::net::SEndpoint from;
      const int size = server.ReceiveFrom(buffer.data(), buffer.size(), from);
      if (size < 20) {
        continue;
      }
      std::vector<std::uint8_t> answer{0x01, 0x01, 0x00, 0x0c, 0x21, 0x12, 0xa4, 0x42};
      answer.insert(answer.end(), buffer.begin() + 8, buffer.begin() + 20);
      const std::uint16_t port = static_cast<std::uint16_t>(from.port ^ 0x2112u);
      const std::uint32_t ip = from.Ipv4() ^ 0x2112A442u;
      const std::vector<std::uint8_t> attribute{
        0x00,
        0x20,
        0x00,
        0x08,
        0x00,
        0x01,
        static_cast<std::uint8_t>(port >> 8u),
        static_cast<std::uint8_t>(port & 0xFFu),
        static_cast<std::uint8_t>(ip >> 24u),
        static_cast<std::uint8_t>(ip >> 16u),
        static_cast<std::uint8_t>(ip >> 8u),
        static_cast<std::uint8_t>(ip)
      };
      answer.insert(answer.end(), attribute.begin(), attribute.end());
      (void)server.SendTo(answer.data(), answer.size(), from);
    }
  });
  const auto answers = RunStunCheck({"127.0.0.1:" + std::to_string(serverPort)}, std::chrono::milliseconds(3000));
  done.store(true);
  answering.join();
  ASSERT_EQ(answers.size(), 1u);
  EXPECT_TRUE(answers[0].answered) << answers[0].error;
  EXPECT_EQ(answers[0].mapped.host, "127.0.0.1");
  EXPECT_NE(answers[0].mapped.port, 0u);
}

TEST(
  HostReach,
  ANameThatHangsTakesNoTimeFromTheOthers
)
{
  using scfa::remote::net::SEndpoint;
  std::atomic<bool> release{false};
  std::atomic<bool> left{false};
  const auto lookup = [&](const std::string& name) -> FoundAddresses {
    if (name != "slow.example:3478") {
      return std::unexpected(std::string("found nothing"));
    }
    while (!release.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    left.store(true);
    return std::unexpected(std::string("late"));
  };
  const auto answers =
    RunStunCheck({"slow.example:3478", "quick.example:3478"}, std::chrono::milliseconds(400), nullptr, lookup);
  release.store(true);
  while (!left.load()) { // its thread uses this function's variables
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_EQ(answers.size(), 2u);
  EXPECT_EQ(answers[0].error, "the name lookup took too long");
  EXPECT_EQ(answers[1].error, "found nothing");
}

/**
 * The real network, only with SCFA_TEST_NETWORK=1: the public STUN servers the launcher asks, and this computer's
 * router (a forward of UDP port 27399 that is removed again at the end).
 */
TEST(
  HostReach,
  PublicStunServersAnswer
)
{
  if (std::getenv("SCFA_TEST_NETWORK") == nullptr) {
    GTEST_SKIP() << "SCFA_TEST_NETWORK isn't set";
  }
  const auto answers = RunStunCheck(
    {"stun.l.google.com:19302", "stun.cloudflare.com:3478", "faf-ru1.draiget.dev:3478"}, std::chrono::milliseconds(2500)
  );
  int answered = 0;
  for (const SStunAnswer& answer : answers) {
    std::printf(
      "%s: %s\n",
      answer.server.c_str(),
      answer.answered ? (answer.mapped.host + ":" + std::to_string(answer.mapped.port)).c_str() : answer.error.c_str()
    );
    if (answer.answered) {
      ++answered;
      EXPECT_EQ(ClassifyAddress(answer.mapped.host), EAddressKind::Public) << answer.mapped.host;
    }
  }
  EXPECT_GE(answered, 1);
}

TEST(
  HostReach,
  TheRouterAnswersAForwardRequest
)
{
  if (std::getenv("SCFA_TEST_NETWORK") == nullptr) {
    GTEST_SKIP() << "SCFA_TEST_NETWORK isn't set";
  }
  using Clock = std::chrono::steady_clock;
  // Twice: libplum starts again after the last forward of the first hosting ended it.
  for (int round = 0; round < 2; ++round) {
    const auto started = Clock::now();
    auto mapping = PortMapping::Start(27399);
    if (!mapping) {
      GTEST_SKIP() << "this build maps no ports";
    }
    const SPortMappingResult result = mapping->WaitAnswer(std::chrono::seconds(12));
    const auto answered = Clock::now();
    std::printf(
      "state %d protocol '%s' outside %s:%u after %lld ms\n",
      static_cast<int>(result.state),
      result.protocol.c_str(),
      result.externalHost.c_str(),
      static_cast<unsigned>(result.externalPort),
      static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(answered - started).count())
    );
    EXPECT_NE(result.state, EPortMapping::Pending) << "an answer, or the end of every protocol, within 12 s";
    mapping.reset();
    const auto removed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - answered).count();
    std::printf("removed in %lld ms\n", static_cast<long long>(removed));
    EXPECT_LT(removed, 8000) << "removing the forward holds the game's stop";
  }
}

TEST(
  HostReach,
  ARouterWithoutAnOutsideAddressIsNotCalledOpen
)
{
  for (const std::string& outside : {std::string(), std::string("0.0.0.0"), std::string("2001:db8::1")}) {
    const SHostReach reach =
      DecideHostReach(27300, "", true, Forwarded(outside, 27300), {Answered("203.0.113.7", 50000)});
    EXPECT_EQ(reach.reach, EHostReach::Unknown) << "router said '" << outside << "'";
    EXPECT_EQ(reach.host, "203.0.113.7");
  }
}
