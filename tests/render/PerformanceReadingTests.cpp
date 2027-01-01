// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the numbers of the performance panel say what docs/playing/PERFORMANCE_PANEL.md
// says of them.

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/PerformanceReading.h"

namespace
{
  using namespace moho::perfpanel;

  constexpr std::uint64_t kGigabyte = 1024ull * 1024ull * 1024ull;

  /**
   * `count` frames of `ms` each, one after the other from `at` on. Returns when the last one was presented.
   */
  double Play(
    History& history,
    double at,
    const int count,
    const float ms,
    const Frame& like = {}
  )
  {
    for (int i = 0; i < count; ++i) {
      at += static_cast<double>(ms) / 1000.0;
      Frame frame = like;
      frame.at = at;
      frame.ms = ms;
      history.Add(frame);
    }
    return at;
  }

  const Row* Find(
    const std::vector<Row>& rows,
    const std::string& label
  )
  {
    for (const Row& row : rows) {
      if (row.label == label) {
        return &row;
      }
    }
    return nullptr;
  }

  TEST(
    PerformanceReading,
    FpsIsFramesDividedByTimeAndNoMeanOfRates
  )
  {
    History history;
    // Half a second of 100 and half a second of 10 frames per second: 55 frames in a second. The mean of the rates of
    // each frame would say 92.
    double now = Play(history, 10.0, 50, 10.0f);
    now = Play(history, now, 5, 100.0f);
    const Reading reading = history.Read(now, 0.0, 8);
    ASSERT_TRUE(reading.fps);
    EXPECT_NEAR(*reading.fps, 55.0, 1.0);
  }

  TEST(
    PerformanceReading,
    OnlyTheLastSecondCounts
  )
  {
    History history;
    double now = Play(history, 0.0, 300, 10.0f);
    now = Play(history, now, 40, 50.0f);
    EXPECT_NEAR(*history.Read(now, 0.0, 8).fps, 20.0, 0.1);
  }

  TEST(
    PerformanceReading,
    TheOnePercentLowIsThe99thPercentileOfTheFrameTimes
  )
  {
    std::vector<float> times(198, 10.0f);
    times.push_back(40.0f);
    times.push_back(50.0f);
    EXPECT_DOUBLE_EQ(*OnePercentLow(times), 100.0); // rank 198 of 200
    times[0] = 40.0f;
    EXPECT_DOUBLE_EQ(*OnePercentLow(times), 25.0);
    EXPECT_FALSE(OnePercentLow(std::vector<float>(99, 10.0f))) << "1 % of 99 frames is less than one";
  }

  TEST(
    PerformanceReading,
    SpeedIsTicksOnScreenAgainstTheTenOfASecond
  )
  {
    History history;
    Usage usage;
    usage.at = 5.0;
    usage.gameTick = 1000.0;
    usage.speedTarget = 2.0;
    history.Add(usage);
    usage.at = 6.0;
    usage.gameTick = 1016.0;
    history.Add(usage);
    const Reading reading = history.Read(6.0, 0.0, 8);
    EXPECT_DOUBLE_EQ(*reading.speed, 1.6);
    const std::vector<Row> rows = BuildRows(reading);
    const Row* const row = Find(rows, "Sim speed");
    ASSERT_NE(row, nullptr);
    EXPECT_EQ(row->number, "80") << "a share of the speed that is set";
    EXPECT_EQ(row->unit, "%");
    EXPECT_EQ(row->whole, "1.6 / 2.0x");
  }

  TEST(
    PerformanceReading,
    AGameThatRunsAsAskedReadsAHundredPercent
  )
  {
    Reading reading;
    reading.inGame = true;
    const auto shown = [&](const double speed, const double target) {
      reading.speed = speed;
      reading.speedTarget = target;
      return Find(BuildRows(reading), "Sim speed")->number;
    };
    EXPECT_EQ(shown(1.0, 1.0), "100");
    EXPECT_EQ(shown(4.0, 4.0), "100") << "also when the players have set it to run faster";
    EXPECT_EQ(shown(0.99, 1.0), "100") << "the clock's own wavering is no news";
    EXPECT_EQ(shown(1.01, 1.0), "100");
    EXPECT_EQ(shown(0.97, 1.0), "97");
    EXPECT_EQ(shown(0.5, 1.0), "50");
    EXPECT_EQ(shown(1.2, 1.0), "120") << "a game that makes up for a wait";
    EXPECT_EQ(shown(1.0, 0.0), "-") << "no speed is set";
    reading.speed.reset();
    EXPECT_EQ(Find(BuildRows(reading), "Sim speed")->number, "-");
  }

  TEST(
    PerformanceReading,
    AGameThatStartsAnewIsNotMeasuredAgainstTheOneBefore
  )
  {
    History history;
    Usage usage;
    usage.at = 5.0;
    usage.gameTick = 9000.0;
    history.Add(usage);
    usage.at = 5.5;
    usage.gameTick = 3.0;
    history.Add(usage);
    EXPECT_FALSE(history.Read(5.5, 0.0, 8).speed);
    usage.at = 6.0;
    usage.gameTick = 8.0;
    history.Add(usage);
    usage.at = 6.5;
    usage.gameTick = 13.0;
    history.Add(usage);
    EXPECT_DOUBLE_EQ(*history.Read(6.5, 0.0, 8).speed, 1.0);
  }

