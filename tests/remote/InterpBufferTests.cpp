// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation, server mode (plan WP10.9, WPR.14): the server-mode client's interpolation buffer
// (src/remote/client/InterpBuffer.h), its beat synthesis (BeatSynthesis.h) and the display model both run under
// (DisplayModel.h), on scripted view arrivals: steady, jittery, bursts behind a lost datagram, a lone late view, a cut.
// No engine and no game: the model plays the session's clock as `CWldSession::SessionFrame` runs it.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <print>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "remote/client/BeatSynthesis.h"
#include "remote/client/DisplayModel.h"
#include "remote/client/GameTick.h"
#include "remote/client/InterpBuffer.h"

namespace
{
  using scfa::remote::client::CBeatSynthesizer;
  using scfa::remote::client::CGameTick;
  using scfa::remote::client::CInterpBuffer;
  using scfa::remote::client::DescribeDisplayRun;
  using scfa::remote::client::EBeatKind;
  using scfa::remote::client::EDisplayPolicy;
  using scfa::remote::client::ExtrapolateTransform;
  using scfa::remote::client::RunDisplayModel;
  using scfa::remote::client::SDisplayRun;
  using scfa::remote::client::SInterpConfig;
  using scfa::remote::client::SLongFrame;
  using scfa::remote::client::SSynthTransform;
  using scfa::remote::client::SSynthUpdate;
  using scfa::remote::client::SViewArrival;

  constexpr double kBeat = 0.1;
  constexpr double kTransit = 0.04; // the quickest a view crosses the link

  /**
   * A small deterministic generator, the same numbers on every platform.
   */
  class CNoise
  {
  public:
    explicit CNoise(
      std::uint32_t seed
    )
      : mState(seed != 0u ? seed : 1u)
    {}
    /**
     * In [0, 1).
     */
    double Next()
    {
      mState ^= mState << 13u;
      mState ^= mState >> 17u;
      mState ^= mState << 5u;
      return static_cast<double>(mState) / 4294967296.0;
    }

  private:
    std::uint32_t mState;
  };

  /**
   * `beats` views, beat b built at b * 0.1 s on the server's clock and arriving `kTransit` plus `lateness(b)` later.
   */
  std::vector<SViewArrival> Schedule(
    const int beats,
    const std::function<double(int)>& lateness
  )
  {
    std::vector<SViewArrival> out;
    double previous = 0.0;
    for (int beat = 0; beat < beats; ++beat) {
      SViewArrival arrival;
      arrival.beat = beat;
      arrival.serverSeconds = beat * kBeat;
      arrival.localSeconds = std::max(previous, 100.0 + arrival.serverSeconds + kTransit + lateness(beat));
      previous = arrival.localSeconds;
      out.push_back(arrival);
    }
    return out;
  }

  /**
   * As `Schedule`, from a server that builds `pace` of the game speed's beats a second (0.93: a beat every 107.5 ms).
   */
  std::vector<SViewArrival> PacedSchedule(
    const int beats,
    const double pace,
    const std::function<double(int)>& lateness
  )
  {
    std::vector<SViewArrival> out = Schedule(beats, lateness);
    double previous = 0.0;
    for (SViewArrival& arrival : out) {
      arrival.serverSeconds = arrival.beat * kBeat / pace;
      arrival.localSeconds = std::max(previous, 100.0 + arrival.serverSeconds + kTransit + lateness(arrival.beat));
      previous = arrival.localSeconds;
    }
    return out;
  }

  SInterpConfig Adaptive()
  {
    return SInterpConfig{};
  }

  SInterpConfig NoSynthesis()
  {
    SInterpConfig config;
    config.synthBeats = 0;
    return config;
  }

  SInterpConfig Off()
  {
    SInterpConfig config;
    config.enabled = false;
    return config;
  }

  SDisplayRun Play(
    const std::vector<SViewArrival>& arrivals,
    const EDisplayPolicy policy,
    const SInterpConfig& config,
    const char* label
  )
  {
    const SDisplayRun run = RunDisplayModel(arrivals, policy, config);
    std::println("MODEL {}", DescribeDisplayRun(label, run));
    return run;
  }

  // ---- the buffer's stamps --------------------------------------------------------------------------------------

