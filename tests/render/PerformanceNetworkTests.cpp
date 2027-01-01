// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the history behind the performance panel's Network tab.

#include <array>
#include <cstddef>
#include <string>

#include <gtest/gtest.h>

#include "moho/net/NetlinkPeers.h"
#include "moho/render/PerformanceNetwork.h"
#include "moho/render/PerformanceReading.h"

namespace
{
  using namespace moho::perfpanel;

  void ExpectColumn(
    const NetReading& reading,
    const std::size_t index,
    const float pingMs,
    const float steps,
    const bool waited = false
  )
  {
    SCOPED_TRACE(index);
    ASSERT_LT(index, reading.columns.size());
    const NetReading::Column& column = reading.columns[index];
    EXPECT_FLOAT_EQ(column.pingMs, pingMs);
    EXPECT_FLOAT_EQ(column.steps, steps);
    EXPECT_EQ(column.waited, waited);
  }

  void ExpectRates(
    const NetReading& reading,
    const double sent,
    const double received,
    const double resends,
    const double copies,
    const double bytes
  )
  {
    EXPECT_DOUBLE_EQ(reading.sentPerSecond, sent);
    EXPECT_DOUBLE_EQ(reading.receivedPerSecond, received);
    EXPECT_DOUBLE_EQ(reading.resendsPerSecond, resends);
    EXPECT_DOUBLE_EQ(reading.copiesPerSecond, copies);
    EXPECT_DOUBLE_EQ(reading.bytesPerSecond, bytes);
  }

  void ExpectNoWaits(
    const NetReading& reading
  )
  {
    EXPECT_EQ(reading.waits, 0u);
    EXPECT_DOUBLE_EQ(reading.waitedSeconds, 0.0);
    EXPECT_DOUBLE_EQ(reading.waitsSince, 0.0);
    EXPECT_TRUE(reading.waitsFor.empty());
  }

  TEST(
    PerformanceNetwork,
    EmptyHistoryHasNoMeasurements
  )
  {
    // Before sampling, the graph has 100 blank columns and there is no rate, jitter, or wait to show.
    // Read gives the blank columns, zero totals, and a default latest sample.
    const NetHistory history;
    const NetReading reading = history.Read();
    ASSERT_EQ(reading.columns.size(), 100u);
    for (std::size_t column = 0; column < reading.columns.size(); ++column) {
      ExpectColumn(reading, column, 0.0f, -1.0f);
    }
    ExpectRates(reading, 0, 0, 0, 0, 0);
    ExpectNoWaits(reading);
    EXPECT_DOUBLE_EQ(reading.jitterMs, 0.0);
    EXPECT_DOUBLE_EQ(reading.last.at, 0.0);
    EXPECT_FALSE(reading.last.server);
  }

  TEST(
    PerformanceNetwork,
    OneSampleGivesTheLatestValuesWithoutARate
  )
  {
    // The first sample fills the right edge, with no elapsed time over which to measure traffic or a wait.
    // Read gives that column and the latest counts, with zero rates, jitter, and waits.
    NetHistory history;
    history.Add(
      {.at = 3.0,
       .pingMs = 42.0f,
       .sent = 15,
       .received = 12,
       .resends = 6,
       .copies = 2,
       .step = 23,
       .ready = 4,
       .coming = 2,
       .queued = 7}
    );

    const NetReading reading = history.Read();
    ASSERT_EQ(reading.columns.size(), 100u);
    for (std::size_t column = 0; column < 99; ++column) {
      ExpectColumn(reading, column, 0.0f, -1.0f);
    }
    ExpectColumn(reading, 99, 42.0f, 4.0f);
    ExpectRates(reading, 0, 0, 0, 0, 0);
    ExpectNoWaits(reading);
    EXPECT_DOUBLE_EQ(reading.jitterMs, 0.0);
    EXPECT_DOUBLE_EQ(reading.last.at, 3.0);
    EXPECT_FLOAT_EQ(reading.last.pingMs, 42.0f);
    EXPECT_EQ(reading.last.sent, 15u);
    EXPECT_EQ(reading.last.received, 12u);
    EXPECT_EQ(reading.last.resends, 6u);
    EXPECT_EQ(reading.last.copies, 2u);
    EXPECT_EQ(reading.last.step, 23);
    EXPECT_EQ(reading.last.ready, 4);
    EXPECT_EQ(reading.last.coming, 2);
    EXPECT_EQ(reading.last.queued, 7);
  }

