// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #799): the per-peer counts the network panel shows, from packet headers.

#include "netlink/GameCounters.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

namespace
{
  constexpr unsigned char kConnect = 0;
  constexpr unsigned char kData = 4;
  constexpr unsigned char kAck = 5;
  constexpr unsigned char kNatTraversal = 8;

  /**
   * A 15-byte game packet header: type +0, serial +5, sequence +9 (little-endian).
   */
  std::array<unsigned char, 15> Packet(
    const unsigned char type,
    const std::uint16_t serial,
    const std::uint16_t sequence
  )
  {
    std::array<unsigned char, 15> p{};
    p[0] = type;
    p[5] = static_cast<unsigned char>(serial & 0xFF);
    p[6] = static_cast<unsigned char>(serial >> 8);
    p[9] = static_cast<unsigned char>(sequence & 0xFF);
    p[10] = static_cast<unsigned char>(sequence >> 8);
    return p;
  }

  void Send(
    scfa::netlink::GameCounters& c,
    const unsigned char type,
    const std::uint16_t serial,
    const std::uint16_t sequence
  )
  {
    const auto p = Packet(type, serial, sequence);
    c.OnSent(p.data(), p.size());
  }
} // namespace

TEST(
  GameCounters,
  AResendTakesANewSerialAndACopyKeepsTheFirstOne
)
{
  scfa::netlink::GameCounters c;
  Send(c, kData, 1, 1);
  Send(c, kData, 2, 2);
  Send(c, kData, 1, 1); // a copy of the first: same serial and sequence
  Send(c, kAck, 3, 0);
  Send(c, kData, 4, 1); // the first again under a new serial: a resend
  Send(c, kData, 2, 2); // a copy of the second, behind newer serials
  EXPECT_EQ(c.sent, 6u);
  EXPECT_EQ(c.dataResends, 1u);
  EXPECT_EQ(c.dataCopies, 2u);
}

TEST(
  GameCounters,
  OnlyCopiesLeaveTheResendCountAtZero
)
{
  // A link that loses nothing but sends every packet twice, as net_DuplicateGapMs does.
  scfa::netlink::GameCounters c;
  for (std::uint16_t i = 1; i <= 500; ++i) {
    Send(c, kData, i, i);
    Send(c, kData, i, i);
  }
  EXPECT_EQ(c.dataResends, 0u);
  EXPECT_EQ(c.dataCopies, 500u);
}

TEST(
  GameCounters,
  SerialsAndSequencesWrapAt16Bits
)
{
  scfa::netlink::GameCounters c;
  Send(c, kData, 0xFFFE, 0xFFFE);
  Send(c, kData, 0xFFFF, 0xFFFF);
  Send(c, kData, 0x0000, 0x0000); // new after the wrap
  Send(c, kData, 0xFFFF, 0xFFFF); // a copy from before the wrap
  Send(c, kData, 0x0001, 0xFFFE); // a resend from before the wrap
  EXPECT_EQ(c.dataResends, 1u);
  EXPECT_EQ(c.dataCopies, 1u);
}

TEST(
  GameCounters,
  ANewConnectionStartingOverIsNeitherACopyNorAResend
)
{
  scfa::netlink::GameCounters c;
  for (std::uint16_t i = 1; i <= 3000; ++i) {
    Send(c, kData, i, i);
  }
  // A new connection to the same peer numbers from 1 again.
  Send(c, kData, 1, 1);
  Send(c, kData, 2, 2);
  Send(c, kData, 3, 1); // and then resends its first packet
  EXPECT_EQ(c.dataCopies, 0u);
  EXPECT_EQ(c.dataResends, 1u);
}

TEST(
  GameCounters,
  ANewConnectionsHandshakeStartsOverEvenSoonAfterTheOldOne
)
{
  scfa::netlink::GameCounters c;
  for (std::uint16_t i = 1; i <= 500; ++i) {
    Send(c, kData, i, i);
  }
  // The new connection's CONNECT and first data, numbered from 1 again.
  Send(c, kConnect, 1, 0);
  Send(c, kData, 2, 1);
  Send(c, kData, 3, 2);
  Send(c, kData, 2, 1); // a copy
  Send(c, kData, 4, 1); // a resend
  EXPECT_EQ(c.dataCopies, 1u);
  EXPECT_EQ(c.dataResends, 1u);
}

TEST(
  GameCounters,
  NatTraversalMessagesLeaveTheSerialsAlone
)
{
  scfa::netlink::GameCounters c;
  for (std::uint16_t i = 1; i <= 3000; ++i) {
    Send(c, kData, i, i);
  }
  Send(c, kNatTraversal, 0, 0); // no serial: whatever bytes follow the type
  Send(c, kData, 3001, 1);      // a resend of the first packet
  EXPECT_EQ(c.dataResends, 1u);
  EXPECT_EQ(c.dataCopies, 0u);
}