  TEST(
    InterpBuffer,
    MadeUpBeatsThenCatchUpThenReal
  )
  {
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    double now = 0.0;
    for (int beat = 0; beat < 3; ++beat) {
      const auto stamp = buffer.OnView(beat, beat * kBeat, now);
      EXPECT_EQ(stamp.kind, EBeatKind::Real);
      EXPECT_EQ(stamp.tick, beat);
      EXPECT_TRUE(stamp.advanced);
      buffer.OnTaken(stamp, now);
      now += kBeat;
    }
    // Two beats may be made up past the last real one (beat 2), then the picture stands still.
    const auto first = buffer.OnUnderrun(now);
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->kind, EBeatKind::Synthesized);
    EXPECT_EQ(first->tick, 3);
    EXPECT_EQ(first->beat, 2);
    EXPECT_EQ(first->ahead, 1);
    buffer.OnTaken(*first, now);
    now += kBeat;
    const auto second = buffer.OnUnderrun(now);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->tick, 4);
    EXPECT_EQ(second->ahead, 2);
    buffer.OnTaken(*second, now);
    now += kBeat;
    EXPECT_FALSE(buffer.OnUnderrun(now).has_value());
    EXPECT_FALSE(buffer.OnUnderrun(now + 0.016).has_value()); // the next frame: the same display tick, counted once
    EXPECT_EQ(buffer.Stats().underruns, 3u);
    EXPECT_EQ(buffer.Stats().synthesized, 2u);
    EXPECT_EQ(buffer.Stats().stalls, 1u);

    // The real beats 3 and 4 come for ticks already shown: no display time, at the tick shown; 5 is real again.
    now += 0.05;
    const auto three = buffer.OnView(3, 0.3, now);
    EXPECT_EQ(three.kind, EBeatKind::CatchUp);
    EXPECT_FALSE(three.advanced);
    EXPECT_EQ(three.tick, 4);
    EXPECT_EQ(three.beat, 3);
    const auto four = buffer.OnView(4, 0.4, now);
    EXPECT_EQ(four.kind, EBeatKind::CatchUp);
    EXPECT_EQ(four.tick, 4);
    const auto five = buffer.OnView(5, 0.5, now);
    EXPECT_EQ(five.kind, EBeatKind::Real);
    EXPECT_TRUE(five.advanced);
    EXPECT_EQ(five.tick, 5);
    buffer.OnTaken(three, now);
    buffer.OnTaken(four, now);
    buffer.OnTaken(five, now);
    EXPECT_EQ(buffer.Stats().catchUps, 2u);
    EXPECT_EQ(buffer.Stats().lateViews, 3u);              // 3, 4 and 5 all came after the display asked for their tick
    EXPECT_NEAR(buffer.Stats().longestStall, 0.05, 1e-9); // from the refused tick to the real beat 5
  }

  /**
   * A view through the buffer and the game's tick, as the driver takes it.
   */
  CGameTick::SStamp View(
    CInterpBuffer& buffer,
    CGameTick& game,
    const int beat,
    const bool ticked,
    const int stood = -1
  )
  {
    const double now = beat * kBeat;
    game.OnView(beat, ticked, stood);
    const auto stamp = buffer.OnView(beat, now, now);
    buffer.OnTaken(stamp, now);
    return game.Stamp(stamp.tick, stamp.advanced);
  }

  TEST(
    GameTick,
    StandingBeatsGiveNoTickAndNoDisplayTime
  )
  {
    for (const bool said : {true, false}) {
      CInterpBuffer buffer;
      buffer.Configure(Adaptive());
      CGameTick game;
      int beat = 0;
      int stood = 0;
      const auto view = [&](const bool ticked) {
        stood += ticked || beat == 0 ? 0 : 1;
        return View(buffer, game, beat++, ticked, said ? stood : -1);
      };
      // The game's opening beat, at tick 0 before the sim has run, then five ticked ones.
      EXPECT_EQ(view(false).tick, 0);
      for (int tick = 1; tick <= 5; ++tick) {
        const auto stamp = view(true);
        EXPECT_EQ(stamp.tick, tick);
        EXPECT_TRUE(stamp.advanced);
      }
      for (int i = 0; i < 20; ++i) {
        const auto stamp = view(false);
        EXPECT_EQ(stamp.tick, 5);
        EXPECT_FALSE(stamp.advanced);
      }
      for (int tick = 6; tick <= 10; ++tick) {
        const auto stamp = view(true);
        EXPECT_EQ(stamp.tick, tick);
        EXPECT_TRUE(stamp.advanced);
      }
    }
  }

  TEST(
    GameTick,
    ABeatMadeUpBeforeThePauseKeepsItsTick
  )
  {
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    CGameTick game;
    for (int beat = 0; beat <= 5; ++beat) {
      (void)View(buffer, game, beat, true, 0);
    }
    const auto made = buffer.OnUnderrun(6 * kBeat);
    ASSERT_TRUE(made.has_value());
    EXPECT_EQ(game.Stamp(made->tick, made->advanced).tick, 6);
    // The game paused after beat 5: the made-up tick stays shown, and the ticks don't go back.
    for (int beat = 6; beat <= 10; ++beat) {
      const auto stamp = View(buffer, game, beat, false, beat - 5);
      EXPECT_EQ(stamp.tick, 6);
      EXPECT_FALSE(stamp.advanced);
    }
    const auto resumed = View(buffer, game, 11, true, 5); // the sim's tick 6, shown already
    EXPECT_EQ(resumed.tick, 6);
    EXPECT_FALSE(resumed.advanced);
    const auto next = View(buffer, game, 12, true, 5);
    EXPECT_EQ(next.tick, 7);
    EXPECT_TRUE(next.advanced);
  }

  TEST(
    GameTick,
    AClientThatJoinsLateTakesTheServersCount
  )
  {
    CGameTick game;
    game.OnView(1000, true, 200);
    EXPECT_EQ(game.Of(1000), 800);
    game.OnView(1001, true, -1); // a plain running beat says nothing
    EXPECT_EQ(game.Of(1001), 801);
  }

  TEST(
    InterpBuffer,
    AStandingGameKeepsTheDepthForASecondAtMost
  )
  {
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    for (int beat = 0; beat <= 5; ++beat) {
      buffer.OnTaken(buffer.OnView(beat, beat * kBeat, beat * kBeat), beat * kBeat);
    }
    const std::int32_t depth = buffer.TargetDepth();
    ASSERT_GE(depth, 1);
    const double now = 5 * kBeat;
    EXPECT_TRUE(buffer.HoldStanding(5 - depth + 1, now));
    EXPECT_FALSE(buffer.HoldStanding(5 - depth, now));
    EXPECT_FALSE(buffer.HoldStanding(5 - depth + 1, now + CInterpBuffer::kMostHoldSeconds));
  }

  TEST(
    InterpBuffer,
    NoBeatIsMadeUpWhileThePictureIsToldToWait
  )
  {
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    double now = 0.0;
    for (int beat = 0; beat < 3; ++beat) {
      const auto stamp = buffer.OnView(beat, beat * kBeat, now);
      buffer.OnTaken(stamp, now);
      now += kBeat;
    }
    // The caller expects a pause: the picture stands on the last real beat, and the wait counts as a stall.
    EXPECT_FALSE(buffer.OnUnderrun(now, false).has_value());
    EXPECT_FALSE(buffer.OnUnderrun(now + 0.016, false).has_value());
    EXPECT_EQ(buffer.Stats().synthesized, 0u);
    EXPECT_EQ(buffer.Stats().underruns, 1u);
    EXPECT_EQ(buffer.Stats().stalls, 1u);

    // The next real beat is shown as it comes: nothing to catch up, as no tick was made up.
    now += 0.05;
    const auto three = buffer.OnView(3, 0.3, now);
    EXPECT_EQ(three.kind, EBeatKind::Real);
    EXPECT_TRUE(three.advanced);
    EXPECT_EQ(three.tick, 3);
    buffer.OnTaken(three, now);
    EXPECT_EQ(buffer.Stats().catchUps, 0u);

    // Once the wait is lifted, beats are made up again as before.
    now += kBeat;
    const auto made = buffer.OnUnderrun(now);
    ASSERT_TRUE(made.has_value());
    EXPECT_EQ(made->kind, EBeatKind::Synthesized);
    EXPECT_EQ(made->tick, 4);
  }

  TEST(
    InterpBuffer,
    SwitchesOffAndFixed
  )
  {
    CNoise noise(7u);
    const auto arrivals = Schedule(600, [&noise](int) {
      return noise.Next() * 0.5; // up to 500 ms late
    });
    CInterpBuffer off;
    off.Configure(Off());
    CInterpBuffer fixed;
    SInterpConfig fixedConfig;
    fixedConfig.adaptive = false;
    fixedConfig.floorBeats = 2;
    fixed.Configure(fixedConfig);
    CInterpBuffer capped;
    SInterpConfig cappedConfig;
    cappedConfig.maxBeats = 3;
    capped.Configure(cappedConfig);
    for (const SViewArrival& arrival : arrivals) {
      for (CInterpBuffer* const buffer : {&off, &fixed, &capped}) {
        buffer->OnTaken(
          buffer->OnView(arrival.beat, arrival.serverSeconds, arrival.localSeconds), arrival.localSeconds
        );
      }
      EXPECT_EQ(off.TargetDepth(), 0);
      EXPECT_EQ(fixed.TargetDepth(), 2);
      EXPECT_LE(capped.TargetDepth(), 3);
    }
    EXPECT_EQ(capped.TargetDepth(), 3);
    EXPECT_GT(off.Stats().lateness95Ms, 300.0); // measured either way, for the log
    EXPECT_FALSE(off.OnUnderrun(1000.0).has_value());
  }

  // ---- the server's pace ------------------------------------------------------------------------------------------

  TEST(
    InterpBuffer,
    AServerUnderTheGameSpeedIsShownFromItsViews
  )
  {
    // A server at 93 % of the game speed (a loaded machine, a host that waits for its players), views 0-20 ms late:
    // the display follows its pace. Steered by the depth alone it ran over two beats ahead of the views, each beat
    // on the screen made up and its view applied late.
    CNoise noise(5u);
    const auto arrivals = PacedSchedule(1800, 0.93, [&noise](int) {
      return noise.Next() * 0.02;
    });
    const SDisplayRun run = Play(arrivals, EDisplayPolicy::Buffered, Adaptive(), "server at 93 % adaptive");
    EXPECT_EQ(run.mostTarget, 1);
    EXPECT_LE(run.synthesized, 10u); // while the pace is being measured, the first second
    EXPECT_LE(run.catchUps, 10u);
    EXPECT_EQ(run.jumpFrames, 0u);
    EXPECT_LE(run.stallEvents, 2u);
    EXPECT_GE(run.ticksShown, 1780u);
    EXPECT_NEAR(run.buffer.serverPace, 0.93, 0.005);
    // One beat behind the views, as with a server on time.
    EXPECT_GT(run.meanDelayMs, 60.0);
    EXPECT_LT(run.meanDelayMs, 160.0);
  }

  TEST(
    InterpBuffer,
    AServerFarUnderTheGameSpeedIsFollowedToo
  )
  {
    // 80 % is past what the session's skew can slow the display by (15 %): the pace is a rate of its own, so the
    // display still holds its beat behind the views.
    CNoise noise(6u);
    const auto arrivals = PacedSchedule(1200, 0.80, [&noise](int) {
      return noise.Next() * 0.02;
    });
    const SDisplayRun run = Play(arrivals, EDisplayPolicy::Buffered, Adaptive(), "server at 80 % adaptive");
    EXPECT_NEAR(run.buffer.serverPace, 0.80, 0.005);
    EXPECT_EQ(run.mostTarget, 1);
    // All in the first seconds: the pace isn't known yet, the display runs ahead, and then falls back to its place.
    EXPECT_LE(run.synthesized, 40u);
    EXPECT_LE(run.catchUps, 40u);
    EXPECT_EQ(run.jumpFrames, 0u);
    EXPECT_GE(run.ticksShown, 1180u);
  }

  TEST(
    InterpBuffer,
    AServerCatchingUpIsFollowedToo
  )
  {
    // 5 % over the game speed (a server making up for a hitch): the display hurries with it and holds its one beat.
    const auto arrivals = PacedSchedule(1200, 1.05, [](int) {
      return 0.0;
    });
    const SDisplayRun run = Play(arrivals, EDisplayPolicy::Buffered, Adaptive(), "server at 105 % adaptive");
    EXPECT_EQ(run.synthesized, 0u);
    EXPECT_EQ(run.stallFrames, 0u);
    EXPECT_LE(run.jumpFrames, 2u);
    EXPECT_NEAR(run.buffer.serverPace, 1.05, 0.005);
    EXPECT_LT(run.meanDelayMs, 160.0);
  }

  TEST(
    InterpBuffer,
    AShortServerHitchIsNoPaceToFollow
  )
  {
    // A server on time that stands for 0.4 s once (one heavy beat) and goes on at the game speed.
    auto arrivals = Schedule(900, [](int) {
      return 0.0;
    });
    for (SViewArrival& arrival : arrivals) {
      if (arrival.beat >= 300) {
        arrival.serverSeconds += 0.4;
        arrival.localSeconds += 0.4;
      }
    }
    const SDisplayRun run = Play(arrivals, EDisplayPolicy::Buffered, Adaptive(), "server standing 0.4 s once");
    double worst = 0.0; // a beat's display start behind its view's quickest arrival, from the hitch on
    double last = 0.0;  // the same, over the last 100 beats
    for (const auto& shown : run.shown) {
      const auto& arrival = arrivals[static_cast<std::size_t>(shown.beat)];
      const double delay = shown.seconds - (100.0 + arrival.serverSeconds + kTransit);
      worst = shown.beat >= 300 ? std::max(worst, delay) : worst;
      last = shown.beat >= 800 ? std::max(last, delay) : last;
    }
    // The gap stays in the pace for its 30 views: the display gives the lost time up over them instead of running
    // into the views beat after beat (36 made up without the pace), at most a beat further behind meanwhile.
    EXPECT_LE(run.synthesized, 16u);
    EXPECT_LE(run.stallEvents, 1u);
    EXPECT_EQ(run.jumpFrames, 0u);
    EXPECT_LT(worst, 0.25);
    EXPECT_LT(last, 0.16);
    EXPECT_NEAR(run.buffer.serverPace, 1.0, 0.005);
  }

  TEST(
    InterpBuffer,
    ThePaceIsMeasuredOnTheServersClock
  )
  {
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    // On time on the server's clock, however late and bunched the views come: no pace to follow.
    CNoise noise(9u);
    double now = 100.0;
    for (int beat = 0; beat < 200; ++beat) {
      now = std::max(now, 100.0 + beat * kBeat + noise.Next() * 0.3);
      const auto stamp = buffer.OnView(beat, beat * kBeat, now);
      buffer.OnTaken(stamp, now);
    }
    EXPECT_NEAR(buffer.ServerPace(), 1.0, 1e-9);

    // A gap the server stood in (a pause of 8 s) is no pace: it is on time before and after.
    double server = 200 * kBeat + 8.0;
    now += 8.0;
    for (int beat = 200; beat < 230; ++beat) {
      const auto stamp = buffer.OnView(beat, server, now);
      buffer.OnTaken(stamp, now);
      EXPECT_NEAR(buffer.ServerPace(), 1.0, 1e-9) << "beat " << beat;
      server += kBeat;
      now += kBeat;
    }

    // A slow stretch shows within the window, and goes with it.
    for (int beat = 230; beat < 290; ++beat) {
      server += kBeat / 0.8;
      now += kBeat / 0.8;
      const auto stamp = buffer.OnView(beat, server, now);
      buffer.OnTaken(stamp, now);
    }
    EXPECT_NEAR(buffer.ServerPace(), 0.8, 0.005);

    // Another game speed: what was measured at the old one is dropped, and nothing is steered until it is measured.
    buffer.SetBeatSeconds(0.05);
    EXPECT_NEAR(buffer.ServerPace(), 1.0, 1e-9);
    for (int beat = 290; beat < 290 + static_cast<int>(CInterpBuffer::kPaceWarmup) + 2; ++beat) {
      server += 0.05;
      now += 0.05;
      const auto stamp = buffer.OnView(beat, server, now);
      buffer.OnTaken(stamp, now);
    }
    EXPECT_NEAR(buffer.ServerPace(), 1.0, 1e-6);
  }

  TEST(
    InterpBuffer,
    ThePaceIsMeasuredAtASlowGameSpeedToo
  )
  {
    // The slowest game speed has a beat of a whole second, longer than an outage: its gaps still measure the pace.
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    buffer.SetBeatSeconds(1.0);
    double now = 100.0;
    double server = 0.0;
    for (int beat = 0; beat < 60; ++beat) {
      const auto stamp = buffer.OnView(beat, server, now);
      buffer.OnTaken(stamp, now);
      server += 1.0 / 0.9;
      now += 1.0 / 0.9;
    }
    EXPECT_NEAR(buffer.ServerPace(), 0.9, 0.005);
  }

  TEST(
    InterpBuffer,
    AGameSpeedChangeAheadOfTheDisplayBarelyMovesThePace
  )
  {
    // The views of another game speed come a beat or two before the display reaches them, which is when the buffer
    // is told the new beat length: those few gaps are measured against the old one.
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    double now = 100.0;
    double server = 0.0;
    for (int beat = 0; beat < 60; ++beat) {
      const auto stamp = buffer.OnView(beat, server, now);
      buffer.OnTaken(stamp, now);
      server += kBeat;
      now += kBeat;
    }
    EXPECT_NEAR(buffer.ServerPace(), 1.0, 1e-9);
    const double faster = kBeat / 1.2589; // one step of the game speed up
    for (int beat = 60; beat < 63; ++beat) {
      const auto stamp = buffer.OnView(beat, server, now);
      buffer.OnTaken(stamp, now);
      EXPECT_NEAR(buffer.ServerPace(), 1.0, 0.02) << "beat " << beat;
      server += faster;
      now += faster;
    }
    buffer.SetBeatSeconds(faster);
    for (int beat = 63; beat < 120; ++beat) {
      const auto stamp = buffer.OnView(beat, server, now);
      buffer.OnTaken(stamp, now);
      EXPECT_NEAR(buffer.ServerPace(), 1.0, 1e-6) << "beat " << beat;
      server += faster;
      now += faster;
    }
  }

  TEST(
    InterpBuffer,
    TheStepToAnotherHostsClockIsNoPace
  )
  {
    // A host on time, two seconds without a view, then another host on time whose clock reads otherwise (three beats
    // on, a hundredth of a second later): the step between the clocks never enters the measure.
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    double now = 100.0;
    double server = 0.0;
    int beat = 0;
    for (; beat < 60; ++beat) {
      const auto stamp = buffer.OnView(beat, server, now);
      buffer.OnTaken(stamp, now);
      server += kBeat;
      now += kBeat;
    }
    now += 2.0;
    server += 0.01 - kBeat;
    beat += 2;
    for (int count = 0; count < 40; ++count, ++beat) {
      const auto stamp = buffer.OnView(beat, server, now);
      buffer.OnTaken(stamp, now);
      EXPECT_NEAR(buffer.ServerPace(), 1.0, 1e-6) << "view " << count;
      server += kBeat;
      now += kBeat;
    }
    // The new host's own pace takes the measure over within the window.
    for (int count = 0; count < 40; ++count, ++beat) {
      const auto stamp = buffer.OnView(beat, server, now);
      buffer.OnTaken(stamp, now);
      server += kBeat / 0.8;
      now += kBeat / 0.8;
    }
    EXPECT_NEAR(buffer.ServerPace(), 0.8, 0.005);
  }

  /**
   * What the depth did around a cut (`PlayCut`).
   */
  struct SCutRun
  {
    std::int32_t before = 0;  // the depth when the views stopped
    std::int32_t lowest = 0;  // from there on
    std::int32_t highest = 0; // from there on
    std::uint64_t raised = 0; // in the whole run
    std::uint64_t lowered = 0;
  };

  /**
   * 600 views, `cutSeconds` without any, 600 more; the views built meanwhile come at once after the cut. The server's
   * clock reads `step` seconds more from the cut on, as another host's does. Of every 100 views the first `late` come
   * a quarter of a second after their time.
   */
  SCutRun PlayCut(
    const double cutSeconds,
    const double step,
    const int late
  )
  {
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    SCutRun run;
    double now = 0.0;
    for (int beat = 0; beat < 1200; ++beat) {
      if (beat == 600) {
        run.before = run.lowest = run.highest = buffer.TargetDepth();
      }
      const double built = beat * kBeat;
      double arrives = 100.0 + built + kTransit + (beat % 100 < late ? 0.25 : 0.0);
      if (beat >= 600) {
        arrives = std::max(arrives, 160.0 + kTransit + cutSeconds);
      }
      now = std::max(now, arrives);
      buffer.OnTaken(buffer.OnView(beat, 10.0 + built + (beat >= 600 ? step : 0.0), now), now);
      if (beat >= 600) {
        run.lowest = std::min(run.lowest, buffer.TargetDepth());
        run.highest = std::max(run.highest, buffer.TargetDepth());
      }
    }
    run.raised = buffer.Stats().raised;
    run.lowered = buffer.Stats().lowered;
    return run;
  }

  TEST(
    InterpBuffer,
    TheStepToAnotherHostsClockIsNoLateness
  )
  {
    // Two hosts of one game start their clocks a few tenths of a second or whole seconds apart, either one first. A
    // player who goes on with the other one after its host fell silent keeps the depth it had, on a steady link and on
    // one whose late views need a deeper buffer: its orders show as soon as before.
    for (const int late : {0, 12}) {
      const SCutRun uncut = PlayCut(0.0, 0.0, late);
      ASSERT_EQ(uncut.before > SInterpConfig{}.floorBeats, late != 0) << "depth " << uncut.before;
      for (const double step : {0.5, 3.0, -0.5, -3.0}) {
        const SCutRun run = PlayCut(3.0, step, late);
        EXPECT_EQ(run.before, uncut.before);
        EXPECT_EQ(run.lowest, run.before) << "step " << step << ", late " << late;
        EXPECT_EQ(run.highest, run.before) << "step " << step << ", late " << late;
        EXPECT_EQ(run.raised, uncut.raised) << "step " << step << ", late " << late; // not given back in between
      }
    }
  }

  TEST(
    InterpBuffer,
    WhatWasMeasuredBeforeACutStillCounts
  )
  {
    // The same host after the cut: what the link's late views need was measured before it, and the depth stays there.
    const SCutRun uncut = PlayCut(0.0, 0.0, 12);
    const SCutRun cut = PlayCut(3.0, 0.0, 12);
    ASSERT_GT(uncut.before, SInterpConfig{}.floorBeats);
    EXPECT_EQ(cut.before, uncut.before);
    EXPECT_EQ(cut.lowest, uncut.lowest);
    EXPECT_EQ(cut.highest, uncut.highest);
    EXPECT_EQ(cut.raised, uncut.raised);
    EXPECT_EQ(cut.lowered, uncut.lowered);
  }

  TEST(
    InterpBuffer,
    ASlowServerIsStillFollowedAfterACut
  )
  {
    // A server at 92 % of the game speed and a link that drops out for two seconds: the views held back come in one
    // burst. The pace measured before the cut holds through it, so the display does not run ahead again afterwards.
    CNoise noise(8u);
    auto arrivals = PacedSchedule(1500, 0.92, [&noise](int) {
      return noise.Next() * 0.02;
    });
    const double resume = arrivals[600].localSeconds + 2.0;
    for (SViewArrival& arrival : arrivals) {
      if (arrival.beat >= 600) {
        arrival.localSeconds = std::max(arrival.localSeconds, resume);
      }
    }
    const SDisplayRun run = Play(arrivals, EDisplayPolicy::Buffered, Adaptive(), "server at 92 % with a 2 s cut");
    EXPECT_NEAR(run.buffer.serverPace, 0.92, 0.005);
    std::uint64_t late = 0; // beats shown, once the burst is worked off, over 0.4 s behind their quickest arrival
    for (const auto& shown : run.shown) {
      const auto& arrival = arrivals[static_cast<std::size_t>(shown.beat)];
      late += shown.beat >= 900 && shown.seconds - (100.0 + arrival.serverSeconds + kTransit) > 0.4 ? 1u : 0u;
    }
    EXPECT_LE(run.synthesized, 12u); // the two at the cut itself, and what the burst's catch-up costs
    EXPECT_EQ(late, 0u);
  }

  TEST(
    InterpBuffer,
    AJumpOfBeatsIsNoPace
  )
  {
    // Fifty beats on within a tenth of a second (a whole view after views were missed): no server runs that fast.
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    double now = 100.0;
    double server = 0.0;
    int beat = 0;
    for (; beat < 60; ++beat) {
      const auto stamp = buffer.OnView(beat, server, now);
      buffer.OnTaken(stamp, now);
      server += kBeat;
      now += kBeat;
    }
    beat += 50;
    for (int count = 0; count < 40; ++count, ++beat) {
      const auto stamp = buffer.OnView(beat, server, now);
      buffer.OnTaken(stamp, now);
      EXPECT_NEAR(buffer.ServerPace(), 1.0, 1e-6) << "view " << count;
      server += kBeat;
      now += kBeat;
    }
  }

  TEST(
    InterpBuffer,
    ViewsWithoutTheServersStampMeasureNoPace
  )
  {
    // A view without a frame is stamped by a guess (its beat at speed 0), which at another game speed would read as
    // a server far off its pace.
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    buffer.SetBeatSeconds(0.05);
    double now = 100.0;
    for (int beat = 0; beat < 100; ++beat) {
      const auto stamp = buffer.OnView(beat, beat * kBeat, now, false);
      buffer.OnTaken(stamp, now);
      now += 0.05;
    }
    EXPECT_NEAR(buffer.ServerPace(), 1.0, 1e-9);

    // Stamped views measure it from then on, and a view without one among them neither counts nor stops the measure.
    double server = 500.0;
    for (int beat = 100; beat < 200; ++beat) {
      const auto stamp = buffer.OnView(beat, server, now, beat != 150);
      buffer.OnTaken(stamp, now);
      server += 0.05 / 0.9;
      now += 0.05 / 0.9;
    }
    EXPECT_NEAR(buffer.ServerPace(), 0.9, 0.005);
  }

  TEST(
    InterpBuffer,
    APaceOutOfReachIsHeldToItsLimits
  )
  {
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    double now = 100.0;
    for (int beat = 0; beat < 100; ++beat) {
      const auto stamp = buffer.OnView(beat, beat * kBeat * 5.0, now); // a fifth of the game speed
      buffer.OnTaken(stamp, now);
      now += kBeat * 5.0;
    }
    EXPECT_NEAR(buffer.ServerPace(), CInterpBuffer::kLeastPace, 1e-9);
  }

  // ---- sizing from the views' lateness ----------------------------------------------------------------------------

  TEST(
    InterpBuffer,
    SteadyViewsKeepOneBeat
  )
  {
    const auto arrivals = Schedule(1200, [](int) {
      return 0.0;
    });
    const SDisplayRun run = Play(arrivals, EDisplayPolicy::Buffered, Adaptive(), "steady adaptive");
    EXPECT_EQ(run.mostTarget, 1);
    EXPECT_EQ(run.stallFrames, 0u);
    EXPECT_EQ(run.synthesized, 0u);
    EXPECT_EQ(run.jumpFrames, 0u);
    EXPECT_GE(run.ticksShown, 1195u);
    EXPECT_GT(run.meanDelayMs, 60.0); // one beat behind the views, less what the frames round off
    EXPECT_LT(run.meanDelayMs, 140.0);
  }

  TEST(
    InterpBuffer,
    JitterSizesTheDepth
  )
  {
    CNoise noise(11u);
    const auto arrivals = Schedule(1200, [&noise](int) {
      return noise.Next() * 0.25;
    });
    const SDisplayRun off = Play(arrivals, EDisplayPolicy::Buffered, Off(), "jitter 0-250 ms off");
    const SDisplayRun master = Play(arrivals, EDisplayPolicy::Master, Adaptive(), "jitter 0-250 ms master");
    const SDisplayRun adaptive = Play(arrivals, EDisplayPolicy::Buffered, Adaptive(), "jitter 0-250 ms adaptive");
    EXPECT_GE(adaptive.mostTarget, 2);
    EXPECT_LE(adaptive.mostTarget, 3);
    EXPECT_LT(adaptive.stallFrames, master.stallFrames);
    EXPECT_LT(adaptive.stallFrames, off.stallFrames);
    EXPECT_EQ(adaptive.jumpFrames, 0u);
    // What the depth costs: the display runs further behind the views than with none held.
    EXPECT_GT(adaptive.meanDelayMs, off.meanDelayMs);
  }

  TEST(
    InterpBuffer,
    BurstsBehindLostDatagrams
  )
  {
    // Every 5 s a datagram is lost and its resend comes 300 ms later: the views behind it come all at once.
    const auto arrivals = Schedule(1800, [](const int beat) {
      const int phase = beat % 50;
      return phase >= 20 && phase < 23 ? 0.3 - 0.1 * (phase - 20) : 0.0;
    });
    const SDisplayRun master = Play(arrivals, EDisplayPolicy::Master, Adaptive(), "bursts master");
    const SDisplayRun noSynth =
      Play(arrivals, EDisplayPolicy::Buffered, NoSynthesis(), "bursts adaptive, none made up");
    const SDisplayRun adaptive = Play(arrivals, EDisplayPolicy::Buffered, Adaptive(), "bursts adaptive");
    EXPECT_GT(master.stallEvents, 20u);
    // The bursts are 6 % of the views: the depth covers most of their lateness (2 beats, 3 at first), the rest is made
    // up instead of standing still.
    EXPECT_GE(adaptive.mostTarget, 2);
    EXPECT_LE(adaptive.stallEvents, 1u);
    EXPECT_LT(adaptive.stallFrames, master.stallFrames / 10u);
    EXPECT_LT(noSynth.stallFrames, master.stallFrames);
    EXPECT_EQ(adaptive.jumpFrames, 0u);
  }

  TEST(
    InterpBuffer,
    ShrinksSlowlyOnceTheLinkCalms
  )
  {
    CNoise noise(3u);
    // 60 s of 0-300 ms jitter, then 120 s of none.
    const auto arrivals = Schedule(1800, [&noise](const int beat) {
      return beat < 600 ? noise.Next() * 0.3 : 0.0;
    });
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    std::int32_t most = 0;
    std::vector<double> lowered; // when each step down happened
    std::int32_t previous = 1;
    for (const SViewArrival& arrival : arrivals) {
      buffer.OnTaken(buffer.OnView(arrival.beat, arrival.serverSeconds, arrival.localSeconds), arrival.localSeconds);
      most = std::max(most, buffer.TargetDepth());
      if (buffer.TargetDepth() < previous) {
        lowered.push_back(arrival.localSeconds);
      }
      previous = buffer.TargetDepth();
    }
    EXPECT_GE(most, 3);
    EXPECT_EQ(buffer.TargetDepth(), 1);
    ASSERT_GE(lowered.size(), 2u);
    for (std::size_t i = 1; i < lowered.size(); ++i) {
      EXPECT_GE(lowered[i] - lowered[i - 1], CInterpBuffer::kShrinkFastSeconds - 0.2); // a beat at a time
    }
    // The last beat given back is the careful one.
    EXPECT_GE(lowered.back() - lowered[lowered.size() - 2u], CInterpBuffer::kShrinkSeconds - 0.2);
  }

  TEST(
    InterpBuffer,
    GivesALongExcessBackSooner
  )
  {
    // A game's slow start: the first 30 views each 100 ms later than the one before, then none late for two minutes.
    const auto arrivals = Schedule(1500, [](const int beat) {
      return beat < 30 ? beat * 0.1 : 3.0;
    });
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    std::int32_t most = 0;
    double atMost = 0.0;
    double atTwo = -1.0;
    for (const SViewArrival& arrival : arrivals) {
      buffer.OnTaken(buffer.OnView(arrival.beat, arrival.serverSeconds, arrival.localSeconds), arrival.localSeconds);
      if (buffer.TargetDepth() > most) {
        most = buffer.TargetDepth();
        atMost = arrival.localSeconds;
      }
      if (atTwo < 0.0 && most >= 6 && buffer.TargetDepth() <= 2) {
        atTwo = arrival.localSeconds;
      }
    }
    EXPECT_GE(most, 6);
    ASSERT_GT(atTwo, 0.0);
    // The late views leave the window after 20 s; from there a beat every `kShrinkFastSeconds`, not every 10 s.
    EXPECT_LT(atTwo - atMost, 20.0 + (most - 2) * CInterpBuffer::kShrinkFastSeconds + 5.0);
  }

  TEST(
    InterpBuffer,
    ForgetsTheDelaysOfTheLoad
  )
  {
    // A window that joins a running game: while it loads, each view comes 100 ms later than the one before.
    const auto arrivals = Schedule(400, [](const int beat) {
      return beat < 30 ? beat * 0.1 : 3.0;
    });
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    std::int32_t most = 0;
    std::int32_t mostLoaded = 0;
    for (const SViewArrival& arrival : arrivals) {
      const auto stamp = buffer.OnView(arrival.beat, arrival.serverSeconds, arrival.localSeconds);
      if (arrival.beat < 30) {
        buffer.OnTaken(stamp, arrival.localSeconds); // views a display takes size its depth, those it holds don't
        most = std::max(most, buffer.TargetDepth());
      } else {
        mostLoaded = std::max(mostLoaded, buffer.TargetDepth());
      }
      if (arrival.beat == 29) {
        buffer.OnLoaded();
        EXPECT_EQ(buffer.TargetDepth(), 1);
      }
    }
    EXPECT_GE(most, 6);
    EXPECT_EQ(mostLoaded, 1);
  }

  /**
   * The views held before the first beat size nothing, and the load's are forgotten. A link whose views come up to 0.4
   * s late still gets the depth it needs, which is the one of a display that saw them all: four seconds after the load
   * at the latest, and for good.
   */
  TEST(
    InterpBuffer,
    ASlowLinkHasItsDepthSoonAfterTheLoad
  )
  {
    constexpr int kLoaded = 60;
    constexpr int kSized = kLoaded + 40;
    CNoise noise(29u);
    const auto arrivals = Schedule(660, [&noise](int) {
      return noise.Next() * 0.4;
    });
    CInterpBuffer loads;
    CInterpBuffer sawAll;
    loads.Configure(Adaptive());
    sawAll.Configure(Adaptive());
    std::vector<scfa::remote::client::SBeatStamp> held;
    std::int32_t least = 100;
    std::int32_t leastOfAll = 100;
    std::int32_t most = 0;
    for (const SViewArrival& arrival : arrivals) {
      const double now = arrival.localSeconds;
      sawAll.OnTaken(sawAll.OnView(arrival.beat, arrival.serverSeconds, now), now);
      held.push_back(loads.OnView(arrival.beat, arrival.serverSeconds, now));
      if (arrival.beat < kLoaded) {
        EXPECT_EQ(loads.TargetDepth(), 1) << "beat " << arrival.beat;
        continue;
      }
      if (arrival.beat == kLoaded) {
        loads.OnLoaded();
      }
      for (const auto& stamp : std::exchange(held, {})) {
        loads.OnTaken(stamp, now);
      }
      if (arrival.beat >= kSized) {
        least = std::min(least, loads.TargetDepth());
        leastOfAll = std::min(leastOfAll, sawAll.TargetDepth());
        most = std::max(most, loads.TargetDepth());
      }
    }
    EXPECT_GE(leastOfAll, 2);
    EXPECT_GE(least, leastOfAll);
    EXPECT_LE(most, 5);
  }

  TEST(
    InterpBuffer,
    FollowsAServerSlowerThanItsRate
  )
  {
    // A server on a loaded PC: a beat every 108.7 ms (9.2 a second) on a steady link, for five minutes. With the
    // depth's skew alone the display settles ahead of the newest view and makes most of its beats up; following the
    // server's pace it shows the views.
    constexpr int kBeats = 2760;
    constexpr double kSlowBeat = 0.1087;
    CNoise noise(7u);
    std::vector<SViewArrival> arrivals;
    for (int beat = 0; beat < kBeats; ++beat) {
      SViewArrival arrival;
      arrival.beat = beat;
      arrival.serverSeconds = beat * kSlowBeat;
      arrival.localSeconds = 100.0 + arrival.serverSeconds + kTransit + 0.01 * noise.Next();
      arrivals.push_back(arrival);
    }
    const SDisplayRun alone = RunDisplayModel(arrivals, EDisplayPolicy::Buffered, Adaptive(), 1.0 / 60.0, false);
    std::println("MODEL {}", DescribeDisplayRun("slow server, depth skew alone", alone));
    const SDisplayRun paced = RunDisplayModel(arrivals, EDisplayPolicy::Buffered, Adaptive(), 1.0 / 60.0, true);
    std::println("MODEL {}", DescribeDisplayRun("slow server, pace followed", paced));
    EXPECT_GT(alone.synthesized, static_cast<std::uint64_t>(kBeats / 2));
    EXPECT_LT(paced.synthesized, static_cast<std::uint64_t>(kBeats / 50));
    EXPECT_LT(paced.stallSeconds, 1.0);
    EXPECT_LT(paced.meanDelayMs, 250.0);
  }

  // ---- a busy game thread, and the game's start (issue #717) -------------------------------------------------------

  /**
   * Every 5 s a frame of `seconds`: a game thread that gets to several beats' views at once.
   */
  std::vector<SLongFrame> FrameEvery(
    const double seconds,
    const int count
  )
  {
    std::vector<SLongFrame> out;
    for (int i = 1; i <= count; ++i) {
      out.push_back(SLongFrame{100.0 + 5.0 * i, seconds});
    }
    return out;
  }

  SDisplayRun PlayBusy(
    const std::vector<SViewArrival>& arrivals,
    const std::vector<SLongFrame>& longFrames,
    const bool linkThread,
    const char* label
  )
  {
    const SDisplayRun run =
      RunDisplayModel(arrivals, EDisplayPolicy::Buffered, Adaptive(), 1.0 / 60.0, true, longFrames, linkThread);
    std::println("MODEL {}", DescribeDisplayRun(label, run));
    return run;
  }

  TEST(
    InterpBuffer,
    LongFramesAreNoLateViews
  )
  {
    // Every view comes within 10 ms of its time; every 5 s the game thread takes 450 ms over a frame and then gets
    // to four or five views at once. The link is as good as with short frames, so one beat is held.
    CNoise noise(11u);
    const auto arrivals = Schedule(900, [&noise](int) {
      return noise.Next() * 0.01;
    });
    const std::vector<SLongFrame> longFrames = FrameEvery(0.45, 17);
    const SDisplayRun thread = PlayBusy(arrivals, longFrames, true, "long frames, the link read on its thread");
    EXPECT_EQ(thread.mostTarget, 1);
    EXPECT_EQ(thread.buffer.raised, 0u);
    EXPECT_LT(thread.buffer.lateness95Ms, 15.0);
    // Read by the game thread alone, those views have no arrival time: they size nothing, the others do.
    const SDisplayRun frames = PlayBusy(arrivals, longFrames, false, "long frames, the link read by them");
    EXPECT_EQ(frames.mostTarget, 1);
    EXPECT_EQ(frames.buffer.raised, 0u);
    EXPECT_GT(frames.buffer.lateness95Ms, 0.0);
  }

  TEST(
    InterpBuffer,
    LateViewsRaiseTheDepthByTheirOwnLatenessAlone
  )
  {
    // Views up to 150 ms late need two or three beats, and get them with long frames as without; the frames add none.
    CNoise noise(12u);
    const auto arrivals = Schedule(900, [&noise](int) {
      return noise.Next() * 0.15;
    });
    const std::vector<SLongFrame> longFrames = FrameEvery(0.45, 17);
    const SDisplayRun calm = PlayBusy(arrivals, {}, true, "late views, short frames");
    EXPECT_GE(calm.mostTarget, 2);
    EXPECT_GE(calm.buffer.raised, 1u);
    const SDisplayRun thread = PlayBusy(arrivals, longFrames, true, "late views, long frames, the link's thread");
    EXPECT_EQ(thread.mostTarget, calm.mostTarget);
    EXPECT_NEAR(thread.buffer.lateness95Ms, calm.buffer.lateness95Ms, 1.0);
    const SDisplayRun frames = PlayBusy(arrivals, longFrames, false, "late views, long frames, no thread");
    EXPECT_GE(frames.mostTarget, 2);
    EXPECT_LE(frames.mostTarget, calm.mostTarget + 1);
  }

  TEST(
    InterpBuffer,
    FrequentLongFramesDontRunTheDisplayPastTheViews
  )
  {
    // A loaded game: a frame of 450 ms every 1.5 s, the views on time. The session's clock makes up for each within ten
    // frames; hurried by its depth as well, the display gained on the views with each and made most beats up.
    CNoise noise(14u);
    const auto arrivals = Schedule(1800, [&noise](int) {
      return noise.Next() * 0.01;
    });
    std::vector<SLongFrame> longFrames;
    for (int i = 1; i <= 115; ++i) {
      longFrames.push_back(SLongFrame{100.0 + 1.5 * i, 0.45});
    }
    const SDisplayRun run = PlayBusy(arrivals, longFrames, true, "a long frame every 1.5 s");
    EXPECT_EQ(run.mostTarget, 1);
    EXPECT_LE(run.synthesized, 5u);
    EXPECT_LT(run.meanDelayMs, 250.0);
  }

  TEST(
    InterpBuffer,
    ACatchUpOverAPauseKeepsTheDepth
  )
  {
    // A frame of 2.5 s with a pause of 1.2 s inside it: the backlog is taken at once, and half its beats are no tick.
    // Counted in ticks the display took every view it held and made beats up past them.
    CNoise noise(15u);
    auto arrivals = Schedule(400, [&noise](int) {
      return noise.Next() * 0.01;
    });
    for (int beat = 102; beat < 114; ++beat) {
      arrivals[static_cast<std::size_t>(beat)].ticked = false;
    }
    const std::vector<SLongFrame> longFrames{SLongFrame{arrivals[100].localSeconds, 2.5}};
    const SDisplayRun run = PlayBusy(arrivals, longFrames, true, "a long frame over a pause");
    EXPECT_EQ(run.synthesized, 0u);
    EXPECT_EQ(run.stallEvents, 0u);
    EXPECT_LT(run.meanDelayMs, 250.0);
  }

  TEST(
    InterpBuffer,
    ADisplayThatStaysBehindIsHurried
  )
  {
    // Six beats too many held, and nothing but the depth's own steering to close them: gently for the first second,
    // then at full strength until the display is back.
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    double now = 100.0;
    for (int beat = 0; beat <= 7; ++beat) {
      const auto stamp = buffer.OnView(beat, beat * kBeat, now + 0.001 * beat);
      if (beat == 0) {
        buffer.OnTaken(stamp, now);
      }
    }
    now += 0.01;
    EXPECT_NEAR(buffer.Skew(now), -CInterpBuffer::kRepayBeats, 1e-9);
    scfa::remote::client::SBeatStamp stamp;
    for (int beat = 1; beat <= 12; ++beat) {
      now += kBeat;
      (void)buffer.OnView(beat + 7, (beat + 7) * kBeat, now);
      stamp.beat = beat;
      stamp.tick = beat;
      buffer.OnTaken(stamp, now);
      if (beat != 11) { // a second after the first of them, to the last bit
        EXPECT_NEAR(buffer.Skew(now), beat < 11 ? -CInterpBuffer::kRepayBeats : -CInterpBuffer::kMaxSkew, 1e-9)
          << "beat " << beat;
      }
    }
  }

  TEST(
    InterpBuffer,
    TheStartsBurstSizesNothing
  )
  {
    // While this side loads, 30 views come, each less late than the one before (the simulating side is still loading
    // too); the display then takes its first beat and every view is on time.
    CInterpBuffer buffer;
    buffer.Configure(Adaptive());
    std::vector<scfa::remote::client::SBeatStamp> held;
    double now = 100.0;
    for (int beat = 0; beat < 30; ++beat) {
      now = 100.0 + beat * kBeat + 0.05 * (30 - beat);
      held.push_back(buffer.OnView(beat, beat * kBeat, now));
      EXPECT_EQ(buffer.TargetDepth(), 1) << "beat " << beat;
    }
    EXPECT_FALSE(buffer.HoldStart());
    for (const auto& stamp : held) {
      buffer.OnTaken(stamp, now);
    }
    for (int beat = 30; beat < 330; ++beat) {
      now = 100.0 + beat * kBeat;
      buffer.OnTaken(buffer.OnView(beat, beat * kBeat, now), now);
      EXPECT_EQ(buffer.TargetDepth(), 1) << "beat " << beat;
    }
    EXPECT_EQ(buffer.Stats().raised, 0u);
    // From then on the views size the depth again.
    CNoise noise(13u);
    for (int beat = 330; beat < 400; ++beat) {
      now = std::max(now, 100.0 + beat * kBeat + 0.3 * noise.Next());
      buffer.OnTaken(buffer.OnView(beat, beat * kBeat, now), now);
    }
    EXPECT_GE(buffer.TargetDepth(), 3);
  }

  // ---- loss: made-up beats -----------------------------------------------------------

  TEST(
    InterpBuffer,
    ALoneLateViewIsMadeUpNotStalled
  )
  {
    // One view in 20 s comes 250 ms late (the views behind it with it): too rare to deepen the buffer.
    const auto arrivals = Schedule(1800, [](const int beat) {
      return beat % 200 == 100 ? 0.25 : 0.0;
    });
    const SDisplayRun noSynth = Play(arrivals, EDisplayPolicy::Buffered, NoSynthesis(), "lone late view, none made up");
    const SDisplayRun adaptive = Play(arrivals, EDisplayPolicy::Buffered, Adaptive(), "lone late view adaptive");
    EXPECT_EQ(adaptive.mostTarget, 1);
    EXPECT_GE(noSynth.stallEvents, 8u);
    EXPECT_GT(adaptive.synthesized, 8u);
    EXPECT_LT(adaptive.stallFrames, noSynth.stallFrames / 4u);
    EXPECT_GE(adaptive.catchUps, adaptive.synthesized - 2u); // each made-up tick's real beat came and was caught up
    EXPECT_EQ(adaptive.jumpFrames, 0u);
  }

  TEST(
    InterpBuffer,
    ACutIsBoundedThenCaughtUp
  )
  {
    // A 2 s cut at 30 s: nothing for 2 s, then every view at once.
    const auto arrivals = Schedule(1200, [](const int beat) {
      return beat >= 300 && beat < 320 ? 2.0 - 0.1 * (beat - 300) : 0.0;
    });
    const SDisplayRun master = Play(arrivals, EDisplayPolicy::Master, Adaptive(), "2 s cut master");
    const SDisplayRun adaptive = Play(arrivals, EDisplayPolicy::Buffered, Adaptive(), "2 s cut adaptive");
    // At most two beats are made up, then the picture waits: no invented motion past 200 ms.
    EXPECT_LE(adaptive.synthesized, 2u);
    EXPECT_GE(adaptive.stallSeconds, 1.5);
    EXPECT_LE(adaptive.longestStall, 2.0);
    // The display then takes the views it is behind by at once, where it once ran 6 % faster until it had them.
    EXPECT_EQ(adaptive.jumpFrames, 1u);
    EXPECT_EQ(master.jumpFrames, 0u);
    EXPECT_LT(adaptive.meanDelayMs, master.meanDelayMs);
    EXPECT_EQ(adaptive.mostTarget, 1); // a cut is no jitter: the depth stays
  }

  TEST(
    InterpBuffer,
    ACutsHeldViewsTricklingInDontDeepenIt
  )
  {
    // As a real link delivers a cut's held-back views (a game client found it): not at once but 20 ms apart, the
    // views behind them with them, until they have caught up.
    const auto arrivals = Schedule(1200, [](const int beat) {
      return beat >= 300 && beat < 325 ? 2.0 - 0.08 * (beat - 300) : 0.0;
    });
    const SDisplayRun adaptive = Play(arrivals, EDisplayPolicy::Buffered, Adaptive(), "2 s cut, trickling, adaptive");
    EXPECT_EQ(adaptive.mostTarget, 1);
    EXPECT_EQ(adaptive.buffer.outages, 1u);
    EXPECT_EQ(adaptive.stallEvents, 1u); // the cut itself
    EXPECT_LE(adaptive.synthesized, 4u); // two before it, and one or two while its views trickle in
  }

  // ---- a pause ---------------------------------------------------------------------------------------------------

  TEST(
    InterpBuffer,
    APauseGetsNoDisplayTime
  )
  {
    // Beats 300..319 are a pause: the server counts them, the sim doesn't tick. In the second run it also sends nothing
    // for half a second in the middle of it.
    for (const double silence : {0.0, 0.5}) {
      auto arrivals = Schedule(600, [](int) {
        return 0.0;
      });
      for (SViewArrival& arrival : arrivals) {
        arrival.ticked = arrival.beat < 300 || arrival.beat >= 320;
        if (arrival.beat >= 310) {
          arrival.serverSeconds += silence;
          arrival.localSeconds += silence;
        }
      }
      const SDisplayRun run = Play(arrivals, EDisplayPolicy::Buffered, Adaptive(), "20-beat pause");
      // The standing beats are taken too (no hole in `shown`), with no display time of their own.
      for (std::size_t i = 0; i < run.shown.size(); ++i) {
        ASSERT_EQ(run.shown[i].beat, static_cast<std::int32_t>(i)) << "silence " << silence;
      }
      EXPECT_EQ(run.shown.size(), run.ticksShown + 20u) << "silence " << silence;
      EXPECT_GE(run.ticksShown, 575u) << "silence " << silence;
      EXPECT_LE(run.ticksShown, 580u) << "silence " << silence;
      EXPECT_EQ(run.stallEvents, 0u) << "silence " << silence;
      EXPECT_EQ(run.synthesized, 0u) << "silence " << silence;
      EXPECT_EQ(run.jumpFrames, 0u) << "silence " << silence;
    }
  }

  // ---- what a made-up beat shows -------------------------------------------------------------------------------

  SSynthTransform At(
    const float x,
    const float z,
    const float yawDegrees = 0.0f
  )
  {
    SSynthTransform t;
    t.px = x;
    t.pz = z;
    const double half = yawDegrees * 3.14159265358979323846 / 360.0;
    t.qw = static_cast<float>(std::cos(half));
    t.qy = static_cast<float>(std::sin(half));
    return t;
  }

  TEST(
    BeatSynthesis,
    CarriesPositionAndTurnOn
  )
  {
    const SSynthTransform out = ExtrapolateTransform(At(0.0f, 0.0f, 0.0f), At(1.0f, 2.0f, 10.0f), 2);
    EXPECT_NEAR(out.px, 3.0f, 1e-5f);
    EXPECT_NEAR(out.pz, 6.0f, 1e-5f);
    const SSynthTransform yaw30 = At(0.0f, 0.0f, 30.0f);
    EXPECT_NEAR(out.qw, yaw30.qw, 1e-5f);
    EXPECT_NEAR(out.qy, yaw30.qy, 1e-5f);
    // A turn across the quaternion's sign flip goes the short way.
    SSynthTransform flipped = At(0.0f, 0.0f, 350.0f);
    flipped.qw = -flipped.qw;
    flipped.qy = -flipped.qy;
    const SSynthTransform across = ExtrapolateTransform(flipped, At(0.0f, 0.0f, 0.0f), 1);
    const SSynthTransform yaw10 = At(0.0f, 0.0f, 10.0f);
    EXPECT_NEAR(std::fabs(across.qw * yaw10.qw + across.qy * yaw10.qy), 1.0f, 1e-5f);
    // A warp is held where it landed.
    const SSynthTransform warped = ExtrapolateTransform(At(0.0f, 0.0f), At(300.0f, 0.0f), 1);
    EXPECT_EQ(warped, At(300.0f, 0.0f));
  }

  TEST(
    BeatSynthesis,
    MadeUpBeatsThenTheRealPathEasesBack
  )
  {
    // The client's real data: id -> (last, current).
    std::map<std::uint32_t, std::pair<SSynthTransform, SSynthTransform>> held;
    held[1] = {At(9.0f, 0.0f), At(10.0f, 0.0f)}; // moving +1 x a beat
    held[2] = {At(5.0f, 5.0f), At(5.0f, 5.0f)};  // still
    held[3] = {At(0.0f, 0.0f), At(0.0f, 0.0f)};  // still, will move in a catch-up beat
    const CBeatSynthesizer::ForEach forEach = [&held](const auto& visit) {
      for (const auto& [id, pair] : held) {
        visit(id, pair.first, pair.second);
      }
    };
    const CBeatSynthesizer::Lookup lookup = [&held](std::uint32_t id, SSynthTransform& last, SSynthTransform& cur) {
      const auto found = held.find(id);
      if (found == held.end()) {
        return false;
      }
      last = found->second.first;
      cur = found->second.second;
      return true;
    };
    CBeatSynthesizer synth;
    std::vector<SSynthUpdate> out;
    // Ticks 11 and 12 made up from beat 10.
    synth.Synthesize(11, 1, forEach, lookup, out);
    ASSERT_EQ(out.size(), 1u); // only the mover
    EXPECT_EQ(out[0].id, 1u);
    EXPECT_EQ(out[0].last, At(10.0f, 0.0f));
    EXPECT_EQ(out[0].cur, At(11.0f, 0.0f));
    synth.Synthesize(12, 2, forEach, lookup, out);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].last, At(11.0f, 0.0f)); // from where the screen showed it
    EXPECT_EQ(out[0].cur, At(12.0f, 0.0f));
    EXPECT_EQ(synth.Shown(), 1u);

    // Real beat 11 comes (a catch-up): the mover slowed to +0.5, and entity 3 started moving.
    held[1] = {At(10.0f, 0.0f), At(10.5f, 0.0f)};
    held[3] = {At(0.0f, 0.0f), At(0.0f, 1.0f)};
    synth.CompareWithReal(11, lookup);
    synth.OnCatchUp({{1, At(10.0f, 0.0f), At(10.5f, 0.0f)}, {3, At(0.0f, 0.0f), At(0.0f, 1.0f)}});
    EXPECT_EQ(synth.Stats().compared, 1u);
    EXPECT_NEAR(synth.Stats().errorMost, 0.5, 1e-6); // made up 11 against 10.5
    EXPECT_EQ(synth.Shown(), 2u);                    // entity 3 is shown at 0, not 1, until a beat with display time

    // Real beat 12 (a catch-up too), then 13 with display time; 13 updates only the mover.
    held[1] = {At(10.5f, 0.0f), At(11.0f, 0.0f)};
    held[3] = {At(0.0f, 1.0f), At(0.0f, 1.0f)};
    synth.CompareWithReal(12, lookup);
    synth.OnCatchUp({{1, At(10.5f, 0.0f), At(11.0f, 0.0f)}, {3, At(0.0f, 1.0f), At(0.0f, 1.0f)}});
    held[1] = {At(11.0f, 0.0f), At(11.5f, 0.0f)};
    std::vector<SSynthUpdate> beat13 = {{1, At(11.0f, 0.0f), At(11.5f, 0.0f)}};
    std::vector<SSynthUpdate> added;
    synth.OnAdvance(beat13, lookup, added);
    // The mover starts from the made-up 12 the screen showed, and entity 3 from 0, where the screen left it.
    EXPECT_EQ(beat13[0].last, At(12.0f, 0.0f));
    EXPECT_EQ(beat13[0].cur, At(11.5f, 0.0f));
    ASSERT_EQ(added.size(), 1u);
    EXPECT_EQ(added[0].id, 3u);
    EXPECT_EQ(added[0].last, At(0.0f, 0.0f));
    EXPECT_EQ(added[0].cur, At(0.0f, 1.0f));
    EXPECT_EQ(synth.Shown(), 0u);
    EXPECT_EQ(synth.Stats().eased, 2u);
    EXPECT_EQ(synth.Stats().easedAdded, 1u);
    EXPECT_EQ(synth.Stats().compared, 2u);
  }

  TEST(
    BeatSynthesis,
    AnEntityThatStopsGoesBackToItsRealPlace
  )
  {
    std::map<std::uint32_t, std::pair<SSynthTransform, SSynthTransform>> held;
    held[1] = {At(0.0f, 0.0f), At(1.0f, 0.0f)};
    const CBeatSynthesizer::ForEach forEach = [&held](const auto& visit) {
      for (const auto& [id, pair] : held) {
        visit(id, pair.first, pair.second);
      }
    };
    const CBeatSynthesizer::Lookup lookup = [&held](std::uint32_t id, SSynthTransform& last, SSynthTransform& cur) {
      const auto found = held.find(id);
      if (found == held.end()) {
        return false;
      }
      last = found->second.first;
      cur = found->second.second;
      return true;
    };
    CBeatSynthesizer synth;
    std::vector<SSynthUpdate> out;
    synth.Synthesize(2, 1, forEach, lookup, out); // shown at 2
    // The real beat 2 (a catch-up): it stopped at 1. The next made-up beat brings it back from 2 to 1.
    held[1] = {At(1.0f, 0.0f), At(1.0f, 0.0f)};
    synth.OnCatchUp({{1, At(1.0f, 0.0f), At(1.0f, 0.0f)}});
    synth.Synthesize(3, 1, forEach, lookup, out);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].last, At(2.0f, 0.0f));
    EXPECT_EQ(out[0].cur, At(1.0f, 0.0f));
    EXPECT_EQ(synth.Shown(), 0u);
    // A deleted entity is dropped, not updated.
    held[1] = {At(1.0f, 0.0f), At(2.0f, 0.0f)};
    synth.Synthesize(4, 1, forEach, lookup, out);
    EXPECT_EQ(synth.Shown(), 1u);
    held.clear();
    synth.Synthesize(5, 2, forEach, lookup, out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(synth.Shown(), 0u);
  }
} // namespace