  TEST(
    PerformanceNetwork,
    TenSecondsKeepTheNewestHundredTenthsInOrder
  )
  {
    // At exactly ten seconds and after twelve, the graph holds the newest 100 tenths, oldest at the left.
    // With one sample per tenth, Read gives these same 100 columns and drops the older samples from the graph.
    NetHistory history;
    for (int beat = 0; beat <= 120; ++beat) {
      history.Add({.at = (beat + 0.5) / 10.0, .pingMs = static_cast<float>(beat + 1), .ready = beat});
      if (beat == 100 || beat == 120) {
        SCOPED_TRACE(beat);
        const NetReading reading = history.Read();
        ASSERT_EQ(reading.columns.size(), 100u);
        for (int column = 0; column < 100; ++column) {
          const int shown = beat - 99 + column;
          ExpectColumn(
            reading, static_cast<std::size_t>(column), static_cast<float>(shown + 1), static_cast<float>(shown)
          );
        }
      }
    }
  }

  TEST(
    PerformanceNetwork,
    IrregularSamplesKeepTheirDistanceInTime
  )
  {
    // The tenths of a second are fixed: 0, 2, 4 and 6. What lies between them was not sampled and stays blank.
    NetHistory history;
    history.Add({.at = 0.0, .pingMs = 10.0f, .ready = 1});
    history.Add({.at = 0.25, .pingMs = 30.0f, .ready = 3});
    history.Add({.at = 0.4375, .pingMs = 50.0f, .ready = 5});
    history.Add({.at = 0.625, .pingMs = 70.0f, .ready = 7});

    const NetReading reading = history.Read();
    ExpectColumn(reading, 93, 10.0f, 1.0f);
    ExpectColumn(reading, 95, 30.0f, 3.0f);
    ExpectColumn(reading, 96, 0.0f, -1.0f);
    ExpectColumn(reading, 97, 50.0f, 5.0f);
    ExpectColumn(reading, 98, 0.0f, -1.0f);
    ExpectColumn(reading, 99, 70.0f, 7.0f);
  }

  TEST(
    PerformanceNetwork,
    AGapLeavesBlankColumnsAndExpiresOlderSamples
  )
  {
    // The tenth of a second that holds 8.0625 s lies 40 before the one of 12 s. The gap is blank, and what is eleven
    // seconds old is gone.
    NetHistory history;
    history.Add({.at = 1.0, .pingMs = 11.0f, .ready = 1});
    history.Add({.at = 8.0625, .pingMs = 22.0f, .ready = 2});
    history.Add({.at = 12.0, .pingMs = 33.0f, .ready = 3});

    const NetReading reading = history.Read();
    ExpectColumn(reading, 59, 22.0f, 2.0f);
    ExpectColumn(reading, 97, 0.0f, -1.0f);
    ExpectColumn(reading, 98, 0.0f, -1.0f);
    ExpectColumn(reading, 99, 33.0f, 3.0f);
  }

  TEST(
    PerformanceNetwork,
    TwoSamplesInOneTenthShowTheLatestValues
  )
  {
    // Two samples of the same tenth share its column, and the later one is shown.
    NetHistory history;
    history.Add({.at = 0.125, .pingMs = 11.0f, .ready = 1});
    history.Add({.at = 0.1875, .pingMs = 22.0f, .ready = 2});
    history.Add({.at = 0.25, .pingMs = 33.0f, .ready = 3});

    const NetReading reading = history.Read();
    ExpectColumn(reading, 97, 0.0f, -1.0f);
    ExpectColumn(reading, 98, 22.0f, 2.0f);
    ExpectColumn(reading, 99, 33.0f, 3.0f);
  }

