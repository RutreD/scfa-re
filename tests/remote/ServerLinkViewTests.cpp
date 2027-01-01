// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What the network panel, the performance panel, the network statistics and the server's roster say of a connection's
// round trip (issue #1478): nothing before its first answer, since the channel starts from a guess of 100 ms.
#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <vector>

#include "remote/SeatRoster.h"
#include "remote/client/ServerLinkView.h"
#include "remote/net/NetChannel.h"

namespace
{
  using scfa::remote::net::ChannelConfig;
  using scfa::remote::net::NetChannel;
  using scfa::remote::net::SRoundTrip;

  /**
   * `channel` sends a message at `atUs`, and its peer's answer is back `roundTripUs` later.
   */
  void Answer(
    NetChannel& channel,
    const std::uint64_t atUs,
    const std::uint64_t roundTripUs
  )
  {
    NetChannel peer;
    const std::uint8_t message = 1u;
    ASSERT_TRUE(channel.SendReliable(&message, 1u));
    std::vector<std::vector<std::uint8_t>> out;
    channel.Poll(atUs, out);
    ASSERT_FALSE(out.empty());
    const std::uint64_t thereUs = atUs + roundTripUs;
    for (const auto& datagram : out) {
      (void)peer.Receive(datagram.data(), datagram.size(), thereUs);
    }
    ASSERT_TRUE(peer.SendReliable(&message, 1u));
    out.clear();
    peer.Poll(thereUs, out);
    ASSERT_FALSE(out.empty());
    for (const auto& datagram : out) {
      (void)channel.Receive(datagram.data(), datagram.size(), thereUs);
    }
  }

  /**
   * The watch over a line whose round trip has stayed 150 ms over its lowest.
   */
  scfa::remote::CQueueWatch Busy(
    const std::uint32_t reconnects
  )
  {
    scfa::remote::CQueueWatch queue;
    for (int second = 1; second <= 5; ++second) {
      EXPECT_EQ(queue.Note(SRoundTrip{190'000u, 40'000u}, reconnects), second == 5);
    }
    EXPECT_TRUE(queue.Queueing(reconnects));
    return queue;
  }

  void ExpectNothingMeasured(
    const NetChannel& channel
  )
  {
    EXPECT_NE(channel.Stats().rttSmoothedUs, 0u) << "the guess that the channel works with stays";
    const auto view = scfa::remote::ViewOfServerLink(channel.Stats(), 3u, Busy(3u));
    EXPECT_FALSE(view.roundTrip);
    EXPECT_FALSE(view.queueMs) << "no queue is known on a line that wasn't measured";
    EXPECT_EQ(view.reconnects, 3u);
    EXPECT_EQ(scfa::remote::RoundTripText(view), "not measured yet");
    EXPECT_EQ(scfa::remote::RosterPing(channel.Stats()), 0.0f);
  }

  TEST(
    ServerLinkView,
    ServerDiagnosticsReportsOnlyObservedRoundTrips
  )
  {
    const ChannelConfig config;
    NetChannel channel(config);
    ExpectNothingMeasured(channel);

    // Measured at just what the channel guessed.
    ASSERT_NO_FATAL_FAILURE(Answer(channel, 1'000'000u, config.initialRttUs));
    ASSERT_EQ(channel.Stats().rttSmoothedUs, NetChannel(config).Stats().rttSmoothedUs);
    const auto view = scfa::remote::ViewOfServerLink(channel.Stats(), 0u, {});
    ASSERT_TRUE(view.roundTrip);
    EXPECT_DOUBLE_EQ(view.roundTrip->ms, 100.0);
    EXPECT_DOUBLE_EQ(view.roundTrip->lowestMs, 100.0);
    EXPECT_FALSE(view.queueMs);
    EXPECT_EQ(scfa::remote::RoundTripText(view), "100 ms (lowest 100)");
    EXPECT_EQ(scfa::remote::RosterPing(channel.Stats()), 100.0f);

    // A new connection after a reconnect knows nothing of the last one's path.
    NetChannel next(config);
    ExpectNothingMeasured(next);
    ASSERT_NO_FATAL_FAILURE(Answer(next, 9'000'000u, 40'000u));
    EXPECT_EQ(scfa::remote::RoundTripText(scfa::remote::ViewOfServerLink(next.Stats(), 1u, {})), "40 ms (lowest 40)");
  }

  TEST(
    ServerLinkView,
    AQueueIsHowFarTheRoundTripIsOverItsLowest
  )
  {
    NetChannel channel;
    ASSERT_NO_FATAL_FAILURE(Answer(channel, 1'000'000u, 40'000u));
    scfa::remote::net::ChannelStats stats = channel.Stats();
    stats.rttSmoothedUs = 190'000u;
    const auto view = scfa::remote::ViewOfServerLink(stats, 0u, Busy(0u));
    ASSERT_TRUE(view.queueMs);
    EXPECT_DOUBLE_EQ(*view.queueMs, 150.0);
    EXPECT_FALSE(scfa::remote::ViewOfServerLink(stats, 0u, {}).queueMs);
  }

  TEST(
    ServerLinkView,
    AQueueEndsWithItsConnection
  )
  {
    scfa::remote::CQueueWatch queue = Busy(0u);
    EXPECT_FALSE(queue.Queueing(1u)) << "at once, not at the watch's next second";
    EXPECT_FALSE(queue.Note(std::nullopt, 1u));
    EXPECT_FALSE(queue.Note(SRoundTrip{40'000u, 40'000u}, 1u)) << "it has already gone: nothing to log";
    EXPECT_FALSE(queue.Queueing(1u));

    queue = Busy(1u);
    for (int second = 1; second <= 5; ++second) { // on the same connection it goes as it came
      EXPECT_TRUE(queue.Queueing(1u));
      EXPECT_EQ(queue.Note(SRoundTrip{60'000u, 40'000u}, 1u), second == 5);
    }
    EXPECT_FALSE(queue.Queueing(1u));
  }

  /**
   * The roster message as servers and games of any version read and write it: one from before this change says 0 for a
   * player without a link.
   */
  TEST(
    ServerLinkView,
    TheRosterCarriesAPingThatIsNotMeasured
  )
  {
    for (const float ping : {0.0f, 1.0f, 100.0f}) {
      scfa::remote::wire::SRoster roster;
      roster.entries.resize(1);
      roster.entries[0].ping = ping;
      const auto back = scfa::remote::DecodeRosterMessage(scfa::remote::EncodeRosterMessage(roster));
      ASSERT_TRUE(back);
      EXPECT_EQ(back->entries.at(0).ping, ping);
    }
  }

  /**
   * In the roster's own field, 0 says that nothing is measured: a path shorter than a millisecond counts as one.
   */
  TEST(
    ServerLinkView,
    AMeasuredPingInTheRosterIsNeverZero
  )
  {
    NetChannel channel;
    ASSERT_NO_FATAL_FAILURE(Answer(channel, 1'000'000u, 300u));
    EXPECT_EQ(scfa::remote::RosterPing(channel.Stats()), 1.0f);
    EXPECT_EQ(scfa::remote::RosterPingText(1.0f), "1");
    EXPECT_EQ(scfa::remote::RosterPingText(100.0f), "100");
    EXPECT_EQ(scfa::remote::RosterPingText(0.0f), "-");
  }
} // namespace