// Added in our engine implementation: a display that fell far behind the views it holds takes them at once.
TEST(
  Server_InterpBuffer,
  ABacklogPastTheDepthIsTakenAtOnceOnlyWhenTheClockCouldNotCloseIt
)
{
  using scfa::remote::client::CatchUpBeats;
  // Within ten beats of the depth the clock's steering closes the gap: nothing is taken at once.
  EXPECT_EQ(CatchUpBeats(1, 1, 10, false), 0);
  EXPECT_EQ(CatchUpBeats(11, 1, 10, false), 0);
  // A long frame left 96 beats waiting with a depth of 2: all but the depth go at once.
  EXPECT_EQ(CatchUpBeats(98, 2, 10, false), 96);
  // Once it has started it goes on until only the depth waits, also below the threshold.
  EXPECT_EQ(CatchUpBeats(8, 2, 10, true), 6);
  EXPECT_EQ(CatchUpBeats(2, 2, 10, true), 0);
  EXPECT_EQ(CatchUpBeats(1, 2, 10, true), 0);
  // The switch at 0 leaves it to the clock, and a buffer that is off has no depth.
  EXPECT_EQ(CatchUpBeats(500, 2, 0, false), 0);
  EXPECT_EQ(CatchUpBeats(30, 0, 10, false), 30);
}

TEST(
  Server_InterpBuffer,
  TheSessionsCatchUpStartsAtNoneAndKeepsWhatTheDriverSet
)
{
  using scfa::remote::client::SessionCatchUpBeats;
  using scfa::remote::client::SetSessionCatchUpBeats;
  EXPECT_EQ(SessionCatchUpBeats(), 0);
  SetSessionCatchUpBeats(96);
  EXPECT_EQ(SessionCatchUpBeats(), 96);
  SetSessionCatchUpBeats(0);
  EXPECT_EQ(SessionCatchUpBeats(), 0);

  scfa::remote::client::SInterpConfig config;
  config.catchUpBeats = -4;
  CInterpBuffer buffer;
  buffer.Configure(config);
  EXPECT_EQ(buffer.Config().catchUpBeats, 0);
}