  TEST(
    PerformanceReading,
    ProcessorAndCardAreTheGamesOwnShare
  )
  {
    History history;
    Usage usage;
    usage.at = 1.0;
    usage.cpuSeconds = 50.0;
    usage.gpuMs = 0.0;
    history.Add(usage);
    usage.at = 2.0;
    usage.cpuSeconds = 53.2;
    usage.gpuMs = 708.0;
    usage.gpuFrames = 120;
    history.Add(usage);
    const Reading reading = history.Read(2.0, 0.0, 10);
    EXPECT_NEAR(*reading.cpuCores, 3.2, 1e-9);
    EXPECT_NEAR(*reading.cpuShare, 0.32, 1e-9);
    EXPECT_NEAR(*reading.gpuShare, 0.708, 1e-9);
    EXPECT_NEAR(*reading.gpuMs, 5.9, 1e-9);
  }

  TEST(
    PerformanceReading,
    TheLimitIsWhatTheFrameWaitsForMost
  )
  {
    EXPECT_EQ(LimitOf(8.3, 5.0, 0.1, 0.2), Limit::FrameLimit);
    EXPECT_EQ(LimitOf(16.7, 0.0, 12.0, 0.2), Limit::Display);
    EXPECT_EQ(LimitOf(25.0, 0.0, 0.3, 14.0), Limit::Gpu);
    EXPECT_EQ(LimitOf(25.0, 0.0, 0.3, 0.4), Limit::Cpu);
    EXPECT_EQ(LimitOf(0.0, 0.0, 0.0, 0.0), Limit::Unknown);
  }

  TEST(
    PerformanceReading,
    WhatIsNotKnownIsLeftOut
  )
  {
    const std::vector<Row> rows = BuildRows(Reading{});
    EXPECT_NE(Find(rows, "FPS"), nullptr);
    for (const char* const label : {"Displayed FPS", "Sim speed", "CPU", "GPU", "RAM", "VRAM"}) {
      EXPECT_EQ(Find(rows, label), nullptr) << label;
    }
  }

  /**
   * Everything the panel can show, so that a word without its row in the document is found.
   */
  Reading Full()
  {
    Reading reading;
    reading.fps = 120.0;
    reading.fpsLow = 96.0;
    reading.displayedFps = 118.0;
    reading.inGame = true;
    reading.speed = 1.6;
    reading.speedTarget = 2.0;
    reading.cpuShare = 0.32;
    reading.cpuCores = 3.2;
    reading.cores = 10;
    reading.gpuShare = 0.71;
    reading.gpuMs = 5.9;
    reading.memory = 3 * kGigabyte;
    reading.memoryTotal = 16 * kGigabyte;
    reading.videoMemory = kGigabyte;
    reading.videoMemoryTotal = 8 * kGigabyte;
    reading.frameMs = 10.0;
    return reading;
  }

  TEST(
    PerformanceReading,
    EachWordOfThePanelIsExplainedToThePlayer
  )
  {
    std::ifstream file(SCFA_SOURCE_DIR "/docs/playing/PERFORMANCE_PANEL.md");
    const std::string page{std::istreambuf_iterator<char>(file), {}};
    ASSERT_FALSE(page.empty());
    for (const Page tab : {Page::Overview, Page::Graphics, Page::Cpu, Page::Simulation, Page::Network}) {
      EXPECT_TRUE(page.contains(std::string("| **") + NameOf(tab) + "** |")) << NameOf(tab);
      Reading reading = Full();
      reading.scene.ticks = {{1.0f, 20.0f}};
      const auto look = [&] {
        for (const Row& row : BuildRows(reading, tab)) {
          EXPECT_TRUE(row.label.empty() || row.longName || page.contains("| **" + row.label + "** |")) << row.label;
        }
      };
      reading.scene.server = ServerLink{.pingMs = 40.0, .reconnects = 1, .predicts = true};
      look();
      reading.scene.server.reset();
      reading.scene.players = {{.name = "Me", .here = true}, {.name = "Far", .pingMs = 90.0}};
      look();
    }
    for (const Limit limit : {Limit::FrameLimit, Limit::Display, Limit::Gpu, Limit::Cpu}) {
      Reading reading = Full();
      reading.limit = limit;
      const std::vector<Row> rows = BuildRows(reading);
      const std::string words = Find(rows, "Limited by")->words;
      EXPECT_TRUE(page.contains("| **" + words + "** |")) << words;
    }
  }

  TEST(
    PerformanceReading,
    AColourTellsHowFarANumberIsFromItsTarget
  )
  {
    EXPECT_EQ(StateOf(120.0, 0.0), State::Plain) << "no target, nothing to miss";
    EXPECT_EQ(StateOf(119.0, 120.0), State::Good);
    EXPECT_EQ(StateOf(110.0, 120.0), State::Low);
    EXPECT_EQ(StateOf(90.0, 120.0), State::VeryLow);
    EXPECT_EQ(StateOf(2.3, 2.0), State::Good) << "a game that catches up runs faster for a while";
  }

  TEST(
    PerformanceReading,
    TheTargetOfTheFramesIsTheLimitWhenThereIsOne
  )
  {
    Reading reading = Full();
    EXPECT_EQ(BuildRows(reading).front().whole, "");
    reading.frameLimit = 120.0;
    reading.limit = Limit::Gpu;
    EXPECT_EQ(BuildRows(reading).front().whole, "/ 120");
    EXPECT_EQ(BuildRows(reading).front().state, State::Good);
    reading.limit = Limit::Display;
    EXPECT_EQ(BuildRows(reading).front().whole, "") << "vertical sync holds them below the limit, and that is right";
    EXPECT_EQ(BuildRows(reading).front().state, State::Plain);
  }