  TEST(
    PerformanceNetwork,
    TheSameTimestampUpdatesTheSameColumn
  )
  {
    // Updating a timestamp replaces its dot. Counts from the last update still use the full quarter second.
    // Read gives the correct rate and latest values but also puts the superseded dot in column 98.
    NetHistory history;
    history.Add({.at = 1.0, .pingMs = 11.0f, .sent = 10, .ready = 1});
    history.Add({.at = 1.25, .pingMs = 22.0f, .sent = 17, .ready = 2});
    history.Add({.at = 1.25, .pingMs = 33.0f, .sent = 20, .ready = 3});

    const NetReading reading = history.Read();
    ExpectColumn(reading, 97, 11.0f, 1.0f);
    ExpectColumn(reading, 98, 0.0f, -1.0f);
    ExpectColumn(reading, 99, 33.0f, 3.0f);
    EXPECT_DOUBLE_EQ(reading.sentPerSecond, 40.0);
  }

  TEST(
    PerformanceNetwork,
    AStoppedClockDoesNotScrollOrCreateRates
  )
  {
    // Repeated reads of the clock at one instant fill just the newest column and give zero rates.
    // Read gives zero rates, but its sample limit lets the stationary clock fill the entire graph.
    NetHistory history;
    for (unsigned count = 1; count <= 105; ++count) {
      history.Add(
        {.at = 5.0,
         .pingMs = static_cast<float>(count),
         .sent = count,
         .received = count,
         .resends = count,
         .copies = count,
         .ready = 1,
         .bytes = count}
      );
    }

    const NetReading reading = history.Read();
    ExpectColumn(reading, 0, 0.0f, -1.0f);
    ExpectColumn(reading, 98, 0.0f, -1.0f);
    ExpectColumn(reading, 99, 105.0f, 1.0f);
    ExpectRates(reading, 0, 0, 0, 0, 0);
  }

  TEST(
    PerformanceNetwork,
    RatesUseTheElapsedTimeBetweenCounterReadings
  )
  {
    // Divide each counter delta by 0.375 s at startup and by 1.25 s once the last second has a preceding sample.
    // Read uses those two spans and measures each packet counter and bytes independently.
    NetHistory history;
    history.Add({.at = 20.0, .sent = 100, .received = 200, .resends = 20, .copies = 30, .bytes = 1000});
    history.Add({.at = 20.375, .sent = 160, .received = 230, .resends = 23, .copies = 36, .bytes = 2500});
    ExpectRates(history.Read(), 160, 80, 8, 16, 4000);

    history.Add({.at = 21.125, .sent = 170, .received = 260, .resends = 25, .copies = 40, .bytes = 3500});
    history.Add({.at = 21.625, .sent = 185, .received = 280, .resends = 28, .copies = 46, .bytes = 5000});
    ExpectRates(history.Read(), 20, 40, 4, 8, 2000);
  }

  TEST(
    PerformanceNetwork,
    ACounterDropDoesNotLookLikeTraffic
  )
  {
    // When a peer leaves and some totals drop, those counters show zero while a counter still rising has a valid rate.
    // Read clamps the drops independently and keeps the received rate at 12 packets/s.
    NetHistory history;
    history.Add({.at = 4.0, .sent = 100, .received = 100, .resends = 12, .copies = 10, .bytes = 2000});
    history.Add({.at = 4.5, .sent = 30, .received = 106, .resends = 3, .copies = 1, .bytes = 400});

    ExpectRates(history.Read(), 0, 12, 0, 0, 0);
  }

  TEST(
    PerformanceNetwork,
    ACounterStartsMeasuringAgainAfterItDrops
  )
  {
    // After a peer leaves, the next increase uses the new baseline. The counter that never fell uses both intervals.
    // Read still compares both counters to the oldest sample and shows 0 sent/s and 16 received/s.
    NetHistory history;
    history.Add({.at = 4.0, .sent = 100, .received = 100});
    history.Add({.at = 4.25, .sent = 30, .received = 106});
    history.Add({.at = 4.5, .sent = 35, .received = 108});

    ExpectRates(history.Read(), 20, 16, 0, 0, 0);
  }

