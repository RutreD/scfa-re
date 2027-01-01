// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// How many finished pictures may wait for the display (src/scfa/gal/DisplayPace.h, issue #1413), without a display.

#include "scfa/gal/DisplayPace.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <random>

#include <gtest/gtest.h>

namespace
{
  using scfa::gal::DisplayPace;
  using scfa::gal::DisplaySignals;
  using scfa::gal::DisplayWait;
  using scfa::gal::FollowsDisplay;
  using scfa::gal::gShownScene;
  using scfa::gal::PicturesOut;
  using scfa::gal::ShownScene;
  using scfa::gal::ShowsWhenDrawn;
  using scfa::gal::SilentDisplay;

  constexpr double kRefresh = 1000.0 / 60.0;
  constexpr ShownScene kMenu{false, kRefresh};

  /**
   * A display of 60 Hz, a card that draws one picture after another, and a processor that prepares the next as soon as
   * no more pictures than allowed wait. Times in milliseconds.
   */
  struct Machine
  {
    double now = 0.0;
    double cardFree = 0.0;
    double lastShown = 0.0;
    double lastWaitEnd = 0.0;
    double vary = 0.0; ///< how much more or less than its middle a picture may take, as a part of it
    std::minstd_rand random{5};
    std::deque<double> waiting; ///< when the display takes each picture that was shown

    struct Average
    {
      double frame = 0.0;
      double delay = 0.0; ///< from the start of a picture, where it takes the mouse's messages, to the display
    };

    /**
     * Draws `count` pictures. `held` is what a frame limit adds to each frame.
     */
    Average Draw(
      DisplayPace& pace,
      const int count,
      const double processor,
      const double card,
      const int setting = 0,
      const bool world = false,
      const double held = 0.0
    )
    {
      Average average;
      const double start = now;
      for (int picture = 0; picture < count; ++picture) {
        const double begun = now;
        now += Varied(processor);
        cardFree = std::max(now, cardFree) + Varied(card);
        lastShown = std::max(std::ceil(cardFree / kRefresh - 1.0e-9) * kRefresh, lastShown + kRefresh);
        waiting.push_back(lastShown);
        average.delay += (lastShown - begun) / count;
        now += held;
        const double waitBegin = now;
        while (!waiting.empty() && waiting.front() <= now) {
          waiting.pop_front();
        }
        while (waiting.size() >= static_cast<std::size_t>(pace.Allowed(setting, world))) {
          now = waiting.front();
          waiting.pop_front();
        }
        pace.Note(now - lastWaitEnd, now - waitBegin, {world, kRefresh});
        lastWaitEnd = now;
      }
      average.frame = (now - start) / count;
      return average;
    }

  private:
    [[nodiscard]] double Varied(
      const double milliseconds
    )
    {
      return milliseconds * (1.0 + vary * std::uniform_real_distribution<double>(-1.0, 1.0)(random));
    }
  };

  /**
   * How many pictures of these times are drawn before what is allowed changes to `allowed`; at most 100000.
   */
  int PicturesUntil(
    DisplayPace& pace,
    const int allowed,
    const double frameMs,
    const double waitMs
  )
  {
    int pictures = 0;
    while (pace.Allowed(0, false) != allowed && pictures < 100000) {
      pace.Note(frameMs, waitMs, kMenu);
      ++pictures;
    }
    return pictures;
  }
} // namespace

TEST(
  DisplayPace,
  EachPictureThatMayWaitIsARefreshOfDelay
)
{
  for (int setting = 1; setting <= 3; ++setting) {
    Machine machine;
    DisplayPace pace;
    static_cast<void>(machine.Draw(pace, 20, 2.0, 3.0, setting));
    const Machine::Average average = machine.Draw(pace, 200, 2.0, 3.0, setting);
    EXPECT_NEAR(average.frame, kRefresh, 0.01) << setting;
    EXPECT_NEAR(average.delay, setting * kRefresh, 0.01) << setting;
  }
}