  TEST(
    PerformanceReading,
    MemoryIsToldInMegabytesInGroupsOfThree
  )
  {
    EXPECT_EQ(Grouped(0), "0");
    EXPECT_EQ(Grouped(412), "412");
    EXPECT_EQ(Grouped(1331), "1 331");
    EXPECT_EQ(Grouped(24576), "24 576");
    EXPECT_EQ(Grouped(1000000), "1 000 000");
    const std::vector<Row> rows = BuildRows(Full());
    const Row* const row = Find(rows, "RAM");
    ASSERT_NE(row, nullptr);
    EXPECT_EQ(row->number, "3 072");
    EXPECT_EQ(row->unit, "MB");
    EXPECT_EQ(row->whole, "/ 16 384");
  }

  TEST(
    PerformanceReading,
    ASmallScreenLosesTheBarsFirstAndNeverTheNumbers
  )
  {
    const Shape wide = ChooseShape(1920.0f, 200.0f, 70.0f, 110.0f);
    EXPECT_TRUE(wide.bars && wide.wholes);
    const Shape phone = ChooseShape(1300.0f, 200.0f, 70.0f, 110.0f);
    EXPECT_TRUE(!phone.bars && phone.wholes);
    const Shape small = ChooseShape(800.0f, 200.0f, 70.0f, 110.0f);
    EXPECT_TRUE(!small.bars && !small.wholes);
  }
  TEST(
    PerformanceReading,
    TheSmallWindowHasTheNumbersOfTheLargeOne
  )
  {
    Reading reading = Full();
    reading.limit = Limit::Gpu;
    const std::vector<Pair> pairs = BuildCompact(reading);
    ASSERT_EQ(pairs.size(), 4u);
    const std::vector<Row> rows = BuildRows(reading);
    for (const Pair& pair : pairs) {
      for (const Row* const small : {&pair.left, &pair.right}) {
        const Row* const large = Find(rows, small->label);
        ASSERT_NE(large, nullptr) << small->label;
        EXPECT_EQ(small->number, large->words.empty() ? large->number : large->words) << small->label;
        EXPECT_EQ(small->state, large->state) << small->label;
      }
    }
  }

  TEST(
    PerformanceReading,
    ThePartsOfAFrameAreTheWholeFrame
  )
  {
    History history;
    Frame like;
    like.limitWaitMs = 2.0f;
    like.displayWaitMs = 1.0f;
    like.cardWaitMs = 3.0f;
    const double now = Play(history, 0.0, 200, 10.0f, like);
    const Reading reading = history.Read(now, 100.0, 8);
    EXPECT_NEAR(*reading.frameMs, 10.0, 1e-3);
    EXPECT_NEAR(reading.workMs, 4.0, 1e-3);
    EXPECT_NEAR(reading.workMs + reading.limitWaitMs + reading.displayWaitMs + reading.cardWaitMs, 10.0, 1e-3);
  }

  TEST(
    PerformanceReading,
    TheGraphShowsTheLongestFrameWhereItWas
  )
  {
    History history;
    double now = Play(history, 0.0, 500, 10.0f);
    now = Play(history, now, 1, 80.0f);
    now = Play(history, now, 250, 10.0f); // 2.5 of the ten seconds later
    const Reading reading = history.Read(now, 0.0, 8);
    EXPECT_NEAR(reading.longestMs, 80.0, 1e-3);
    const auto at = std::ranges::max_element(reading.longest) - reading.longest.begin();
    EXPECT_NEAR(static_cast<double>(at), 74.0, 1.0);
  }

  TEST(
    PerformanceReading,
    TheSlowestPlayerStandsFirstAndAStepHasTheTimeOfItsSpeed
  )
  {
    Reading reading = Full();
    reading.scene.players = {{"Fast", 3.2}, {"Slow", 1.6}};
    reading.scene.ticks = {{9.0f, 20.0f}, {1.0f, 60.0f}};
    const std::vector<Row> rows = BuildRows(reading, Page::Simulation);
    const Row* const slow = Find(rows, "Slow");
    ASSERT_NE(slow, nullptr);
    EXPECT_LT(slow, Find(rows, "Fast"));
    EXPECT_EQ(slow->state, State::Low);
    const Row* const longest = Find(rows, "Longest");
    ASSERT_NE(longest, nullptr);
    EXPECT_EQ(longest->whole, "/ 50 ms") << "at twice the speed a step has half of the 100 ms";
    EXPECT_EQ(longest->state, State::VeryLow);
  }
  TEST(
    PerformanceReading,
    AColumnOfTheGraphHasTheColourOfItsOwnTime
  )
  {
    const Graph limited = TimesGraph({0.0f, 10.0f, 13.0f, 20.0f}, 10.0, 1.25, 2.0);
    ASSERT_EQ(limited.columns.size(), 4u);
    EXPECT_EQ(limited.columns[0].state, State::Plain) << "nothing was counted there";
    EXPECT_EQ(limited.columns[1].state, State::Good);
    EXPECT_EQ(limited.columns[2].state, State::Low);
    EXPECT_EQ(limited.columns[3].state, State::VeryLow);
    EXPECT_EQ(limited.target, 10.0);

    const Graph free = TimesGraph({4.0f, 4.0f, 4.0f, 12.0f}, 0.0, 1.25, 2.0);
    EXPECT_EQ(free.columns[0].state, State::Good) << "the usual time of these";
    EXPECT_EQ(free.columns[3].state, State::VeryLow) << "without a limit a stutter is seen, too";
    EXPECT_EQ(free.target, 0.0) << "nobody has set a line";
  }