  TEST(
    PerformanceNetwork,
    SwitchingLinkKindStartsFreshInBothDirections
  )
  {
    // A server game starts its own graph and totals. Going back to peers starts fresh again, even with no step rewind.
    // Read clears both ways, then shows server buffer depth or peer steps in hand as appropriate.
    NetHistory history;
    history.Add({.at = 1.0, .pingMs = 15.0f, .sent = 4});
    history.Add({.at = 1.125, .pingMs = 20.0f, .sent = 9, .wait = Wait::Readiness, .waitsFor = "Far"});
    history.Add({.at = 1.25, .pingMs = 40.0f, .server = true, .depth = 2.5, .target = 4, .starved = 7, .bytes = 600});

    const NetReading server = history.Read();
    EXPECT_TRUE(server.last.server);
    EXPECT_EQ(server.last.target, 4);
    EXPECT_EQ(server.last.starved, 7u);
    ExpectColumn(server, 98, 0.0f, -1.0f);
    ExpectColumn(server, 99, 40.0f, 2.5f);
    ExpectRates(server, 0, 0, 0, 0, 0);
    ExpectNoWaits(server);
    EXPECT_DOUBLE_EQ(server.jitterMs, 0.0);

    history.Add({.at = 1.375, .pingMs = 50.0f, .server = true, .depth = 0.0, .target = 4, .starved = 8, .bytes = 800});
    history.Add({.at = 1.5, .pingMs = 10.0f, .sent = 6, .step = 1, .ready = 3});

    const NetReading peer = history.Read();
    EXPECT_FALSE(peer.last.server);
    ExpectColumn(peer, 98, 0.0f, -1.0f);
    ExpectColumn(peer, 99, 10.0f, 3.0f);
    ExpectRates(peer, 0, 0, 0, 0, 0);
    ExpectNoWaits(peer);
    EXPECT_DOUBLE_EQ(peer.jitterMs, 0.0);
  }

  TEST(
    PerformanceNetwork,
    ARewoundStepStartsANewGameWithNewCounters
  )
  {
    // A new game with a lower step and lower counters starts with no history. Its next sample has a valid rate.
    // Read drops the previous game, including its wait, and measures from the new baseline.
    NetHistory history;
    history.Add({.at = 3.0, .pingMs = 55.0f, .sent = 300, .step = 100});
    history.Add({.at = 3.125, .pingMs = 60.0f, .sent = 400, .step = 100, .wait = Wait::Data, .waitsFor = "Far"});
    history.Add({.at = 3.25, .pingMs = 10.0f, .sent = 3, .step = 1, .ready = 2});

    const NetReading fresh = history.Read();
    ExpectColumn(fresh, 98, 0.0f, -1.0f);
    ExpectColumn(fresh, 99, 10.0f, 2.0f);
    ExpectRates(fresh, 0, 0, 0, 0, 0);
    ExpectNoWaits(fresh);
    EXPECT_DOUBLE_EQ(fresh.jitterMs, 0.0);

    history.Add({.at = 3.375, .pingMs = 12.0f, .sent = 8, .step = 2, .ready = 1});
    EXPECT_DOUBLE_EQ(history.Read().sentPerSecond, 40.0);
  }

  TEST(
    PerformanceNetwork,
    JitterAveragesAbsoluteChangesBetweenKnownPings
  )
  {
    // Rise 22, fall 14, hold 0, rise 10. There is no measured change across an unknown ping.
    // Read reports the mean of those four changes, 11.5 ms.
    NetHistory history;
    history.Add({.at = 1.0, .pingMs = 30.0f});
    history.Add({.at = 1.125, .pingMs = 52.0f});
    history.Add({.at = 1.25, .pingMs = 38.0f});
    history.Add({.at = 1.375, .pingMs = 0.0f});
    history.Add({.at = 1.5, .pingMs = 80.0f});
    history.Add({.at = 1.625, .pingMs = 80.0f});
    history.Add({.at = 1.75, .pingMs = 90.0f});

    EXPECT_DOUBLE_EQ(history.Read().jitterMs, 11.5);
  }

  TEST(
    PerformanceNetwork,
    JitterIgnoresAPingOlderThanTheGraph
  )
  {
    // Over the last ten seconds, the known pings changed by 20 ms. Eleven-second-old pings are outside that window.
    // Read includes both old changes and reports (20 + 40 + 20) / 3 ms after the gap.
    NetHistory history;
    history.Add({.at = 1.0, .pingMs = 10.0f});
    history.Add({.at = 1.125, .pingMs = 30.0f});
    EXPECT_DOUBLE_EQ(history.Read().jitterMs, 20.0);

    history.Add({.at = 12.0, .pingMs = 70.0f});
    history.Add({.at = 12.125, .pingMs = 90.0f});

    EXPECT_DOUBLE_EQ(history.Read().jitterMs, 20.0);
  }