TEST(
  DisplayPace,
  TheMenusHaveOneAndAMatchTwo
)
{
  const DisplayPace pace;
  EXPECT_EQ(pace.Allowed(0, false), 1);
  EXPECT_EQ(pace.Allowed(0, true), 2);
  for (const bool world : {false, true}) {
    EXPECT_EQ(pace.Allowed(1, world), 1);
    EXPECT_EQ(pace.Allowed(3, world), 3);
    EXPECT_EQ(pace.Allowed(50, world), 3);
  }
}

TEST(
  DisplayPace,
  APictureThatMissesRefreshesWithOneGetsAnother
)
{
  // The processor and the card together take longer than a refresh, and neither does alone.
  Machine machine;
  DisplayPace alone;
  EXPECT_NEAR(machine.Draw(alone, 100, 8.0, 12.0, 1).frame, 2.0 * kRefresh, 0.5) << "every second refresh with one";

  machine = {};
  DisplayPace pace;
  static_cast<void>(machine.Draw(pace, 10, 8.0, 12.0));
  EXPECT_EQ(pace.Allowed(0, false), 2);
  EXPECT_NEAR(machine.Draw(pace, 500, 8.0, 12.0).frame, kRefresh, 0.1);
}

TEST(
  DisplayPace,
  AMatchIsNeverSlowerNorLaterThanWithTheSystemsThree
)
{
  struct Load
  {
    double processor;
    double card;
    double vary;
    bool fits; ///< into the refreshes, with two
  };
  // Round one refresh of the card's time two pictures lose up to one of seven.
  for (const Load load :
       {Load{5.0, 10.0, 0.0, true},
        Load{10.0, 10.0, 0.0, true},
        Load{8.0, 12.0, 0.25, true},
        Load{12.0, 12.0, 0.25, true},
        Load{16.0, 10.0, 0.25, false},
        Load{12.0, 17.0, 0.0, false},
        Load{12.0, 17.0, 0.25, false},
        Load{14.0, 18.0, 0.0, false},
        Load{12.0, 20.0, 0.0, false},
        Load{5.0, 25.0, 0.0, false}}) {
    SCOPED_TRACE(testing::Message() << load.processor << " and " << load.card << " ms, +-" << load.vary);
    DisplayPace pace;
    Machine machine;
    machine.vary = load.vary;
    const Machine::Average average = machine.Draw(pace, 20000, load.processor, load.card, 0, true);
    DisplayPace withThree;
    Machine other;
    other.vary = load.vary;
    const Machine::Average three = other.Draw(withThree, 20000, load.processor, load.card, 3, true);
    EXPECT_LT(average.frame, 1.01 * three.frame);
    EXPECT_LT(average.delay, three.delay + 0.5);
    if (load.fits) {
      EXPECT_LT(average.delay, three.delay - 0.9 * kRefresh) << "a refresh sooner";
    }
  }
}

TEST(
  DisplayPace,
  PicturesThatFitAndFramesThatALimitHoldsGetNoMore
)
{
  Machine machine;
  DisplayPace pace;
  static_cast<void>(machine.Draw(pace, 2000, 4.0, 8.0));
  EXPECT_EQ(pace.Allowed(0, false), 1);
  // 30 frames a second, which the display does not hold back.
  static_cast<void>(machine.Draw(pace, 2000, 4.0, 8.0, 0, false, 2.0 * kRefresh - 4.0));
  EXPECT_EQ(pace.Allowed(0, false), 1);
  // One slow picture now and then.
  for (int round = 0; round < 50; ++round) {
    static_cast<void>(machine.Draw(pace, 1, 30.0, 8.0));
    static_cast<void>(machine.Draw(pace, 15, 4.0, 8.0));
  }
  EXPECT_EQ(pace.Allowed(0, false), 1);
}