  /**
   * A second of equal frames, and a card that worked for `gpuMs` in each.
   */
  Reading ReadFrames(
    const Frame& like,
    const double gpuMs
  )
  {
    History history;
    double now = 0.0;
    history.Add(Usage{.at = 0.0});
    for (int count = 1; count <= 100; ++count) {
      now += static_cast<double>(like.ms) / 1000.0;
      Frame frame = like;
      frame.at = now;
      history.Add(frame);
    }
    Usage usage{.at = now};
    usage.gpuMs = 100.0 * gpuMs;
    usage.gpuFrames = 100;
    history.Add(usage);
    return history.Read(now, 0.0, 8, {});
  }

  TEST(
    PerformanceReading,
    ARendererThatTellsNoWaitsNamesNoWrongLimit
  )
  {
    // Direct3D 9 and 11: a frame of 10 ms, and nobody says how much of it was waiting.
    const Frame silent{.ms = 10.0f, .limitWaitMs = 0.0f, .displayWaitMs = 0.0f, .cardWaitMs = -1.0f};
    const Reading waits = ReadFrames(silent, 3.0);
    EXPECT_FALSE(waits.waitsTold);
    EXPECT_EQ(waits.limit, Limit::Unknown);
    EXPECT_EQ(PictureCause(waits).by, "Unknown");
    EXPECT_EQ(PictureCause(waits).next.find("(CPU)"), std::string::npos);
    EXPECT_EQ(Find(BuildRows(waits, Page::Cpu), "Work"), nullptr);
    EXPECT_EQ(ReadFrames(silent, 9.9).limit, Limit::Unknown) << "the card's time may hold the processor's there";
    // What is known without the waits is still said.
    Frame limited = silent;
    limited.limitWaitMs = 5.0f;
    EXPECT_EQ(ReadFrames(limited, 3.0).limit, Limit::FrameLimit);
    // The same frame with waits that are told: the processor's work fills it.
    Frame told = silent;
    told.cardWaitMs = 0.0f;
    EXPECT_EQ(ReadFrames(told, 3.0).limit, Limit::Cpu);
  }

  TEST(
    PerformanceReading,
    ACardThatIsBusyForTheWholeFrameIsTheLimitThoughThePresentWaited
  )
  {
    const Frame waited{.ms = 25.0f, .limitWaitMs = 0.0f, .displayWaitMs = 18.0f, .cardWaitMs = 1.0f};
    EXPECT_EQ(ReadFrames(waited, 24.5).limit, Limit::Gpu);
    EXPECT_EQ(ReadFrames(waited, 6.0).limit, Limit::Display);
    EXPECT_EQ(ReadFrames(waited, 22.5).limit, Limit::Display) << "a card with little to do runs slower to save power";
  }

  TEST(
    PerformanceReading,
    AGameThatIsSlowerThanItsSlowestComputerWaitsForSomebodyElse
  )
  {
    Reading reading;
    reading.inGame = true;
    reading.speedTarget = 1.0;
    reading.scene.players = {{.name = "Old", .speed = 0.8}, {.name = "Far", .speed = 5.0}};
    reading.scene.net.waitsFor = "Far";
    reading.scene.net.last.wait = Wait::Data;
    reading.speed = 0.8;
    EXPECT_EQ(SpeedCause(reading).by, "Old");
    reading.speed = 0.4;
    EXPECT_EQ(SpeedCause(reading).by, "Waits for Far");
  }

  TEST(
    PerformanceReading,
    AWindowThatWasAwayIsNoSlowFrame
  )
  {
    History history;
    history.Add(Frame{.at = 1.0, .ms = 10.0f});
    history.Add(Frame{.at = 61.0, .ms = 60000.0f});
    history.Add(Frame{.at = 61.01, .ms = 10.0f});
    const Reading reading = history.Read(61.01, 0.0, 8, {});
    ASSERT_TRUE(reading.fps.has_value());
    EXPECT_NEAR(*reading.fps, 100.0, 1e-3);
    EXPECT_NEAR(reading.longestMs, 10.0, 1e-3);
  }

  /**
   * A game at 1.5 times its speed, with a step of 20 ms every tenth of a second, until `now`; a pause makes no steps.
   */
  struct TestGame
  {
    History history;
    double now = 0.0;
    double tick = 0.0;

    void Run(
      const double seconds,
      const bool paused
    )
    {
      for (double until = now + seconds; now < until - 1e-9;) {
        now += History::kBeat;
        tick += paused ? 0.0 : 7.5;
        history.Add(Usage{.at = now, .cpuSeconds = now, .gameTick = tick, .speedTarget = 1.5, .paused = paused});
        std::vector<Tick> steps;
        for (int step = 4; step >= 0 && !paused; --step) {
          steps.push_back({0.1f * static_cast<float>(step), 20.0f});
        }
        history.Add(steps, now);
      }
    }

    [[nodiscard]] Reading Read() const
    {
      Scene scene;
      scene.players = {{.name = "Ada", .speed = 1.5, .here = true}};
      return history.Read(now, 0.0, 8, std::move(scene));
    }
  };