  TEST(
    PerformanceNetwork,
    AWaitHasACurrentDurationAndTotalsAfterItEnds
  )
  {
    // Show the named wait from its first stalled interval, count it once, and keep its totals on recovery.
    // Read shows 0.125 s for Far, then 0.375 s for Near, and clears the current wait when a step completes.
    NetHistory history;
    history.Add({.at = 2.0, .pingMs = 20.0f, .step = 10, .ready = 1});
    history.Add({.at = 2.125, .pingMs = 20.0f, .step = 10, .wait = Wait::Data, .waitsFor = "Far"});

    const NetReading began = history.Read();
    EXPECT_EQ(began.waits, 1u);
    EXPECT_DOUBLE_EQ(began.waitedSeconds, 0.125);
    EXPECT_DOUBLE_EQ(began.waitsSince, 0.125);
    EXPECT_EQ(began.waitsFor, "Far");
    ExpectColumn(began, 99, 20.0f, 0.0f, true);

    history.Add({.at = 2.375, .pingMs = 20.0f, .step = 10, .wait = Wait::Answer, .waitsFor = "Near"});
    const NetReading continued = history.Read();
    EXPECT_EQ(continued.waits, 1u);
    EXPECT_DOUBLE_EQ(continued.waitedSeconds, 0.375);
    EXPECT_DOUBLE_EQ(continued.waitsSince, 0.375);
    EXPECT_EQ(continued.waitsFor, "Near");

    history.Add({.at = 2.5, .pingMs = 20.0f, .step = 11, .wait = Wait::Answer, .waitsFor = "Near"});
    const NetReading ended = history.Read();
    EXPECT_EQ(ended.waits, 1u);
    EXPECT_DOUBLE_EQ(ended.waitedSeconds, 0.375);
    EXPECT_DOUBLE_EQ(ended.waitsSince, 0.0);
    EXPECT_TRUE(ended.waitsFor.empty());
    ExpectColumn(ended, 97, 20.0f, 0.0f, true);
    ExpectColumn(ended, 99, 20.0f, 0.0f);

    // A new stall adds its own count and time. The totals still matter after the stalls have left the graph.
    // Read reports two waits totalling 0.5 s after a sample twelve seconds later.
    history.Add({.at = 2.625, .step = 11, .wait = Wait::Readiness, .waitsFor = "Far"});
    history.Add({.at = 14.625, .step = 12, .ready = 1});
    const NetReading later = history.Read();
    EXPECT_EQ(later.waits, 2u);
    EXPECT_DOUBLE_EQ(later.waitedSeconds, 0.5);
    EXPECT_DOUBLE_EQ(later.waitsSince, 0.0);
    EXPECT_TRUE(later.waitsFor.empty());
  }

  TEST(
    PerformanceNetwork,
    AStandingStepNeedsAReasonAndNoStepsInHandToBeAWait
  )
  {
    // A stationary step with work in hand or no named kind of wait does not turn a column red or add wait time.
    // Read leaves the columns unmarked and the wait totals zero in both intervals.
    NetHistory history;
    history.Add({.at = 1.0, .step = 12});
    history.Add({.at = 1.125, .step = 12, .ready = 2, .wait = Wait::Data, .waitsFor = "Far"});
    history.Add({.at = 1.25, .step = 12});

    const NetReading reading = history.Read();
    ExpectNoWaits(reading);
    ExpectColumn(reading, 98, 0.0f, 2.0f);
    ExpectColumn(reading, 99, 0.0f, 0.0f);
  }

  TEST(
    PerformanceNetwork,
    AManualPauseDoesNotCountAsANetworkWait
  )
  {
    // A pause can leave the step and the missing orders unchanged for seconds without counting as a network wait.
    // Read gives a normal latest column and zero count, duration, and current wait.
    NetHistory history;
    history.Add({.at = 1.0, .pingMs = 21.0f, .step = 12});
    history.Add({.at = 3.0, .pingMs = 21.0f, .step = 12, .paused = true, .wait = Wait::Data, .waitsFor = "Far"});

    const NetReading reading = history.Read();
    ExpectNoWaits(reading);
    ExpectColumn(reading, 99, 21.0f, 0.0f);
    EXPECT_TRUE(reading.last.paused);
  }