TEST(
  DisplayPace,
  OneIsTriedAgainLessOftenUntilItGoesWell
)
{
  DisplayPace pace;
  EXPECT_EQ(PicturesUntil(pace, 2, 2.0 * kRefresh, 12.0), 4);
  const int first = PicturesUntil(pace, 1, kRefresh, 5.0);
  EXPECT_EQ(first, 600);
  EXPECT_EQ(PicturesUntil(pace, 2, 2.0 * kRefresh, 12.0), 4);
  EXPECT_EQ(PicturesUntil(pace, 1, kRefresh, 5.0), 2 * first);
  // The window with much to draw was closed.
  for (int picture = 0; picture < 10 * first; ++picture) {
    pace.Note(kRefresh, 5.0, kMenu);
  }
  EXPECT_EQ(PicturesUntil(pace, 2, 2.0 * kRefresh, 12.0), 4);
  EXPECT_EQ(PicturesUntil(pace, 1, kRefresh, 5.0), first);
}

/**
 * Another program on the card made a match miss about a refresh a second, and no two misses came close together.
 */
TEST(
  DisplayPace,
  AMatchThatMissesARefreshEverySecondGetsOneMorePicture
)
{
  const auto allowedAfter = [](const double rate, const double every) {
    DisplayPace pace;
    const double refresh = 1000.0 / rate;
    const int each = static_cast<int>(rate * every);
    for (int picture = 1; picture <= 5 * each; ++picture) {
      pace.Note((picture % each == 0 ? 2.0 : 1.0) * refresh, 0.5 * refresh, {true, refresh});
    }
    return pace.Allowed(0, true);
  };
  for (const double rate : {30.0, 60.0, 75.0, 120.0, 144.0, 240.0}) {
    EXPECT_EQ(allowedAfter(rate, 1.0), 3) << rate << " Hz";
    EXPECT_EQ(allowedAfter(rate, 2.5), 2) << rate << " Hz: a rare one is no reason for a later picture";
  }
}

TEST(
  DisplayPace,
  WithoutTheDisplaysRateNothingIsGuessed
)
{
  DisplayPace pace;
  for (int picture = 0; picture < 100; ++picture) {
    pace.Note(100.0, 50.0, {false, 0.0});
  }
  EXPECT_EQ(pace.Allowed(0, false), 1);
}

TEST(
  PicturesOut,
  ASignalForAPictureFromBeforeTheCountIsNotTakenForANewerOne
)
{
  PicturesOut out;
  EXPECT_TRUE(out.None());
  EXPECT_FALSE(out.MustWait(1));
  out.Taken(); // the system's signal begins with some
  out.Shown();
  EXPECT_TRUE(out.MustWait(1));
  EXPECT_FALSE(out.MustWait(2));
  out.Shown();
  EXPECT_TRUE(out.MustWait(2));
  out.Taken();
  out.Taken();
  EXPECT_TRUE(out.None());
}

namespace
{
  /**
   * A display that takes a picture each refresh, but none while it stands still, and raises a signal for each.
   */
  struct SignallingDisplay
  {
    int now = 0; ///< milliseconds
    int out = 0;
    int raised = 0;
    int stillUntil = 0;
    int longestWait = 0;

    void Pass(
      const int milliseconds
    )
    {
      for (int step = 0; step < milliseconds; ++step) {
        if (++now % 17 == 0 && now > stillUntil && out > 0) {
          --out;
          ++raised;
        }
      }
    }
    [[nodiscard]] auto Signal()
    {
      return [this](const std::chrono::milliseconds longest) {
        for (int waited = 0; raised == 0 && waited < longest.count(); ++waited) {
          Pass(1);
          longestWait = std::max(longestWait, waited + 1);
        }
        if (raised == 0) {
          return false;
        }
        --raised;
        return true;
      };
    }
    /**
     * A frame of 3 ms: shows its picture, then waits as the main loop does. Three pictures fit in the queue.
     */
    DisplaySignals::Followed Frame(
      DisplaySignals& signals,
      const int allowed
    )
    {
      Pass(3);
      signals.BeforePicture(Signal());
      while (out >= scfa::gal::kFramesAheadMost) {
        Pass(1);
      }
      ++out;
      signals.Shown();
      return signals.WaitFor(allowed, Signal());
    }
    /**
     * The most pictures that waited after a wait, in 60 frames.
     */
    int MostOut(
      DisplaySignals& signals,
      const int allowed
    )
    {
      int most = 0;
      for (int frame = 0; frame < 60; ++frame) {
        static_cast<void>(Frame(signals, allowed));
        most = std::max(most, out);
      }
      return most;
    }
  };
} // namespace