  TEST(
    PerformanceReading,
    AfterItsEndTheGameStandsAtItsLastSpeed
  )
  {
    TestGame play;
    play.Run(12.0, false);
    play.now += History::kBeat;
    play.history.Add(Usage{.at = play.now, .gameTick = play.tick, .speedTarget = 1.5, .paused = true, .over = true});
    const Reading ended = play.Read();
    EXPECT_TRUE(ended.over);
    ASSERT_TRUE(ended.speed.has_value());
    EXPECT_NEAR(*ended.speed, 1.5, 0.02);
    const std::vector<Row> rows = BuildRows(ended, Page::Simulation);
    EXPECT_EQ(Find(rows, "Paused at"), nullptr);
    ASSERT_NE(Find(rows, "Ended at"), nullptr);
    EXPECT_TRUE(Find(rows, "Ended at")->frozen);
  }

  TEST(
    PerformanceReading,
    WithoutAPingNothingIsSaidOfItsJitter
  )
  {
    Reading reading;
    reading.inGame = true;
    reading.scene.players = {{.name = "Ada", .here = true}, {.name = "Bob"}};
    const std::vector<Row> unknown = BuildRows(reading, Page::Network);
    const Row* const ping = Find(unknown, "Longest ping");
    ASSERT_NE(ping, nullptr);
    EXPECT_TRUE(ping->whole.empty()) << ping->whole;
    reading.scene.players[1].pingMs = 40.0;
    EXPECT_EQ(Find(BuildRows(reading, Page::Network), "Longest ping")->whole, "jitter 0 ms");
  }

  TEST(
    PerformanceReading,
    APauseKeepsWhatOnlyARunningGameMakes
  )
  {
    TestGame play;
    play.Run(12.0, false);
    const Reading before = play.Read();
    play.Run(60.0, true);
    const Reading paused = play.Read();

    ASSERT_TRUE(paused.speed.has_value());
    EXPECT_NEAR(*paused.speed, 1.5, 1e-6);
    EXPECT_EQ(paused.speeds, before.speeds);
    // The pause is known one beat after it began at the latest, so the steps may stand half a second further back.
    ASSERT_GE(paused.scene.ticks.size(), before.scene.ticks.size() - 5);
    EXPECT_LE(paused.scene.ticks.back().age, static_cast<float>(History::kBeat));
    EXPECT_TRUE(paused.cpuShare.has_value()) << "what goes on in a pause is still measured";

    for (const Page page : {Page::Overview, Page::Simulation}) {
      const std::vector<Row> ran = BuildRows(before, page);
      const std::vector<Row> stands = BuildRows(paused, page);
      ASSERT_EQ(stands.size(), ran.size()) << NameOf(page) << ": no row goes and none comes";
      for (std::size_t index = 0; index < ran.size(); ++index) {
        if (ran[index].label != "Sim speed") {
          EXPECT_EQ(stands[index].label, ran[index].label);
        }
        EXPECT_EQ(stands[index].number, ran[index].number) << ran[index].label;
      }
      const Row* const speed = Find(stands, "Paused at");
      ASSERT_NE(speed, nullptr);
      EXPECT_EQ(speed->number, "100");
      EXPECT_EQ(speed->whole, Find(ran, "Sim speed")->whole);
      EXPECT_TRUE(speed->frozen);
      EXPECT_FALSE(Find(ran, "Sim speed")->frozen);
    }
    EXPECT_EQ(BuildCompact(paused).size(), BuildCompact(before).size());
  }

  TEST(
    PerformanceReading,
    AfterAPauseTheNumbersGoOnWithoutAGap
  )
  {
    TestGame play;
    play.Run(12.0, false);
    play.Run(60.0, true);
    for (int beat = 0; beat < 6; ++beat) {
      play.Run(History::kBeat, false);
      const Reading reading = play.Read();
      ASSERT_TRUE(reading.speed.has_value()) << "beat " << beat;
      EXPECT_NEAR(*reading.speed, 1.5, 1e-6) << "the pause counts in no speed";
      EXPECT_EQ(std::ranges::count(reading.speeds, 0.0f), 0) << "no hole in the graph";
      EXPECT_GE(reading.scene.ticks.size(), 90u);
      EXPECT_TRUE(std::ranges::is_sorted(reading.scene.ticks, std::ranges::greater{}, &Tick::age));
    }
  }

  TEST(
    PerformanceReading,
    TheMomentUntilTheFirstTickAfterAPauseIsNoSlowGame
  )
  {
    TestGame play;
    play.Run(12.0, false);
    play.Run(5.0, true);
    const auto letGo = [&] { // the pause is taken back, and no tick has come yet
      play.now += History::kBeat;
      play.history.Add(Usage{.at = play.now, .gameTick = play.tick, .speedTarget = 1.5});
    };
    letGo();
    EXPECT_TRUE(play.Read().paused);
    for (int beat = 0; beat < 6; ++beat) {
      play.Run(History::kBeat, false);
      const Reading reading = play.Read();
      EXPECT_FALSE(reading.paused);
      EXPECT_NEAR(std::ranges::min(reading.speeds), 1.0f, 1e-5f) << "beat " << beat;
    }
    // But a game that waits for a player after its pause is not called paused for ever.
    play.Run(2.0, true);
    letGo();
    letGo();
    letGo();
    EXPECT_FALSE(play.Read().paused);
  }

