// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The formulas of the network model (tools/netmodel/Model.h) against their own draws, and against figures that it gave
// when the documents were written.

#include "netmodel/Measure.h"
#include "netmodel/Model.h"
#include "netmodel/Numbers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <future>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace
{
  using namespace scfa::netmodel;

  JsonNode RunOf(
    const std::string& text
  )
  {
    return scfa::online::ParseJson(text).value();
  }

  TEST(
    NetModel,
    GilbertElliottLongRunLoss
  )
  {
    // Draw the chain as the bench's Wire does and compare its loss rate and loss-after-loss with the formulas.
    Link link;
    link.loss = 0.03;
    link.burst = 2.0;
    const double a = 1.0 / link.burst;
    const double c = link.loss / link.burst / (1.0 - link.loss);
    Rng rng(3);
    bool bad = false;
    bool before = false;
    int lost = 0;
    int pairs = 0;
    int lostAfterLost = 0;
    const int n = 2'000'000;
    for (int i = 0; i < n; ++i) {
      bad = bad ? rng.Unit() >= a : rng.Unit() < c;
      lost += bad ? 1 : 0;
      pairs += before ? 1 : 0;
      lostAfterLost += before && bad ? 1 : 0;
      before = bad;
    }
    EXPECT_NEAR(static_cast<double>(lost) / n, 0.03, 0.002);
    EXPECT_NEAR(static_cast<double>(lostAfterLost) / pairs, link.LossAfterLoss(1.0), 0.01);
  }

  TEST(
    NetModel,
    ShippedResendSchedule
  )
  {
    Link link;
    link.latency = 40.0;
    Shipped s;
    s.sendDelay = 25.0;
    s.fastPings = 1.15;
    s.fastAck = 5.0;
    s.ackDelay = 25.0;
    s.minResend = 100.0;
    s.maxResend = 1000.0;
    s.bias = 25.0;
    s.mult = 1.0;
    s.rate = 2048.0;
    s.backlog = 2048.0;
    const Copies c = ShippedCopies(link, s);
    // ping = 80 + 25: the ack's 25 ms come before the peer's own beat, which leaves 100 - 40 = 60 ms after ours
    // arrives. So base = 130: resends at 130, +260, +520, +1000.
    EXPECT_EQ(c.at[1], 130.0);
    EXPECT_EQ(c.at[2], 390.0);
    EXPECT_EQ(c.at[3], 910.0);
    EXPECT_EQ(c.at[4], 1910.0);
  }

  TEST(
    NetModel,
    RacingCopiesMatchASimulation
  )
  {
    // Three copies 30 ms apart over a link that reorders, losses in runs: the formula's F_D against copies drawn one by
    // one (loss chain per datagram, one other datagram between copies).
    Link link;
    link.latency = 50.0;
    link.jitter = 40.0;
    link.loss = 0.2;
    link.burst = 2.0;
    link.share = 1.0;
    link.reorder = true;
    const Copies c{{0.0, 30.0, 60.0}, 1.0 / 30.0};
    const Dist d = Delivery(link, c, 0.0);
    const double toGood = 1.0 / link.burst;
    const double toBad = link.loss / link.burst / (1.0 - link.loss);
    Rng rng(11);
    bool bad = rng.Unit() < link.loss;
    const auto step = [&] {
      bad = bad ? rng.Unit() >= toGood : rng.Unit() < toBad;
    };
    const int n = 400'000;
    int late = 0;
    for (int i = 0; i < n; ++i) {
      double first = kInfinity;
      for (std::size_t k = 0; k < c.at.size(); ++k) {
        if (k > 0) {
          step();
          step();
        }
        if (!bad) {
          first = std::min(first, c.at[k] + 10.0 + 80.0 * rng.Unit());
        }
      }
      late += first > 60.0 ? 1 : 0;
      step();
    }
    EXPECT_NEAR(d.Tail(60.0), static_cast<double>(late) / n, 0.01);
  }

  TEST(
    NetModel,
    FirstOrderStallMatchesTheRecursionWhenLossesAreRare
  )
  {
    // Rare late beats freeze the game one at a time: 600 E[(D - lag)+] against the pacing recursion.
    Dist d;
    d.AddPoint(50.0, 0.995);
    d.AddPoint(700.0, 0.005);
    const std::vector<double> cdf = d.Cdf();
    Rng rng(5);
    std::vector<double> delays(200'000);
    for (double& delay : delays) {
      delay = Sample(cdf, rng);
    }
    const double perMin = Pace(delays, 300.0).ms / (static_cast<double>(delays.size()) * kBeatMs / 60'000.0);
    const double formula = 600.0 * d.Excess(300.0);
    EXPECT_NEAR(perMin / formula, 1.0, 0.05);
  }

  TEST(
    NetModel,
    EchoWatchdogDropsAtHeavyLossOnlyWithoutAliveData
  )
  {
    // 16 % on every home connection: a crossing loses 1 - 0.84^2; 4 players, 6 links.
    const double p = 1.0 - 0.84 * 0.84;
    Link link = Link::FromRun(RunOf(R"({"loss": 0, "echo": 1})"));
    link.loss = p;
    EXPECT_NEAR(EchoDropMsPerMin(link, 4) / kEchoReconnectMs, 0.362, 0.005);
    link.loss = 1.0 - 0.95 * 0.95; // 5 %: about one drop in 220 hours
    EXPECT_LT(EchoDropMsPerMin(link, 4) / kEchoReconnectMs, 1e-3);
    link.loss = p;
    link.aliveData = true;
    EXPECT_EQ(EchoDropMsPerMin(link, 4), 0.0);
  }

  TEST(
    NetModel,
    PacingWithoutLossesHasNoStall
  )
  {
    std::vector<double> delays(1000, 40.0);
    const Stall clean = Pace(delays, 100.0);
    EXPECT_EQ(clean.ms, 0.0);
    EXPECT_EQ(clean.pauses, 0u);
    delays[500] = 340.0; // one beat 240 ms past a 100 ms lag
    const Stall late = Pace(delays, 100.0);
    EXPECT_NEAR(late.ms, 240.0, 1e-9);
    EXPECT_EQ(late.pauses, 1u);
  }

  TEST(
    NetModel,
    AcknowledgementsInTheStreamHoldBeatsOnlyUnderLoss
  )
  {
    // Native ICE, four players, the beat round: with acknowledgements riding ahead of the beats in each ordered stream,
    // a lost one holds the beat behind it, so more beats come late; on a clean line nothing changes.
    const scfa::netmodel::Setup setup = SetupFromRun(RunOf(R"({"carrier": "channel"})")).value();
    const auto predicted = [&setup](const double loss, const bool acks) {
      Link link;
      link.latency = 50.0;
      link.loss = loss;
      link.share = 3.0;
      link.reorder = true;
      link.ackRound = true;
      link.streamAcks = acks;
      return PredictLockstep(link, setup, 4, {}, std::nullopt);
    };
    // Each takes some seconds, so they run side by side.
    auto cleanWithout = std::async(std::launch::async, predicted, 0.0, false);
    auto cleanWith = std::async(std::launch::async, predicted, 0.0, true);
    auto lossyWithout = std::async(std::launch::async, predicted, 0.36, false);
    auto lossyWith = std::async(std::launch::async, predicted, 0.36, true);
    EXPECT_EQ(StallAt(cleanWithout.get().byLagAhead, 500.0), 0.0);
    EXPECT_EQ(StallAt(cleanWith.get().byLagAhead, 500.0), 0.0);
    // The acknowledgements' own datagrams also find the link's losses sooner, so the time frozen can come out either
    // way (more with the other links' datagrams counted as this link's, as before 2026-12-08; less without them). More
    // beats 80-200 ms late:
    EXPECT_GT(lossyWith.get().wireBands[0], lossyWithout.get().wireBands[0] + 0.03);
  }

  TEST(
    NetModel,
    IssueThreadRunsAheadWhileABeatIsLate
  )
  {
    // On time: the same as `Pace`, and an order is on screen 500-600 ms after it was given at a 500 ms lag.
    std::vector<double> delays(2000, 40.0);
    AheadStall clean = PaceAhead(delays, 500.0, kAheadBeats);
    EXPECT_EQ(clean.stall.ms, 0.0);
    EXPECT_EQ(clean.stall.pauses, 0u);
    std::ranges::sort(clean.orders);
    EXPECT_NEAR(clean.orders[clean.orders.size() / 2], 550.0, 25.0);
    // One beat 3 s late: the thread issues the next beats while it waits, 20 past the last one run and no more, so the
    // orders given during the wait come out up to about 2.5 s later than on time.
    delays[1000] = 3040.0;
    const AheadStall late = PaceAhead(delays, 500.0, kAheadBeats);
    EXPECT_NEAR(late.stall.ms, Pace(delays, 500.0).ms, 1e-9); // one late beat: the same stall either way
    const double worst = std::ranges::max(late.orders);
    EXPECT_GT(worst, 3000.0);
    EXPECT_LT(worst, 3600.0);
  }

  /**
   * A run of `carrier` on a link that loses 3 % in runs of two.
   */
  JsonNode LossyRun(
    const std::string& carrier,
    const std::string& more
  )
  {
    return RunOf(
      R"({"latency": 80, "jitter": 30, "loss": 0.03, "burst": 2, "carrier": ")" + carrier + R"(", )" + more + "}"
    );
  }

  /**
   * The figures of docs/measurements rest on the model, so a change that moves these has to say so there. They are what
   * the program gave when the documents were written.
   */
  TEST(
    NetModel,
    PredictsWhatItPredictedForTheDocuments
  )
  {
    struct Expected
    {
      JsonNode run;
      double p50;
      double p99;
      double stall;
      double stallAhead;
      double lagNeeded;
      double datagrams;
    };
    const Expected all[] = {
      {LossyRun(
         "plain",
         R"("convars": {"net_FastRetransmit": "0", "net_MaxSendRate": "2048", "net_MaxBacklog": "2048",
           "net_DuplicateGapMs": "0"})"
       ),
       107.25,
       335.75,
       482.781724,
       497.444,
       750.0,
       10.6260296},
      {LossyRun("plain", R"("flush": 1)"), 82.25, 198.75, 27.2602872, 42.9035, 450.0, 40.1092841},
      {LossyRun("channel", R"("flush": 1)"), 82.25, 135.25, 0.599692631, 0.0, 225.0, 50.1369978},
    };
    for (const Expected& one : all) {
      SCOPED_TRACE(scfa::online::ToJson(one.run));
      const LockstepPrediction p =
        PredictLockstep(Link::FromRun(one.run), SetupFromRun(one.run).value(), 2, {}, std::nullopt);
      EXPECT_NEAR(p.p50, one.p50, 0.01);
      EXPECT_NEAR(p.streamP99, one.p99, 0.01);
      EXPECT_NEAR(StallAt(p.byLag, 500.0), one.stall, 0.01);
      EXPECT_NEAR(StallAt(p.byLagAhead, 500.0), one.stallAhead, 0.01);
      EXPECT_NEAR(p.lagNeeded.value_or(kNan), one.lagNeeded, 0.01);
      EXPECT_NEAR(p.datagramsPerS, one.datagrams, 0.01);
    }

    const JsonNode run = LossyRun("server", R"("flush": 1, "view": 1000)");
    const ServerPrediction p =
      PredictServer(Link::FromRun(run), std::get<Server>(SetupFromRun(run).value()), {}, std::nullopt);
    EXPECT_NEAR(p.orderP50, 492.25, 0.01);
    EXPECT_NEAR(p.orderP99, 800.75, 0.01);
    EXPECT_NEAR(p.viewP99, 372.75, 0.01);
    EXPECT_NEAR(p.depth, 2.58026937, 0.0001);
    EXPECT_NEAR(p.stallPerMin, 49.0113022, 0.01);
    EXPECT_NEAR(p.downKbs, 11.11885, 0.0001);
  }
} // namespace