  TEST(
    PerformanceNetwork,
    AServerGameThatIsPausedWaitsForNobody
  )
  {
    NetHistory history;
    history.Add({.at = 1.0, .server = true, .depth = 2.0, .starved = 7});
    history.Add({.at = 1.125, .server = true, .depth = 0.0, .starved = 8});
    EXPECT_EQ(history.Read().waits, 1u);
    EXPECT_GT(history.Read().waitsSince, 0.0);
    history.Add({.at = 1.25, .paused = true, .server = true, .depth = 0.0, .starved = 8});
    EXPECT_EQ(history.Read().waitsSince, 0.0);
    EXPECT_NEAR(history.Read().waitedSeconds, 0.125, 1e-6);
  }

  TEST(
    PerformanceNetwork,
    AServerWithNothingToShowMarksAWaitWithoutAPlayer
  )
  {
    // An increase in server starvation marks a wait without a player's name. An empty buffer draws at zero.
    // Read marks two consecutive increases as one 0.25 s wait, then clears the active wait when depth recovers.
    NetHistory history;
    history.Add({.at = 1.0, .pingMs = 20.0f, .server = true, .depth = 2.0, .target = 3, .starved = 7});
    history.Add({.at = 1.125, .pingMs = 21.0f, .server = true, .depth = 0.0, .target = 3, .starved = 9});
    history.Add({.at = 1.25, .pingMs = 22.0f, .server = true, .depth = -0.5, .target = 3, .starved = 10});

    const NetReading starved = history.Read();
    EXPECT_EQ(starved.last.starved, 10u);
    EXPECT_EQ(starved.last.target, 3);
    ExpectColumn(starved, 97, 20.0f, 2.0f);
    ExpectColumn(starved, 98, 21.0f, 0.0f, true);
    ExpectColumn(starved, 99, 22.0f, 0.0f, true);
    EXPECT_EQ(starved.waits, 1u);
    EXPECT_DOUBLE_EQ(starved.waitsSince, 0.25);
    EXPECT_DOUBLE_EQ(starved.waitedSeconds, 0.25);
    EXPECT_TRUE(starved.waitsFor.empty());

    history.Add({.at = 1.375, .pingMs = 23.0f, .server = true, .depth = 1.5, .target = 3, .starved = 10});
    const NetReading recovered = history.Read();
    ExpectColumn(recovered, 99, 23.0f, 1.5f);
    EXPECT_EQ(recovered.waits, 1u);
    EXPECT_DOUBLE_EQ(recovered.waitsSince, 0.0);
    EXPECT_DOUBLE_EQ(recovered.waitedSeconds, 0.25);
    EXPECT_TRUE(recovered.waitsFor.empty());
  }

  TEST(
    PerformanceNetwork,
    AServerWaitContinuesWhileTheSameStepIsStillMissing
  )
  {
    // If the display is still waiting for the same missing step, the player should see one wait growing to 0.25 s.
    // The server counts a missing step once. Read treats the unchanged count as recovery and keeps only 0.125 s.
    NetHistory history;
    history.Add({.at = 1.0, .server = true, .depth = 1.0, .starved = 7});
    history.Add({.at = 1.125, .server = true, .depth = 0.0, .starved = 9});
    EXPECT_DOUBLE_EQ(history.Read().waitsSince, 0.125);

    history.Add({.at = 1.25, .server = true, .depth = 0.0, .starved = 9});
    const NetReading waiting = history.Read();
    EXPECT_EQ(waiting.waits, 1u);
    EXPECT_DOUBLE_EQ(waiting.waitsSince, 0.25);
    EXPECT_DOUBLE_EQ(waiting.waitedSeconds, 0.25);
    EXPECT_TRUE(waiting.waitsFor.empty());
    ExpectColumn(waiting, 99, 0.0f, 0.0f, true);
  }