  TEST(
    PerformanceReading,
    AnotherGameTakesNothingFromThePausedOne
  )
  {
    TestGame play;
    play.Run(12.0, false);
    play.Run(5.0, true);
    play.tick = 1.0;
    play.Run(History::kBeat, true);
    const Reading reading = play.Read();
    EXPECT_FALSE(reading.speed.has_value());
    EXPECT_TRUE(reading.scene.ticks.empty());
    EXPECT_EQ(std::ranges::count(reading.speeds, 0.0f), static_cast<std::ptrdiff_t>(reading.speeds.size()));
  }

  TEST(
    PerformanceReading,
    TheGraphOfTheSpeedShowsWhenTheGameSagged
  )
  {
    History history;
    double tick = 0.0;
    double now = 0.0;
    for (int beat = 0; beat <= 24; ++beat, now += History::kBeat) {
      history.Add(Usage{.at = now, .gameTick = tick, .speedTarget = 2.0});
      tick +=
        beat < 12 || beat >= 16 ? 10.0 : 5.0; // twice the speed is twenty ticks a second; for two seconds half of it
    }
    const Reading reading = history.Read(now - History::kBeat, 0.0, 8);
    EXPECT_NEAR(*reading.speed, 2.0, 1e-6);
    ASSERT_EQ(reading.speeds.size(), 20u);
    EXPECT_NEAR(reading.speeds.back(), 1.0, 1e-6);
    EXPECT_NEAR(*std::ranges::min_element(reading.speeds), 0.5, 1e-6);
    Reading in = reading;
    in.inGame = true;
    const std::vector<Row> rows = BuildRows(in, Page::Simulation);
    const Row* const graph = Find(rows, "Last 10 s");
    ASSERT_NE(graph, nullptr);
    ASSERT_TRUE(graph->graph.has_value());
    const auto red = std::ranges::count(graph->graph->columns, State::VeryLow, &Graph::Column::state);
    EXPECT_EQ(red, 5) << "each column looks at the second before it, so the edges of the sag belong to it";
  }
  TEST(
    PerformanceReading,
    TheGameAndOtherProgramsAreToldApart
  )
  {
    History history;
    Usage before{.at = 0.0};
    before.processors.assign(4, {});
    Usage after{.at = 1.0, .cpuSeconds = 0.4};
    after.processors = {{1.0, 1.0}, {1.0, 1.0}, {0.0, 1.0}, {0.0, 1.0}};
    history.Add(before);
    history.Add(after);
    Scene scene;
    scene.kinds = {{"Performance", {0, 1}}, {"Efficiency", {2, 3}}};
    Reading reading = history.Read(1.0, 0.0, 4, scene);
    EXPECT_NEAR(*reading.cpuShare, 0.1, 1e-9);
    EXPECT_NEAR(*reading.othersShare, 0.4, 1e-9);
    EXPECT_EQ(WhoFills(reading), Filled::OtherPrograms) << "the fast processors are full";
    reading.cpuShare = 0.45;
    reading.othersShare = 0.05;
    EXPECT_EQ(WhoFills(reading), Filled::GameEverywhere);
    reading.processors = {0.9, 0.1, 0.0, 0.0};
    reading.limit = Limit::Cpu;
    EXPECT_EQ(WhoFills(reading), Filled::GameOneThread) << "room is left, and one thread cannot use it";
    reading.limit = Limit::Gpu;
    EXPECT_EQ(WhoFills(reading), Filled::Nothing);
  }

  TEST(
    PerformanceReading,
    WhatTheSystemDoesNotTellIsLeftOutAndNotRenamed
  )
  {
    Reading reading = Full();
    reading.cpuShare = 0.2;
    reading.allShare = 0.5;
    reading.othersShare = 0.3;
    EXPECT_NE(Find(BuildRows(reading, Page::Cpu), "Other programs"), nullptr);
    reading.othersShare.reset();
    reading.allShare.reset(); // Android
    const std::vector<Row> own = BuildRows(reading, Page::Cpu);
    EXPECT_NE(Find(own, "This game"), nullptr);
    EXPECT_EQ(Find(own, "Other programs"), nullptr);
    EXPECT_EQ(Find(own, "All programs"), nullptr);
    reading.cpuShare.reset();
    reading.allShare = 0.5;
    const std::vector<Row> all = BuildRows(reading, Page::Cpu);
    EXPECT_EQ(Find(all, "This game"), nullptr) << "the load of the computer is not that of the game";
    EXPECT_NE(Find(all, "All programs"), nullptr);
  }

  TEST(
    PerformanceReading,
    TheProcessorsLoadIsThatOfAllProgramsWithTheGamesPartBehindIt
  )
  {
    Reading reading = Full();
    reading.cores = 32;
    reading.cpuCores = 2.4;
    reading.cpuShare = 2.4 / 32.0;
    reading.allShare = 0.27;
    const std::vector<Row> rows = BuildRows(reading);
    const Row* cpu = Find(rows, "CPU");
    ASSERT_NE(cpu, nullptr);
    EXPECT_EQ(cpu->number, "27");
    EXPECT_NEAR(*cpu->share, 0.27, 1e-9);
    EXPECT_EQ(cpu->whole, "game 2.4 cores");
    const std::vector<Pair> small = BuildCompact(reading);
    const auto pair = std::ranges::find_if(small, [](const Pair& one) {
      return one.right.label == "CPU";
    });
    ASSERT_NE(pair, small.end());
    EXPECT_EQ(pair->right.number, "27") << "the small window shows the same number";

    reading.cpuShare.reset();
    reading.cpuCores.reset();
    const std::vector<Row> untold = BuildRows(reading);
    cpu = Find(untold, "CPU");
    ASSERT_NE(cpu, nullptr);
    EXPECT_EQ(cpu->number, "27");
    EXPECT_EQ(cpu->whole, "") << "no part is called the game's when the system does not tell it";

    reading = Full(); // Android tells only the game's own time
    const std::vector<Row> own = BuildRows(reading);
    cpu = Find(own, "CPU");
    ASSERT_NE(cpu, nullptr);
    EXPECT_EQ(cpu->number, "32");
    EXPECT_EQ(cpu->whole, "3.2 / 10 cores");
  }