/**
 * Another program on the card, or a busy desktop, can hold the display for longer than a wait lasts. The pictures come
 * late then, and are not lost.
 */
TEST(
  DisplaySignals,
  AfterADisplayThatStoodStillNoMorePicturesWaitThanAllowed
)
{
  for (const int allowed : {1, 2}) {
    for (const int still : {60, 120, 180, 260, 400, 1000}) {
      DisplaySignals signals;
      SignallingDisplay display;
      EXPECT_LT(display.MostOut(signals, allowed), allowed);
      display.stillUntil = display.now + still;
      while (display.now < display.stillUntil + 2000) {
        static_cast<void>(display.Frame(signals, allowed));
      }
      EXPECT_FALSE(signals.Silent());
      EXPECT_LT(display.MostOut(signals, allowed), allowed) << allowed << " allowed, still for " << still << " ms";
    }
  }
}

/**
 * The same while pictures are said to be gone, as with a new size, and come after all.
 */
TEST(
  DisplaySignals,
  PicturesThatWereSaidToBeGoneAndComeLateAreFound
)
{
  for (const int allowed : {1, 2}) {
    for (const int still : {20, 60, 80, 120, 180, 260, 400, 1000}) {
      DisplaySignals signals;
      SignallingDisplay display;
      static_cast<void>(display.MostOut(signals, allowed));
      static_cast<void>(display.Frame(signals, 3));
      signals.Gone();
      display.stillUntil = display.now + still;
      while (display.now < display.stillUntil + 3000) {
        static_cast<void>(display.Frame(signals, allowed));
      }
      EXPECT_LT(display.MostOut(signals, allowed), allowed) << allowed << " allowed, still for " << still << " ms";
    }
  }
}

/**
 * A window that comes out from under another one: the frames follow the display again after a few seconds.
 */
TEST(
  DisplaySignals,
  ADisplayThatIsWellAgainIsFollowedAfterTheRest
)
{
  DisplaySignals signals;
  SignallingDisplay display;
  display.stillUntil = 60'000;
  int failed = 0;
  while (display.now < display.stillUntil) {
    static_cast<void>(display.Frame(signals, 1));
    display.out = 0; // a covered window's are dropped, and one now and then is told of
    display.raised = ++failed % 2;
  }
  const int back = display.now;
  while (signals.Silent() && display.now < back + 60'000) {
    static_cast<void>(display.Frame(signals, 1));
  }
  EXPECT_LT(display.now - back, 9000);
  while (display.now < back + 12'000) {
    static_cast<void>(display.Frame(signals, 1));
  }
  EXPECT_LT(display.MostOut(signals, 1), 1);
}

TEST(
  DisplaySignals,
  PicturesThatAreGoneAreNotWaitedForTwice
)
{
  DisplaySignals signals;
  SignallingDisplay display;
  static_cast<void>(display.MostOut(signals, 2));
  display.out = 0; // a new size
  signals.Gone();
  static_cast<void>(display.Frame(signals, 2));
  for (int frame = 0; frame < 40; ++frame) { // the count is checked once
    static_cast<void>(display.Frame(signals, 2));
  }
  display.longestWait = 0;
  EXPECT_LT(display.MostOut(signals, 2), 2);
  EXPECT_LT(display.longestWait, 18) << "each picture is waited for a refresh at most";
}

TEST(
  DisplayWait,
  WaitsOnceForEachPictureThatWasShown
)
{
  gShownScene = {};
  DisplayWait display;
  int waits = 0;
  int allowed = 0;
  const auto run = [&] {
    display.Run([&](const int most) {
      ++waits;
      allowed = most;
      return true;
    });
  };
  run();
  EXPECT_EQ(waits, 0) << "vertical sync was just switched on: nothing was shown that a signal could come for";
  display.Shown();
  run();
  run();
  EXPECT_EQ(waits, 1);
  EXPECT_EQ(allowed, 1);
  gShownScene.world = true;
  display.Shown();
  run();
  EXPECT_EQ(allowed, 2);
  gShownScene = {};
}