TEST(
  GameCounters,
  ShortOrUnknownPacketsCountOnlyAsSent
)
{
  scfa::netlink::GameCounters c;
  const unsigned char tiny[3] = {kData, 0, 0};
  c.OnSent(tiny, sizeof(tiny));
  Send(c, 200, 1, 1);
  Send(c, kData, 1, 1);
  Send(c, kData, 1, 1);
  EXPECT_EQ(c.sent, 4u);
  EXPECT_EQ(c.dataResends, 0u);
  EXPECT_EQ(c.dataCopies, 1u);
}

namespace
{
  /**
   * A packet from the peer that answers `answers` (+7).
   */
  std::array<unsigned char, 15> Answer(
    const std::uint16_t serial,
    const std::uint16_t answers
  )
  {
    auto p = Packet(kAck, serial, 0);
    p[7] = static_cast<unsigned char>(answers & 0xFF);
    p[8] = static_cast<unsigned char>(answers >> 8);
    return p;
  }
} // namespace

TEST(
  GameCounters,
  APacketFromThePeerTimesTheRoundTripOfTheSerialItAnswers
)
{
  // Issue #799: a link answering every peer, off the lane, showed no round trip; the game packets give one.
  scfa::netlink::GameCounters c;
  EXPECT_LT(c.RoundTripMs(), 0.0);
  const auto first = Packet(kData, 1, 1);
  c.OnSent(first.data(), first.size(), 1'000'000);
  const auto second = Packet(kData, 2, 2);
  c.OnSent(second.data(), second.size(), 1'010'000);
  const auto a = Answer(1, 1);
  c.OnReceived(a.data(), a.size(), 1'080'000); // 80 ms after the first went
  EXPECT_DOUBLE_EQ(c.RoundTripMs(), 80.0);
  const auto b = Answer(2, 2);
  c.OnReceived(b.data(), b.size(), 1'100'000); // 90 ms after the second
  EXPECT_DOUBLE_EQ(c.RoundTripMs(), 90.0);     // the median of two: the upper one
}

TEST(
  GameCounters,
  ACopyKeepsTheFirstSendsTimeAndASecondAnswerIsNotTimedAgain
)
{
  scfa::netlink::GameCounters c;
  const auto p = Packet(kData, 1, 1);
  c.OnSent(p.data(), p.size(), 1'000'000);
  c.OnSent(p.data(), p.size(), 1'050'000); // a copy, 50 ms on: same serial
  const auto a = Answer(1, 1);
  c.OnReceived(a.data(), a.size(), 1'070'000);
  EXPECT_DOUBLE_EQ(c.RoundTripMs(), 70.0); // from the first send, not the copy
  const auto late = Answer(2, 1);
  c.OnReceived(late.data(), late.size(), 1'500'000); // the copy's late answer
  EXPECT_DOUBLE_EQ(c.RoundTripMs(), 70.0);
}

TEST(
  GameCounters,
  AnswersToSerialsNotTimedLeaveItAlone
)
{
  scfa::netlink::GameCounters c;
  const auto p = Packet(kData, 1, 1);
  c.OnSent(p.data(), p.size()); // no clock: not timed
  const auto a = Answer(1, 1);
  c.OnReceived(a.data(), a.size(), 1'070'000);
  const auto stray = Answer(2, 300); // answers a serial never sent
  c.OnReceived(stray.data(), stray.size(), 1'080'000);
  const auto none = Answer(3, 0); // answers nothing
  c.OnReceived(none.data(), none.size(), 1'090'000);
  EXPECT_LT(c.RoundTripMs(), 0.0);
  EXPECT_EQ(c.received, 3u);
}

TEST(
  GameCounters,
  TheRoundTripIsTheMedianOfTheLastNine
)
{
  scfa::netlink::GameCounters c;
  std::int64_t now = 0;
  // Nine answers at 50 ms, then one slow one at 900 ms: the median stays at 50.
  for (std::uint16_t serial = 1; serial <= 10; ++serial) {
    const auto p = Packet(kData, serial, serial);
    c.OnSent(p.data(), p.size(), now);
    const auto a = Answer(serial, serial);
    now += serial == 10 ? 900'000 : 50'000;
    c.OnReceived(a.data(), a.size(), now);
  }
  EXPECT_DOUBLE_EQ(c.RoundTripMs(), 50.0);
}