  TEST(
    PerformanceReading,
    ThePictureHasACauseAReasonAndANextLimit
  )
  {
    Reading reading = Full();
    reading.frameLimit = 0.0;
    reading.frameMs = 10.0;
    reading.gpuMs = 9.8;
    reading.workMs = 4.0;
    reading.limit = Limit::Gpu;
    Cause cause = PictureCause(reading);
    EXPECT_EQ(cause.by, "GPU");
    EXPECT_EQ(cause.reason, "Busy 9.8 of 10.0 ms");
    EXPECT_EQ(cause.next, "About 250 FPS (CPU)");
    reading.frameLimit = 144.0;
    EXPECT_EQ(PictureCause(reading).next, "144 FPS (frame rate limit)") << "the lowest of the others comes first";
    reading.frameLimit = 100.0;
    reading.limit = Limit::FrameLimit;
    reading.gpuMs = 5.0;
    cause = PictureCause(reading);
    EXPECT_EQ(cause.reason, "Set to 100 FPS");
    EXPECT_EQ(cause.next, "About 200 FPS (GPU)");
    reading.workMs = 12.0;
    reading.gpuMs = 11.0;
    EXPECT_EQ(PictureCause(reading).next, "") << "work side by side: no number says what would follow";
    reading.limit = Limit::Unknown;
    EXPECT_EQ(PictureCause(reading).by, "Unknown");
    reading.limit = Limit::Display;
    EXPECT_EQ(PictureCause(reading).by, "The display");
    reading.scene.vsync = true;
    EXPECT_EQ(PictureCause(reading).by, "Vertical sync");
  }

  TEST(
    PerformanceReading,
    TheSlowestComputerIsNamedAndTheOneAfterIt
  )
  {
    Reading reading = Full();
    reading.speedTarget = 2.0;
    reading.speed = 2.0;
    reading.scene.players = {{.name = "Me", .speed = 4.0, .here = true}, {.name = "Old", .speed = 2.5}};
    Cause cause = SpeedCause(reading);
    EXPECT_TRUE(cause.good);
    EXPECT_EQ(cause.by, "Chosen game speed");
    EXPECT_EQ(cause.next, "Up to 2.5x (Old)");

    reading.speed = 1.0;
    EXPECT_EQ(SpeedCause(reading).by, "Unknown") << "no reason is made up";
    reading.scene.net.waitsFor = "Far";
    reading.scene.net.last.wait = Wait::Data;
    EXPECT_EQ(SpeedCause(reading).by, "Waits for Far");
    EXPECT_EQ(SpeedCause(reading).reason, "Orders have not arrived");
    reading.scene.ticks = {{0.1f, 70.0f}};
    EXPECT_EQ(SpeedCause(reading).by, "This computer");
    EXPECT_EQ(SpeedCause(reading).reason, "A step takes 70 ms, 50 are allowed");

    // The game goes at the lowest answer of all, so that player stands before a slow tick here.
    reading.scene.players[1].speed = 0.6;
    reading.scene.players[0].speed = 1.6;
    cause = SpeedCause(reading);
    EXPECT_FALSE(cause.good);
    EXPECT_EQ(cause.by, "Old");
    EXPECT_EQ(cause.reason, "Reaches 0.6x at most");
    EXPECT_EQ(cause.next, "Up to 1.6x (this computer)");
  }

  TEST(
    PerformanceReading,
    TheWorstLinkStandsFirstInTheColourOfItsWorseNumber
  )
  {
    Reading reading = Full();
    EXPECT_EQ(BuildRows(reading, Page::Network).size(), 1u) << "alone there is nothing to tell";
    reading.scene.players = {
      {.name = "Me", .here = true},
      {.name = "Near", .pingMs = 20.0, .lossPercent = 5.0},
      {.name = "Far", .pingMs = 200.0, .lossPercent = 0.0, .relayed = true},
    };
    reading.scene.net.columns = {{.pingMs = 0.0f}, {.pingMs = 200.0f}, {.pingMs = 400.0f}};
    const std::vector<Row> rows = BuildRows(reading, Page::Network);
    EXPECT_EQ(Find(rows, "Me"), nullptr) << "nobody has a link to oneself";
    const Row* const far = Find(rows, "Far");
    const Row* const near = Find(rows, "Near");
    ASSERT_NE(far, nullptr);
    ASSERT_NE(near, nullptr);
    EXPECT_LT(far, near);
    EXPECT_EQ(far->state, State::Low);
    EXPECT_EQ(far->whole, "relay, 0.0 % lost");
    EXPECT_EQ(near->state, State::VeryLow) << "a short way that loses packets is a bad one";
    EXPECT_EQ(Find(rows, "Longest ping")->number, "200");
    // A link over Steam says so, also where Steam relays it, and before its first packets were counted.
    reading.scene.players[1].steam = true;
    reading.scene.players[2].steam = true;
    reading.scene.players[2].lossPercent = -1.0;
    const std::vector<Row> overSteam = BuildRows(reading, Page::Network);
    EXPECT_EQ(Find(overSteam, "Near")->whole, "Steam, 5.0 % lost");
    EXPECT_EQ(Find(overSteam, "Far")->whole, "Steam");
    const Row* const graph = Find(rows, "Last 10 s");
    ASSERT_NE(graph, nullptr);
    EXPECT_EQ(graph->graph->columns[2].state, State::VeryLow);

    reading.scene.server = ServerLink{.pingMs = 40.0, .lossPercent = 0.2};
    reading.scene.net.jitterMs = 3.4;
    const std::vector<Row> served = BuildRows(reading, Page::Network);
    EXPECT_EQ(Find(served, "Ping")->whole, "jitter 3 ms");
    EXPECT_EQ(Find(served, "Packet loss")->number, "0.2");
  }