TEST(
  DisplayWait,
  AMenuIsShownAtOnceAndAMatchWhenTheNextFrameStarts
)
{
  EXPECT_TRUE(ShowsWhenDrawn({.world = false}, true, 0));
  EXPECT_FALSE(ShowsWhenDrawn({.world = true}, true, 0)) << "the draw thread works on it beside the rest of the frame";
  EXPECT_FALSE(ShowsWhenDrawn({.world = false}, false, 0)) << "nothing holds the next frame back, which shows it";
}

/**
 * `ren_FramesAhead` 3 is the way it was: no wait of ours, and every picture is shown when the next frame starts.
 */
TEST(
  DisplayWait,
  TheOriginalWayWaitsForNothing
)
{
  EXPECT_TRUE(FollowsDisplay(0));
  EXPECT_TRUE(FollowsDisplay(2));
  EXPECT_FALSE(FollowsDisplay(3));
  EXPECT_FALSE(ShowsWhenDrawn({.world = false}, true, 3));

  scfa::gal::gFramesAhead = 3;
  DisplayWait display;
  int waits = 0;
  const auto run = [&] {
    display.Shown();
    display.Run([&](int) {
      ++waits;
      return true;
    });
  };
  run();
  EXPECT_EQ(waits, 0);
  scfa::gal::gFramesAhead = 0;
  run();
  EXPECT_EQ(waits, 1) << "taken up in a running game";
}

TEST(
  SilentDisplay,
  RestsAfterThreeWaitsWithoutAnAnswer
)
{
  SilentDisplay display;
  EXPECT_FALSE(display.Unanswered());
  EXPECT_FALSE(display.Unanswered());
  display.Answered();
  EXPECT_FALSE(display.Unanswered());
  EXPECT_FALSE(display.Unanswered());
  EXPECT_FALSE(display.Silent());
  EXPECT_TRUE(display.Unanswered()) << "said once";
  EXPECT_TRUE(display.Silent());
  EXPECT_FALSE(display.Unanswered());
  for (int picture = 1; picture < SilentDisplay::kShortestRest; ++picture) {
    display.Answered();
  }
  EXPECT_TRUE(display.Silent());
  display.Answered();
  EXPECT_FALSE(display.Silent());
}

/**
 * A window under another one: each picture is shown only after some newer ones, so no wait for the last is ever
 * answered. It was waited for again after each answer to an old one, and a menu drew nine pictures a second.
 */
TEST(
  SilentDisplay,
  ThatAnswersOnlyForOldPicturesIsHardlyWaitedFor
)
{
  SilentDisplay display;
  int waits = 0;
  int said = 0;
  for (int picture = 0; picture < 60 * 60; ++picture) {
    if (display.Silent()) {
      display.Answered(); // for an old one, asked without a wait
    } else {
      ++waits;
      said += display.Unanswered() ? 1 : 0;
    }
  }
  EXPECT_LE(waits, 14) << "a tenth of a second each, in a minute";
  EXPECT_EQ(said, 1);
}

TEST(
  SilentDisplay,
  ThatTakesPicturesInTimeAgainIsTrustedAsBefore
)
{
  SilentDisplay display;
  const auto rest = [&] {
    int pictures = 0;
    for (; display.Silent(); ++pictures) {
      display.Answered();
    }
    return pictures;
  };
  while (!display.Unanswered()) {}
  EXPECT_EQ(rest(), SilentDisplay::kShortestRest);
  EXPECT_FALSE(display.Unanswered()) << "one wait on trial is enough, and nothing new to say";
  EXPECT_EQ(rest(), 2 * SilentDisplay::kShortestRest);
  for (int picture = 0; picture < SilentDisplay::kTrial; ++picture) {
    display.Answered();
  }
  EXPECT_FALSE(display.Unanswered());
  EXPECT_FALSE(display.Silent());
  EXPECT_FALSE(display.Unanswered());
  EXPECT_TRUE(display.Unanswered());
  EXPECT_EQ(rest(), SilentDisplay::kShortestRest);
}