  TEST(
    PerformanceNetwork,
    ClearErasesTheGraphCountersAndAnActiveWait
  )
  {
    // Clearing should leave the same blank reading as opening the panel anew. The next sample starts from scratch.
    // Read delivers an empty graph and zero totals, and the first new sample carries no old rate, jitter, or wait.
    NetHistory history;
    history.Add({.at = 1.0, .pingMs = 21.0f, .sent = 15, .step = 10});
    history.Add({.at = 1.125, .pingMs = 40.0f, .sent = 50, .step = 10, .wait = Wait::Answer, .waitsFor = "Far"});
    history.Clear();

    const NetReading cleared = history.Read();
    ASSERT_EQ(cleared.columns.size(), 100u);
    for (std::size_t column = 0; column < cleared.columns.size(); ++column) {
      ExpectColumn(cleared, column, 0.0f, -1.0f);
    }
    ExpectRates(cleared, 0, 0, 0, 0, 0);
    ExpectNoWaits(cleared);
    EXPECT_DOUBLE_EQ(cleared.jitterMs, 0.0);
    EXPECT_DOUBLE_EQ(cleared.last.at, 0.0);
    EXPECT_EQ(cleared.last.sent, 0u);

    history.Add({.at = 1.25, .pingMs = 10.0f, .sent = 200, .step = 10, .ready = 2});
    const NetReading fresh = history.Read();
    ExpectColumn(fresh, 98, 0.0f, -1.0f);
    ExpectColumn(fresh, 99, 10.0f, 2.0f);
    ExpectRates(fresh, 0, 0, 0, 0, 0);
    ExpectNoWaits(fresh);
    EXPECT_DOUBLE_EQ(fresh.jitterMs, 0.0);
  }

  /**
   * Three links in the order of their ids. The lobby cut the first one's name to 24 bytes, and the second one's login
   * is just that name.
   */
  std::array<moho::SNetlinkPeerInfo, 3> LinksWithACutName()
  {
    std::array<moho::SNetlinkPeerInfo, 3> links;
    links[0] = {.id = 42, .login = "abcdefghijklmnopqrstuvwxy", .connected = true, .localType = "relay"};
    links[0].resends = 5;
    links[0].received = 100;
    links[0].lossPercent = 1.5;
    links[1] = {.id = 77, .login = "abcdefghijklmnopqrstuvwx", .connected = true};
    links[1].resends = 900;
    links[1].received = 100;
    links[1].lossPercent = 30.0;
    links[1].onSteam = true;
    links[2] = {.id = 90, .login = "Far", .connected = true};
    links[2].resends = 7;
    return links;
  }

  void ExpectLinkOf(
    const std::string& name,
    const std::int64_t uid,
    const Player& expected
  )
  {
    SCOPED_TRACE(uid);
    Player player{.name = name};
    ReadPlayerLink(player, LinksWithACutName(), uid);
    EXPECT_DOUBLE_EQ(player.lossPercent, expected.lossPercent);
    EXPECT_EQ(player.resends, expected.resends);
    EXPECT_EQ(player.relayed, expected.relayed);
    EXPECT_EQ(player.steam, expected.steam);
  }

  TEST(
    PlayerLink,
    ARenamedPlayersRowShowsTheirOwnLink
  )
  {
    ExpectLinkOf("abcdefghijklmnopqrstuvwx", 42, {.lossPercent = 1.5, .relayed = true, .resends = 5});
    ExpectLinkOf("abcdefghijklmnopqrstuv.1", 77, {.lossPercent = 30.0, .steam = true, .resends = 900});
    ExpectLinkOf("Far", 90, {.resends = 7}); // nothing received: the loss isn't known
  }

  TEST(
    PlayerLink,
    NoLinkOrOneThatIsDownCountsNothing
  )
  {
    for (const std::int64_t uid : {0, 41, 43, 91}) {
      ExpectLinkOf("abcdefghijklmnopqrstuvwx", uid, {});
    }
    std::array<moho::SNetlinkPeerInfo, 3> links = LinksWithACutName();
    links[0].connected = false;
    Player player;
    ReadPlayerLink(player, links, 42);
    EXPECT_DOUBLE_EQ(player.lossPercent, -1.0);
    EXPECT_EQ(player.resends, 0u);
    EXPECT_FALSE(player.relayed);
    ReadPlayerLink(player, {}, 42);
    EXPECT_EQ(player.resends, 0u);
  }
} // namespace