  /**
   * `count` processors of one speed and cache, each with the name when the system has one.
   */
  void Put(
    std::vector<platform::processors::Traits>& into,
    const std::size_t count,
    const double speed,
    const std::uint64_t megabytes = 0,
    const char* const name = ""
  )
  {
    into.insert(into.end(), count, {.speed = speed, .cache = megabytes * 1024 * 1024, .name = name});
  }

  /**
   * "Performance 8, Efficiency 16".
   */
  [[nodiscard]] std::string Sorted(
    const std::vector<platform::processors::Traits>& traits
  )
  {
    std::string text;
    for (const platform::processors::Kind& kind : platform::processors::SortIntoKinds(traits)) {
      text += (text.empty() ? "" : ", ") + kind.name + " " + std::to_string(kind.members.size());
    }
    return text;
  }

  /**
   * Shapes of processors, not readings of real ones: classes on Windows, clocks or capacities on Linux, names on macOS.
   */
  TEST(
    Processors,
    EveryShapeOfProcessorHasItsKinds
  )
  {
    struct Shape
    {
      const char* what;
      const char* kinds;
      std::vector<std::array<double, 3>> parts; // count, speed, cache in MB
    };
    const std::vector<Shape> shapes = {
      {"equal cores", "Cores 16", {{16, 1, 32}}},
      {"equal cores whose best clocks differ a little", "Cores 16", {{4, 5700, 32}, {12, 5450, 32}}},
      {"one half with a stacked cache", "Large cache 16, Cores 16", {{16, 1, 96}, {16, 1, 32}}},
      {"halves of 16 and 8 MB are no such chip", "Cores 10", {{5, 1, 16}, {5, 1, 8}}},
      {"two classes", "Performance 16, Efficiency 16", {{16, 2, 36}, {16, 1, 36}}},
      {"two classes and slow ones without a cache",
       "Performance 12, Efficiency 8, Low power 2",
       {{12, 2, 24}, {8, 1, 24}, {2, 1, 0}}},
      {"small cores of the same design", "Performance 8, Efficiency 16", {{8, 5100, 16}, {16, 3300, 8}}},
      {"a phone with one fast core",
       "Prime 1, Performance 5, Efficiency 2",
       {{1, 1024, 12}, {3, 870, 12}, {2, 830, 12}, {2, 320, 12}}},
      {"two near clocks among the fast ones",
       "Performance 10, Efficiency 10",
       {{5, 1024, 16}, {5, 997, 8}, {10, 730, 16}}},
      {"four speeds", "Prime 1, Performance 4, Efficiency 2", {{1, 1000, 8}, {2, 800, 8}, {2, 600, 8}, {2, 300, 8}}},
    };
    for (const Shape& shape : shapes) {
      std::vector<platform::processors::Traits> traits;
      for (const auto& [count, speed, cache] : shape.parts) {
        Put(traits, static_cast<std::size_t>(count), speed, static_cast<std::uint64_t>(cache));
      }
      EXPECT_EQ(Sorted(traits), shape.kinds) << shape.what;
      std::ranges::reverse(traits);
      EXPECT_EQ(Sorted(traits), shape.kinds) << shape.what << ", the slow ones first";
    }
    std::vector<platform::processors::Traits> named;
    Put(named, 6, 1.0 / 3, 0, "Efficiency");
    Put(named, 4, 0.5, 0, "Performance");
    Put(named, 2, 1.0, 0, "Super");
    EXPECT_EQ(Sorted(named), "Super 2, Performance 4, Efficiency 6") << "the system's own names";
    EXPECT_EQ(Sorted({}), "");
  }

  TEST(
    Processors,
    EachOneOfThisComputerIsInOneKind
  )
  {
    const std::size_t count = platform::processors::ReadTimes().size();
    std::vector<int> seen(count, 0);
    for (const platform::processors::Kind& kind :
         platform::processors::SortIntoKinds(platform::processors::ReadTraits(count))) {
      EXPECT_FALSE(kind.name.empty());
      for (const std::size_t index : kind.members) {
        ASSERT_LT(index, count);
        ++seen[index];
      }
    }
    EXPECT_EQ(std::ranges::count(seen, 1), static_cast<std::ptrdiff_t>(count));
  }
} // namespace
