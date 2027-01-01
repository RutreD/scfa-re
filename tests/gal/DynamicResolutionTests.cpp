// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa/gal/backends/common/DynamicResolution.h (ren_RenderScaleFps): the share of the view the world is drawn at
// follows the frame rate. Checked against a simple card whose work grows with the pixel count: the share settles
// where the frame rate holds, never leaves its limits, stays put when the processor is the limit or one frame
// stalls, and comes back when the load goes.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

#include "scfa/gal/backends/common/DynamicResolution.h"

namespace
{
  using scfa::gal::DynamicResolution;

  /**
   * A card: `fixedMs` of work at any resolution plus `pixelMs` at full size, a frame thread that needs `cpuMs`, and
   * a frame limit of `limitMs` a frame (0: none).
   */
  struct Machine
  {
    float fixedMs = 3.0f;
    float pixelMs = 24.0f;
    float cpuMs = 5.0f;
    float limitMs = 0.0f;
    float displayMs = 0.0f; // a display that paces the frames: the frame thread waits on the card's fence all the same
    float hitchMs = 0.0f;   // PlayAdaptive: the processor takes this long for one frame in every second
  };

  struct Frame
  {
    float ms = 0.0f;
    float waitMs = 0.0f;
  };

  Frame FrameAt(
    const Machine& machine,
    const float share
  )
  {
    const float card = machine.fixedMs + machine.pixelMs * share * share;
    const float other = std::max(machine.cpuMs, machine.limitMs);
    const float ms = std::max(std::max(card, other), machine.displayMs);
    if (machine.displayMs > 0.0f) {
      return Frame{ms, ms - machine.cpuMs};
    }
    return Frame{ms, card > other ? card - machine.cpuMs : 0.2f};
  }

  struct Outcome
  {
    float share = 1.0f;
    float lowest = DynamicResolution::kLargestShare;
    float highest = 0.0f;
    int changes = 0;
    int lateFrames = 0; // in the second half
    float frameMs = 0.0f;
  };

  Outcome PlayFrames(
    DynamicResolution& controller,
    const Machine& machine,
    const float fps,
    const int frames,
    const float ceiling = 1.0f,
    const float startShare = 1.0f
  )
  {
    DynamicResolution::Settings settings;
    settings.targetFps = fps;
    settings.ceiling = ceiling;
    Outcome outcome;
    float share = std::min(startShare, ceiling);
    for (int index = 0; index < frames; ++index) {
      const Frame frame = FrameAt(machine, share);
      const float next = controller.Frame(settings, frame.ms, frame.waitMs);
      outcome.changes += next != share ? 1 : 0;
      share = next;
      outcome.lowest = std::min(outcome.lowest, share);
      outcome.highest = std::max(outcome.highest, share);
      if (index >= frames / 2) {
        outcome.lateFrames += frame.ms > 1000.0f / fps * DynamicResolution::kLate ? 1 : 0;
      }
    }
    outcome.share = share;
    outcome.frameMs = FrameAt(machine, share).ms;
    return outcome;
  }
} // namespace

// A battle comes into view from one frame to the next: the smaller share is judged by the battle's frames.
TEST(
  GalDynamicResolution,
  ASuddenLoadIsAnsweredAtOnce
)
{
  for (const float fps : {60.0f, 120.0f}) {
    const float target = 1000.0f / fps;
    for (const float load : {1.3f, 1.6f, 2.0f, 3.0f, 5.0f}) {
      DynamicResolution controller;
      (void)PlayFrames(controller, Machine{0.1f * target, 0.4f * target, 0.3f * target, target}, fps, 600);
      const Machine battle{0.1f * target, load * target, 0.3f * target, target};
      const Outcome second = PlayFrames(controller, battle, fps, static_cast<int>(fps));
      const Outcome settled = PlayFrames(controller, battle, fps, 300);
      EXPECT_LT(second.frameMs, target * std::max(1.06f, 1.06f * (0.1f + 0.25f * load))) << fps << ' ' << load;
      EXPECT_GE(settled.share, 0.5f);
    }
  }
}

/**
 * 3D resolution above 100 % and a frame rate to hold: the world is drawn larger only as far as the card keeps up.
 */
TEST(
  GalDynamicResolution,
  AboveTheViewsSizeOnlyWhereTheRateHolds
)
{
  DynamicResolution fast;
  const Outcome held = PlayFrames(fast, Machine{1.0f, 1.0f, 3.0f, 0.0f}, 90.0f, 2000, 2.0f, 2.0f);
  EXPECT_FLOAT_EQ(held.share, 2.0f);
  EXPECT_FLOAT_EQ(held.lowest, 2.0f);
  // 1 ms and 6 ms a view of pixels: 90 frames a second leave 11.1 ms, room for a share of about 1.3.
  DynamicResolution slower;
  const Outcome between = PlayFrames(slower, Machine{1.0f, 6.0f, 3.0f, 0.0f}, 90.0f, 2000, 2.0f, 2.0f);
  EXPECT_GT(between.share, 1.1f);
  EXPECT_LT(between.share, 1.35f);
  DynamicResolution slow;
  const Outcome under = PlayFrames(slow, Machine{1.0f, 20.0f, 3.0f, 0.0f}, 90.0f, 2000, 2.0f, 2.0f);
  EXPECT_LT(under.share, 0.75f);
}

TEST(
  GalDynamicResolution,
  NoFrameRateSetGivesTheCeiling
)
{
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.ceiling = 0.75f;
  EXPECT_FLOAT_EQ(controller.Frame(settings, 40.0f, 35.0f), 0.75f);
  settings.targetFps = -5.0f;
  EXPECT_FLOAT_EQ(controller.Frame(settings, 40.0f, 35.0f), 0.75f);
}

TEST(
  GalDynamicResolution,
  ADeviceThatDoesNotMeasureGivesTheCeiling
)
{
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.targetFps = 90.0f;
  for (int index = 0; index < 100; ++index) {
    EXPECT_FLOAT_EQ(controller.Frame(settings, 40.0f, -1.0f), 1.0f);
  }
}

TEST(
  GalDynamicResolution,
  AHeavyViewSettlesWhereTheFrameRateHolds
)
{
  // Full size takes 27 ms; 90 frames a second need 11.1 ms, which this card reaches near a share of 0.58.
  DynamicResolution controller;
  const Outcome outcome = PlayFrames(controller, Machine{}, 90.0f, 3000);
  EXPECT_GT(outcome.share, 0.54f);
  EXPECT_LT(outcome.share, 0.62f);
  EXPECT_LT(outcome.frameMs, 1000.0f / 90.0f * 1.05f);
  EXPECT_LT(outcome.lateFrames, 1500 / 20) << "more than one frame in twenty late once settled";
  EXPECT_LT(outcome.changes, 40) << "the share keeps moving";
}

TEST(
  GalDynamicResolution,
  ALowerFrameRateKeepsMoreOfTheView
)
{
  DynamicResolution ninety;
  DynamicResolution sixty;
  const Outcome fast = PlayFrames(ninety, Machine{}, 90.0f, 3000);
  const Outcome slow = PlayFrames(sixty, Machine{}, 60.0f, 3000);
  EXPECT_GT(slow.share, fast.share + 0.1f);
  EXPECT_LT(slow.frameMs, 1000.0f / 60.0f * 1.05f);
}

TEST(
  GalDynamicResolution,
  TheShareStaysInsideItsLimits
)
{
  // Too heavy for any share: it rests on the floor. A ceiling under what would fit: it rests on the ceiling.
  DynamicResolution heavy;
  const Outcome floor = PlayFrames(heavy, Machine{9.0f, 60.0f, 5.0f, 0.0f}, 90.0f, 2000);
  EXPECT_FLOAT_EQ(floor.share, 0.5f);
  EXPECT_FLOAT_EQ(floor.lowest, 0.5f);

  DynamicResolution light;
  const Outcome ceiling = PlayFrames(light, Machine{1.0f, 4.0f, 3.0f, 0.0f}, 90.0f, 2000, 0.67f);
  EXPECT_FLOAT_EQ(ceiling.share, 0.67f);
  EXPECT_FLOAT_EQ(ceiling.highest, 0.67f);
}

TEST(
  GalDynamicResolution,
  AFrameTheProcessorMadeLateCostsNoSharpness
)
{
  // 20 ms on the frame thread, 5 ms on the card: late, but drawing smaller would change nothing.
  DynamicResolution controller;
  const Outcome outcome = PlayFrames(controller, Machine{1.0f, 4.0f, 20.0f, 0.0f}, 90.0f, 2000);
  EXPECT_FLOAT_EQ(outcome.lowest, 1.0f);
  EXPECT_EQ(outcome.changes, 0);
}

TEST(
  GalDynamicResolution,
  OneStalledFrameChangesNothing
)
{
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.targetFps = 90.0f;
  for (int index = 0; index < 200; ++index) {
    ASSERT_FLOAT_EQ(controller.Frame(settings, 9.0f, 4.0f), 1.0f);
  }
  // A load or another program: half a second, all of it waiting. Then the usual frames again.
  EXPECT_FLOAT_EQ(controller.Frame(settings, 500.0f, 495.0f), 1.0f);
  for (int index = 0; index < 200; ++index) {
    EXPECT_FLOAT_EQ(controller.Frame(settings, 9.0f, 4.0f), 1.0f);
  }
}

TEST(
  GalDynamicResolution,
  TheShareComesBackWhenTheLoadGoes
)
{
  DynamicResolution controller;
  const Outcome heavy = PlayFrames(controller, Machine{}, 90.0f, 2000);
  ASSERT_LT(heavy.share, 0.7f);
  // The battle is over: the card has time to spare at full size.
  const Outcome light = PlayFrames(controller, Machine{1.0f, 4.0f, 3.0f, 0.0f}, 90.0f, 400, 1.0f, heavy.share);
  EXPECT_FLOAT_EQ(light.share, 1.0f);
}

TEST(
  GalDynamicResolution,
  TheShareComesBackUnderAFrameLimitAtTheTarget
)
{
  // A limit pins every frame to the target's length, so the frame time shows no spare time: the larger share is tried.
  DynamicResolution controller;
  const float limit = 1000.0f / 90.0f;
  const Outcome heavy = PlayFrames(controller, Machine{3.0f, 24.0f, 5.0f, limit}, 90.0f, 2000);
  ASSERT_LT(heavy.share, 0.7f);
  const Outcome light = PlayFrames(controller, Machine{1.0f, 4.0f, 3.0f, limit}, 90.0f, 3000, 1.0f, heavy.share);
  EXPECT_FLOAT_EQ(light.share, 1.0f);
}

TEST(
  GalDynamicResolution,
  TheShareComesBackWhenTheProcessorBecomesTheLimit
)
{
  DynamicResolution controller;
  const Outcome heavy = PlayFrames(controller, Machine{}, 90.0f, 2000);
  ASSERT_LT(heavy.share, 0.7f);
  const Outcome bound = PlayFrames(controller, Machine{1.0f, 4.0f, 20.0f, 0.0f}, 90.0f, 1500, 1.0f, heavy.share);
  EXPECT_FLOAT_EQ(bound.share, 1.0f);
}

TEST(
  GalDynamicResolution,
  ATryThatDoesNotFitIsRepeatedLessOften
)
{
  // Just under the target at a share of 0.9: each larger share tried is late and taken back, and the tries thin out.
  DynamicResolution controller;
  const Machine machine{3.0f, 10.0f, 5.0f, 0.0f};
  const Outcome first = PlayFrames(controller, machine, 90.0f, 4000);
  const Outcome later = PlayFrames(controller, machine, 90.0f, 4000, 1.0f, first.share);
  EXPECT_LT(later.changes, first.changes);
  EXPECT_LE(later.changes, 12) << "more than one change in 330 frames";
  EXPECT_GT(later.lowest, 0.85f);
  EXPECT_LT(later.highest, 0.96f);
}

TEST(
  GalDynamicResolution,
  ALowerCeilingIsFollowedAtOnce
)
{
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.targetFps = 90.0f;
  for (int index = 0; index < 50; ++index) {
    ASSERT_FLOAT_EQ(controller.Frame(settings, 6.0f, 0.3f), 1.0f);
  }
  settings.ceiling = 0.67f; // the player picked a smaller render resolution
  EXPECT_FLOAT_EQ(controller.Frame(settings, 6.0f, 0.3f), 0.67f);
}

TEST(
  GalDynamicResolution,
  AFrameTheDisplayPacesCostsAlmostNoSharpness
)
{
  // A 60 Hz display holds every frame at 16.7 ms and the frame thread waits on the card's fence for it, as it does
  // for a slow card; the card itself needs 7.5 ms. A smaller share shortens nothing, so it is taken back.
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.targetFps = 90.0f;
  const Machine machine{1.0f, 6.5f, 5.5f, 0.0f, 16.7f};
  float share = 1.0f;
  int smaller = 0;
  for (int index = 0; index < 6000; ++index) {
    const Frame frame = FrameAt(machine, share);
    share = controller.Frame(settings, frame.ms, frame.waitMs);
    smaller += share < 1.0f ? 1 : 0;
    ASSERT_GE(share, 0.79f) << "a second smaller share on top of one that gained nothing";
  }
  EXPECT_FLOAT_EQ(share, 1.0f);
  EXPECT_LT(smaller, 6000 / 50) << "more than one frame in fifty drawn smaller for nothing";
}

TEST(
  GalDynamicResolution,
  AnotherProgramsBurstsDoNotFakeAGain
)
{
  // The same display-paced frames, and every seventh one 12 ms longer because another program used the card. A
  // burst just before a smaller share must not make that share look like a gain.
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.targetFps = 90.0f;
  const Machine machine{1.0f, 6.5f, 5.5f, 0.0f, 16.7f};
  float share = 1.0f;
  int smaller = 0;
  for (int index = 0; index < 6000; ++index) {
    Frame frame = FrameAt(machine, share);
    if (index % 7 == 3) {
      frame.ms += 12.0f;
      frame.waitMs += 12.0f;
    }
    share = controller.Frame(settings, frame.ms, frame.waitMs);
    smaller += share < 1.0f ? 1 : 0;
    ASSERT_GE(share, 0.79f) << "a second smaller share on top of one that gained nothing, frame " << index;
  }
  EXPECT_LT(smaller, 6000 / 20) << "more than one frame in twenty drawn smaller for nothing";
}

TEST(
  GalDynamicResolution,
  AStallAndItsCatchUpFramesDoNotHideAGain
)
{
  // A heavy view, and every ninth frame the frame thread stalls for 25 ms and then catches up with two short frames
  // (the card had drained its queue). Those short frames are not the pace before a smaller share: it still gains.
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.targetFps = 90.0f;
  const Machine machine;
  float share = 1.0f;
  float highest = 0.0f;
  double sum = 0.0;
  for (int index = 0; index < 4000; ++index) {
    Frame frame = FrameAt(machine, share);
    const int phase = index % 9;
    if (phase == 6) {
      frame.ms += 25.0f;
    } else if (phase > 6) {
      frame = Frame{machine.cpuMs, 0.2f};
    }
    share = controller.Frame(settings, frame.ms, frame.waitMs);
    if (index >= 2000) {
      highest = std::max(highest, share);
      sum += share;
    }
  }
  EXPECT_LE(highest, 0.75f) << "a smaller share that gained was taken back";
  EXPECT_LE(sum / 2000.0, 0.64);
}

TEST(
  GalDynamicResolution,
  ABusyMachinesSpreadDoesNotMoveTheShare
)
{
  // A heavy view on a busy machine: every frame a few percent off, and one in nine longer by another program's
  // work on the card. The share stays where the frame rate holds.
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.targetFps = 90.0f;
  const Machine machine;
  std::uint32_t seed = 12345U;
  const auto random = [&seed]() {
    seed = seed * 1664525U + 1013904223U;
    return static_cast<float>(seed >> 8U) / 16777216.0f;
  };
  float share = 1.0f;
  float highest = 0.0f;
  double sum = 0.0;
  for (int index = 0; index < 8000; ++index) {
    Frame frame = FrameAt(machine, share);
    const float spread = 1.0f + (random() - 0.5f) * 0.08f;
    frame.ms *= spread;
    frame.waitMs *= spread;
    if (random() < 1.0f / 9.0f) {
      const float extra = 8.0f + 6.0f * random();
      frame.ms += extra;
      frame.waitMs += extra;
    }
    share = controller.Frame(settings, frame.ms, frame.waitMs);
    if (index >= 4000) {
      highest = std::max(highest, share);
      sum += share;
    }
  }
  EXPECT_LE(highest, 0.75f);
  EXPECT_LE(sum / 4000.0, 0.62);
  EXPECT_GE(sum / 4000.0, 0.5);
}

/**
 * Frames as a computer in use makes them: the card's time a few percent off, a display that shows a frame a little
 * early or late, and once a second or so a stall with a few short frames after it.
 */
struct UnevenCase
{
  const char* name;
  Machine machine;
  float fps;
  float ceiling;
  float spread;    // of the card's time, to either side
  float presentMs; // a frame's place around the display's refresh, to either side
  bool stalls;
  float least; // the share on average
  float most;
  int lateInHundred; // frames whose work is over the frame rate by 5 %, at most
  float beat = 0.0f; // of the card's time: so much longer, and every last frame of a turn shorter for all of them
  int turn = 3;
};

class GalDynamicResolutionUneven : public testing::TestWithParam<UnevenCase>
{};

TEST_P(
  GalDynamicResolutionUneven,
  HoldsTheRateAndTheSharpness
)
{
  const UnevenCase& test = GetParam();
  double sum = 0.0;
  int late = 0;
  int frames = 0;
  for (std::uint32_t run = 1U; run <= 20U; ++run) {
    DynamicResolution controller;
    DynamicResolution::Settings settings;
    settings.targetFps = test.fps;
    settings.ceiling = test.ceiling;
    std::uint32_t seed = run * 2654435761U;
    const auto either = [&seed] {
      seed = seed * 1664525U + 1013904223U;
      return static_cast<float>(seed >> 8U) / 8388608.0f - 1.0f;
    };
    float share = test.ceiling;
    float place = 0.0f;
    for (int index = 0; index < 8000; ++index) {
      Machine now = test.machine;
      const bool shortOne = index % test.turn == test.turn - 1;
      const float beat = shortOne ? -test.beat * static_cast<float>(test.turn - 1) : test.beat;
      const float uneven = (1.0f + beat) * (1.0f + test.spread * either());
      now.fixedMs *= uneven;
      now.pixelMs *= uneven;
      const float next = test.presentMs * either();
      now.displayMs += now.displayMs > 0.0f ? next - place : 0.0f;
      place = next;
      Frame frame = FrameAt(now, share);
      if (test.stalls && index % 70 == 69) {
        frame.ms += 95.0f;
        frame.waitMs += 30.0f;
      } else if (test.stalls && index % 70 < 3) {
        frame = Frame{now.cpuMs, 0.2f};
      }
      share = controller.Frame(settings, frame.ms, frame.waitMs);
      if (index >= 1000) {
        const float card = test.machine.fixedMs + test.machine.pixelMs * share * share;
        late += card > std::max(1000.0f / test.fps, test.machine.displayMs) * 1.05f ? 1 : 0;
        sum += share;
        ++frames;
      }
    }
  }
  EXPECT_GE(sum / frames, test.least);
  EXPECT_LE(sum / frames, test.most);
  EXPECT_LE(100.0 * late / frames, test.lateInHundred);
}

INSTANTIATE_TEST_SUITE_P(
  Cases,
  GalDynamicResolutionUneven,
  testing::Values(
    // Measured with 144 to hold: 7.0 ms at 1.28, 10.3 ms at 2. There is room for 1.26.
    UnevenCase{"TwiceTheView", {4.745f, 1.389f, 5.4f, 0.0f}, 144.0f, 2.0f, 0.04f, 0.0f, true, 1.15f, 1.3f, 2},
    UnevenCase{"TwiceTheViewRough", {4.745f, 1.389f, 5.4f, 0.0f}, 144.0f, 2.0f, 0.1f, 0.0f, true, 1.1f, 1.3f, 5},
    // Most of the work does not follow the pixels, so little shows in the frame time. Room for 0.76.
    UnevenCase{"LittleFollowsThePixels", {12.0f, 8.0f, 5.0f, 0.0f}, 60.0f, 1.0f, 0.1f, 0.0f, true, 0.7f, 0.83f, 25},
    // A card with time to spare behind a display that shows just as many frames as asked for: nothing to gain.
    UnevenCase{"LightBehind60Hz", {3.0f, 5.0f, 5.0f, 0.0f, 16.67f}, 60.0f, 1.0f, 0.02f, 2.0f, false, 0.97f, 1.0f, 0},
    UnevenCase{"LightBehind144Hz", {1.0f, 0.7f, 3.0f, 0.0f, 6.94f}, 144.0f, 2.0f, 0.02f, 1.0f, false, 1.93f, 2.0f, 0},
    UnevenCase{"Tablet", {5.0f, 12.0f, 5.0f, 0.0f, 16.67f}, 60.0f, 0.62f, 0.02f, 2.0f, false, 0.6f, 0.62f, 0},
    // Work that is not done in every frame: two long ones and a short one, so three late ones never come in a row.
    // Measured on a GTX 1060 with 120 to hold: 8.2 ms at 0.57, 9.8 ms at 0.87. There is room for 0.6.
    UnevenCase{
      "EveryThirdFrameShort",
      {7.03f, 3.59f, 5.3f, 0.0f},
      120.0f,
      2.0f,
      0.03f,
      0.0f,
      false,
      0.5f,
      0.66f,
      8,
      0.1f
    },
    UnevenCase{
      "EverySecondFrameShort",
      {7.03f, 3.59f, 5.3f, 0.0f},
      120.0f,
      2.0f,
      0.03f,
      0.0f,
      false,
      0.5f,
      0.68f,
      8,
      0.12f,
      2
    },
    // The same beat with time to spare behind a display, or at the frame rate asked for: nothing to gain.
    UnevenCase{
      "BeatBehind60Hz",
      {3.0f, 5.0f, 5.0f, 0.0f, 16.67f},
      60.0f,
      1.0f,
      0.02f,
      1.0f,
      false,
      0.97f,
      1.0f,
      0,
      0.1f
    }
  ),
  [](const testing::TestParamInfo<UnevenCase>& test) {
    return test.param.name;
  }
);

TEST(
  GalDynamicResolution,
  ACardBehindADisplayKeepsTheShareThatStillGains
)
{
  // A heavy view behind a 60 Hz display, and 90 asked for: down to where the card fits the display's 16.7 ms a
  // smaller share gains, below it nothing. The share stays near that point: not at the floor, not back at the top.
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.targetFps = 90.0f;
  const Machine machine{3.0f, 24.0f, 5.0f, 0.0f, 16.7f};
  float share = 1.0f;
  float lowest = 1.0f;
  float highest = 0.0f;
  double sum = 0.0;
  for (int index = 0; index < 8000; ++index) {
    const Frame frame = FrameAt(machine, share);
    share = controller.Frame(settings, frame.ms, frame.waitMs);
    if (index >= 4000) {
      lowest = std::min(lowest, share);
      highest = std::max(highest, share);
      sum += share;
    }
  }
  EXPECT_GE(lowest, 0.55f);
  EXPECT_LE(highest, 0.95f);
  EXPECT_NEAR(sum / 4000.0, 0.76, 0.08); // the card fits 16.7 ms at 0.755
}

TEST(
  GalDynamicResolution,
  SmallStepsThatGainNothingAreTakenBack
)
{
  // The display paces the frame a little over the frame rate asked for (62 on a 60 Hz display), so a step down is
  // small. It gains nothing and is taken back.
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.targetFps = 62.0f;
  const Machine machine{1.0f, 6.5f, 5.5f, 0.0f, 16.7f};
  float share = 1.0f;
  double sum = 0.0;
  for (int index = 0; index < 8000; ++index) {
    const Frame frame = FrameAt(machine, share);
    share = controller.Frame(settings, frame.ms, frame.waitMs);
    ASSERT_GE(share, 0.9f) << "frame " << index;
    sum += index >= 4000 ? share : 0.0f;
  }
  EXPECT_GE(sum / 4000.0, 0.97);
}

TEST(
  GalDynamicResolution,
  ASlowCardBehindADisplaySettlesAllTheSame
)
{
  // Full size takes 27 ms and the display shows 60 frames a second: here the smaller share does shorten the frame.
  DynamicResolution controller;
  const Outcome outcome = PlayFrames(controller, Machine{3.0f, 24.0f, 5.0f, 0.0f, 16.7f}, 60.0f, 6000);
  EXPECT_LT(outcome.share, 0.8f);
  EXPECT_GT(outcome.share, 0.7f);
  EXPECT_LT(outcome.frameMs, 1000.0f / 60.0f * 1.02f);
}

TEST(
  GalDynamicResolution,
  AFrameManyTargetsLongStillReachesTheFloor
)
{
  // 69 ms at full size against an 11 ms target: each smaller share gains, though every frame is over three targets.
  DynamicResolution controller;
  const Outcome outcome = PlayFrames(controller, Machine{9.0f, 60.0f, 5.0f, 0.0f}, 90.0f, 300);
  EXPECT_FLOAT_EQ(outcome.share, 0.5f);
}

/**
 * The frame rate Adaptive holds is the player's, and never above the frame rate limit: more frames would be waited for.
 */
TEST(
  GalDynamicResolution,
  TheTargetIsNeverAboveTheLimit
)
{
  using scfa::gal::DynamicResolutionTargetFps;
  EXPECT_FLOAT_EQ(DynamicResolutionTargetFps(60.0f, 0.0f), 60.0f); // no limit
  EXPECT_FLOAT_EQ(DynamicResolutionTargetFps(60.0f, 144.0f), 60.0f);
  EXPECT_FLOAT_EQ(DynamicResolutionTargetFps(60.0f, 30.0f), 30.0f); // a phone that saves its battery
  EXPECT_FLOAT_EQ(DynamicResolutionTargetFps(0.0f, 60.0f), 0.0f);   // off
}

/**
 * A tablet: 1.5 of its 3.9 million pixels, a frame limit of 60 and a card a little too slow for that.
 */
TEST(
  GalDynamicResolution,
  ATabletsAutomaticGivesAFewPixelsForTheLimit
)
{
  Machine tablet;
  tablet.fixedMs = 8.0f;
  tablet.pixelMs = 24.2f; // 17.3 ms at 62 %
  tablet.cpuMs = 9.0f;
  tablet.limitMs = 1000.0f / 60.0f;
  DynamicResolution controller;
  const Outcome outcome = PlayFrames(controller, tablet, 60.0f, 7200, 0.62f, 0.62f);
  EXPECT_GE(outcome.lowest, 0.5f);
  EXPECT_GT(outcome.share, 0.55f);
  EXPECT_LT(outcome.share, 0.61f);
  EXPECT_LT(outcome.lateFrames, 3600 / 20); // the tries at a larger share, one in about eight seconds
}

TEST(
  GalDynamicResolution,
  AFloorAboveTheCeilingGivesWay
)
{
  // The player's render resolution is 60 % and the floor says 75 %: the share is the player's.
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.targetFps = 90.0f;
  settings.floor = 0.75f;
  settings.ceiling = 0.6f;
  for (int index = 0; index < 200; ++index) {
    ASSERT_FLOAT_EQ(controller.Frame(settings, 30.0f, 25.0f), 0.6f);
  }
}

TEST(
  GalDynamicResolution,
  ALargerFloorIsKept
)
{
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.targetFps = 90.0f;
  settings.floor = 0.75f;
  float share = 1.0f;
  for (int index = 0; index < 1000; ++index) {
    const Frame frame = FrameAt(Machine{}, share);
    share = controller.Frame(settings, frame.ms, frame.waitMs);
    ASSERT_GE(share, 0.75f);
  }
  EXPECT_FLOAT_EQ(share, 0.75f);
}

/**
 * Issue #1193: a frame has one decision, and each of two displays applies it to what it may have.
 */
TEST(
  GalDynamicResolution,
  AnotherDisplayGoesAsFarBelowItsOwnCeiling
)
{
  using scfa::gal::DynamicResolutionShareFor;
  // A 4K picture may have half of its size, one of 1080p all of it: at rest each has what it may have.
  EXPECT_FLOAT_EQ(DynamicResolutionShareFor(0.5f, 0.5f, 1.0f, 0.5f), 1.0f);
  EXPECT_FLOAT_EQ(DynamicResolutionShareFor(1.0f, 1.0f, 0.67f, 0.5f), 0.67f);
  // The first one gives up a fifth, and so does the other.
  EXPECT_FLOAT_EQ(DynamicResolutionShareFor(0.8f, 1.0f, 0.75f, 0.5f), 0.6f);
  EXPECT_FLOAT_EQ(DynamicResolutionShareFor(0.8f, 1.0f, 1.0f, 0.5f), 0.8f);
  // Neither goes below the smallest share, but for a ceiling that is lower.
  EXPECT_FLOAT_EQ(DynamicResolutionShareFor(0.5f, 1.0f, 0.75f, 0.5f), 0.5f);
  EXPECT_FLOAT_EQ(DynamicResolutionShareFor(0.5f, 1.0f, 0.4f, 0.5f), 0.4f);
}

/**
 * Issue #1113: a large display has pixels to give away, a small one does not.
 */
TEST(
  GalDynamicResolution,
  TheSmallestShareGoesByTheWindow
)
{
  using scfa::gal::DynamicResolutionFloorFor;
  EXPECT_FLOAT_EQ(DynamicResolutionFloorFor(0.0f, 1280.0f, 720.0f), 0.5f);
  EXPECT_FLOAT_EQ(DynamicResolutionFloorFor(0.0f, 1920.0f, 1080.0f), 0.5f);
  EXPECT_FLOAT_EQ(DynamicResolutionFloorFor(0.0f, 2560.0f, 1440.0f), 0.375f);
  EXPECT_FLOAT_EQ(DynamicResolutionFloorFor(0.0f, 1440.0f, 2560.0f), 0.375f);
  EXPECT_FLOAT_EQ(DynamicResolutionFloorFor(0.0f, 3840.0f, 2160.0f), 1.0f / 3.0f);
  EXPECT_FLOAT_EQ(DynamicResolutionFloorFor(0.0f, 7680.0f, 4320.0f), 1.0f / 3.0f);
  EXPECT_FLOAT_EQ(DynamicResolutionFloorFor(0.0f, 0.0f, 0.0f), 0.5f); // a window that isn't there yet
  // The player's own stands on every window.
  EXPECT_FLOAT_EQ(DynamicResolutionFloorFor(0.33f, 1920.0f, 1080.0f), 1.0f / 3.0f);
  EXPECT_FLOAT_EQ(DynamicResolutionFloorFor(0.5f, 3840.0f, 2160.0f), 0.5f);
  EXPECT_FLOAT_EQ(DynamicResolutionFloorFor(3.0f, 3840.0f, 2160.0f), 1.0f);
  EXPECT_FLOAT_EQ(DynamicResolutionFloorFor(0.1f, 1920.0f, 1080.0f), 0.5f);
  EXPECT_FLOAT_EQ(DynamicResolutionFloorFor(std::nanf(""), 1920.0f, 1080.0f), 0.5f);
}

/**
 * A card for which half of a 4K display's sides is still too much gets there with a third.
 */
TEST(
  GalDynamicResolution,
  ALowerFloorHoldsWhatHalfDoesNot
)
{
  const Machine machine{3.0f, 70.0f, 5.0f};
  const auto framesAt = [&machine](const float floor) {
    DynamicResolution controller;
    DynamicResolution::Settings settings;
    settings.targetFps = 60.0f;
    settings.floor = floor;
    float share = 1.0f;
    for (int index = 0; index < 1200; ++index) {
      const Frame frame = FrameAt(machine, share);
      share = controller.Frame(settings, frame.ms, frame.waitMs);
    }
    return FrameAt(machine, share).ms;
  };
  EXPECT_GT(framesAt(0.5f), 20.0f);
  EXPECT_LT(framesAt(scfa::gal::DynamicResolutionFloorFor(0.0f, 3840.0f, 2160.0f)), 1000.0f / 60.0f * 1.02f);
}

namespace
{
  struct Start
  {
    int lateFrames = 0; // in its first five seconds
    float next = -1.0f; // the share it leaves for the next game
    float share = 0.0f; // after 20 seconds
  };

  /**
   * The first 20 seconds of a game that starts at `given`, 0: at the ceiling. The armies grow after 16 of them.
   */
  Start PlayStart(
    const Machine& machine,
    const float given,
    const float grownPixelMs
  )
  {
    Start start;
    scfa::gal::AdaptiveResolution adaptive;
    adaptive.StartAt(given);
    scfa::gal::StartShare learns;
    learns.Begin(given);
    scfa::gal::AdaptiveResolution::Settings settings;
    settings.targetFps = 60.0f;
    settings.floor = 1.0f / 3.0f;
    start.share = given > 0.0f ? given : 1.0f;
    float ms = 0.0f;
    while (ms < 20000.0f) {
      Machine now = machine;
      now.pixelMs = ms < 16000.0f ? machine.pixelMs : grownPixelMs;
      const Frame frame = FrameAt(now, start.share);
      ms += frame.ms;
      start.lateFrames += ms < 5000.0f && frame.ms > 1000.0f / 60.0f * 1.05f ? 1 : 0;
      start.share = adaptive.Frame(settings, frame.ms, frame.waitMs);
      if (const std::optional<float> next = learns.Frame(start.share, frame.ms)) {
        EXPECT_FLOAT_EQ(start.next, -1.0f); // once a game
        start.next = *next;
      }
    }
    return start;
  }
} // namespace

// The last game's start on a slow card: the next one begins where that came to rest, not with a run of late frames.
TEST(
  GalDynamicResolution,
  AGameStartsAtTheShareOfTheLastOne
)
{
  const Machine slow{3.0f, 40.0f, 5.0f};
  const Start first = PlayStart(slow, 0.0f, 80.0f);
  EXPECT_GT(first.lateFrames, 15);
  EXPECT_NEAR(first.next, 0.585f, 0.03f); // 13.7 ms are left for the pixels
  const Start second = PlayStart(slow, first.next, 80.0f);
  EXPECT_LT(second.lateFrames, 10);
  EXPECT_NEAR(second.next, first.next, 0.03f);
}

/**
 * A start that was learned beside another program, or with heavier effects: the card has room, whatever paces its
 * frames, so the share is up again within the first game and the next one starts at the full size.
 */
TEST(
  GalDynamicResolution,
  AStartThatWasTooSmallIsForgotten
)
{
  const Machine free{3.0f, 10.0f, 5.0f};
  const Machine limited{3.0f, 10.0f, 5.0f, 1000.0f / 60.0f};
  const Machine display{3.0f, 10.0f, 5.0f, 0.0f, 1000.0f / 60.0f};
  for (const Machine& machine : {free, limited, display}) {
    const Start start = PlayStart(machine, 1.0f / 3.0f, machine.pixelMs);
    EXPECT_FLOAT_EQ(start.next, 0.0f) << machine.limitMs << " " << machine.displayMs;
    EXPECT_GT(start.share, 0.95f) << machine.limitMs << " " << machine.displayMs;
    EXPECT_FLOAT_EQ(PlayStart(machine, start.next, machine.pixelMs).next, 1.0f);
  }
}

TEST(
  GalDynamicResolution,
  AStartIsLearnedOnlyFromAStart
)
{
  using scfa::gal::StartShare;
  StartShare none;
  EXPECT_FALSE(none.Frame(0.6f, 20000.0f).has_value());
  StartShare stopped;
  stopped.Begin(0.0f);
  stopped.Stop();
  for (int index = 0; index < 1000; ++index) {
    ASSERT_FALSE(stopped.Frame(0.6f, 20.0f).has_value());
  }
  // A frame that took 20 seconds is not 20 seconds of the start.
  StartShare stalled;
  stalled.Begin(0.0f);
  EXPECT_FALSE(stalled.Frame(0.6f, 20000.0f).has_value());

  // A share from another day keeps to today's limits, and it does not outlive a reset.
  DynamicResolution controller;
  DynamicResolution::Settings settings;
  settings.targetFps = 60.0f;
  controller.StartAt(0.4f);
  EXPECT_FLOAT_EQ(controller.Frame(settings, 15.5f, 0.0f), 0.5f);
  controller.Reset();
  EXPECT_FLOAT_EQ(controller.Frame(settings, 15.5f, 0.0f), 1.0f);
}

TEST(
  GalDynamicResolution,
  ResetStartsAtTheCeilingAgain
)
{
  DynamicResolution controller;
  const Outcome heavy = PlayFrames(controller, Machine{}, 90.0f, 1000);
  ASSERT_LT(heavy.share, 0.7f);
  controller.Reset();
  DynamicResolution::Settings settings;
  settings.targetFps = 90.0f;
  EXPECT_FLOAT_EQ(controller.Frame(settings, 9.0f, 0.3f), 1.0f);
}

namespace
{
  using scfa::gal::LargerWorld;

  struct LargerOutcome
  {
    float share = 0.0f;
    bool worthIt = true;
    int givenUp = 0;         // times
    float triedMs = -1.0f;   // until the first try after it was given up
    float largerPart = 0.0f; // of the frames, those drawn into the larger targets
    float latePart = 0.0f;
  };

  /**
   * `seconds` of frames on a card that needs `targetsMs` more for each frame while the targets are the larger ones, as
   * the 3D resolution of 200 % is drawn (REN_DynamicRenderScale).
   */
  LargerOutcome PlayLarger(
    DynamicResolution& controller,
    LargerWorld& larger,
    const Machine& machine,
    const float targetsMs,
    const float fps,
    const float seconds,
    const float ceiling = 2.0f
  )
  {
    LargerOutcome outcome;
    float share = controller.Share();
    int frames = 0;
    int large = 0;
    int late = 0;
    for (float ms = 0.0f; ms < seconds * 1000.0f; ++frames) {
      const bool wasWorthIt = larger.WorthIt();
      Machine card = machine;
      card.fixedMs += wasWorthIt ? targetsMs : 0.0f;
      const Frame frame = FrameAt(card, share);
      DynamicResolution::Settings settings;
      settings.targetFps = fps;
      settings.ceiling = wasWorthIt ? ceiling : 1.0f;
      share = controller.Frame(settings, frame.ms, frame.waitMs);
      larger.Frame(share, settings.ceiling, controller.CardPace(), frame.ms);
      ms += frame.ms;
      large += wasWorthIt ? 1 : 0;
      late += frame.ms > 1000.0f / fps * DynamicResolution::kSteadyLate ? 1 : 0;
      outcome.givenUp += wasWorthIt && !larger.WorthIt() ? 1 : 0;
      if (outcome.triedMs < 0.0f && !wasWorthIt && larger.WorthIt()) {
        outcome.triedMs = ms;
      }
    }
    outcome.share = share;
    outcome.worthIt = larger.WorthIt();
    outcome.largerPart = static_cast<float>(large) / static_cast<float>(frames);
    outcome.latePart = static_cast<float>(late) / static_cast<float>(frames);
    return outcome;
  }
} // namespace

// Issue #1113: with 200 % chosen, a card that holds the rate only below 100 % is spared the larger targets.
TEST(
  GalLargerWorld,
  ACardThatIsTooSlowForItLetsItGo
)
{
  // 1.5 ms and 10 ms a view of pixels for 120 frames a second: room for 83 % of the view, or 74 % beside the 1.3 ms
  // that the larger targets take.
  const Machine machine{1.5f, 10.0f, 3.0f, 0.0f};
  DynamicResolution controller;
  LargerWorld larger;
  const LargerOutcome first = PlayLarger(controller, larger, machine, 1.3f, 120.0f, 10.0f);
  EXPECT_FALSE(first.worthIt);
  EXPECT_EQ(first.givenUp, 1);
  EXPECT_GT(first.share, 0.77f);
  const LargerOutcome later = PlayLarger(controller, larger, machine, 1.3f, 120.0f, 600.0f);
  EXPECT_EQ(later.givenUp, 0) << "tried again while the card can't even draw the whole view in time";
  EXPECT_FLOAT_EQ(later.largerPart, 0.0f);
  EXPECT_LT(later.latePart, 0.05f);
}

TEST(
  GalLargerWorld,
  ACardWithTimeToSpareKeepsIt
)
{
  DynamicResolution controller;
  LargerWorld larger;
  const LargerOutcome fast = PlayLarger(controller, larger, Machine{1.0f, 1.0f, 3.0f, 0.0f}, 1.3f, 120.0f, 120.0f);
  EXPECT_EQ(fast.givenUp, 0);
  EXPECT_FLOAT_EQ(fast.share, 2.0f);
  // Room for about 130 % of the view: larger than it, so worth it.
  DynamicResolution between;
  LargerWorld some;
  const LargerOutcome part = PlayLarger(between, some, Machine{1.0f, 3.5f, 3.0f, 0.0f}, 1.3f, 120.0f, 120.0f);
  EXPECT_EQ(part.givenUp, 0);
  EXPECT_GT(part.share, 1.1f);
}

/**
 * The graphics memory can allow no more than 104 % of a 4K window: that little is what the player gets.
 */
TEST(
  GalLargerWorld,
  ACeilingJustAboveTheViewCounts
)
{
  for (const float ceiling : {1.02f, 1.04f, 1.05f, 1.06f, 1.1f}) {
    DynamicResolution controller;
    LargerWorld larger;
    const LargerOutcome fast =
      PlayLarger(controller, larger, Machine{1.0f, 1.0f, 3.0f, 0.0f}, 1.3f, 60.0f, 600.0f, ceiling);
    EXPECT_EQ(fast.givenUp, 0) << ceiling;
    EXPECT_FLOAT_EQ(fast.share, ceiling);
  }
}

TEST(
  GalLargerWorld,
  ItComesBackWhenTheLoadIsGone
)
{
  DynamicResolution controller;
  LargerWorld larger;
  const LargerOutcome heavy = PlayLarger(controller, larger, Machine{1.5f, 20.0f, 3.0f, 0.0f}, 1.3f, 120.0f, 20.0f);
  ASSERT_FALSE(heavy.worthIt);
  // As without a frame rate limit, and with one at the rate to hold, where the card's spare time shows as no wait.
  for (const float limitMs : {0.0f, 1000.0f / 120.0f}) {
    DynamicResolution again = controller;
    LargerWorld eased = larger;
    const LargerOutcome light = PlayLarger(again, eased, Machine{1.0f, 1.0f, 3.0f, limitMs}, 1.3f, 120.0f, 25.0f);
    EXPECT_TRUE(light.worthIt) << limitMs;
    EXPECT_GT(light.share, 1.9f) << limitMs;
    EXPECT_LT(light.triedMs, 16000.0f) << limitMs; // the size comes back to 100 % first
  }
  // A display at the rate to hold hides the spare time: it takes longer there, but it comes back too.
  for (const float fps : {60.0f, 90.0f, 144.0f}) {
    DynamicResolution paced;
    LargerWorld display;
    ASSERT_FALSE(PlayLarger(paced, display, Machine{1.5f, 40.0f, 3.0f, 0.0f}, 1.3f, fps, 20.0f).worthIt) << fps;
    const LargerOutcome light =
      PlayLarger(paced, display, Machine{1.0f, 0.5f, 3.0f, 0.0f, 1000.0f / fps}, 0.5f, fps, 120.0f);
    EXPECT_TRUE(light.worthIt) << fps;
    EXPECT_LT(light.triedMs, 100000.0f) << fps;
    EXPECT_GT(light.share, 1.5f) << fps;
  }
}

TEST(
  GalLargerWorld,
  TriesThatFailBecomeRare
)
{
  // The whole view fits, a larger one doesn't beside the time its targets take.
  for (const float displayMs : {0.0f, 1000.0f / 120.0f}) {
    DynamicResolution controller;
    LargerWorld larger;
    const Machine machine{1.0f, 6.2f, 3.0f, 1000.0f / 120.0f, displayMs};
    const LargerOutcome outcome = PlayLarger(controller, larger, machine, 1.3f, 120.0f, 1800.0f);
    EXPECT_LT(outcome.givenUp, 12) << displayMs;
    EXPECT_LT(outcome.largerPart, 0.05f) << displayMs;
    EXPECT_LT(outcome.latePart, 0.03f) << displayMs;
  }
}

TEST(
  GalLargerWorld,
  AStallIsNoReason
)
{
  LargerWorld larger;
  for (int index = 0; index < 40; ++index) {
    larger.Frame(1.0f, 2.0f, DynamicResolution::Card::Late, 2000.0f); // a map that loads
  }
  EXPECT_TRUE(larger.WorthIt());
  for (int index = 0; index < 20; ++index) {
    larger.Frame(1.0f, 2.0f, DynamicResolution::Card::Late, 2000.0f);
  }
  EXPECT_FALSE(larger.WorthIt());
  larger.Reset();
  EXPECT_TRUE(larger.WorthIt());
}

namespace
{
  using scfa::gal::AdaptiveResolution;

  struct AdaptiveOutcome
  {
    float share = 0.0f;
    float lowest = 9.0f;
    float highest = 0.0f;
    float frameMs = 0.0f;      // of the last frame
    float smallSeconds = 0.0f; // until the share was below the view's size for the first time
    float lateMs = 0.0f;       // over the time of the target, in all
  };

  /**
   * `seconds` of frames as the renderer plays them: the ceiling is above the view's size only while Larger().
   */
  AdaptiveOutcome PlayAdaptive(
    AdaptiveResolution& adaptive,
    Machine machine,
    const float targetFps,
    const float limitFps,
    const float highest,
    const float seconds
  )
  {
    constexpr float kTargetsMs = 1.0f; // what the larger targets take whatever is drawn into them
    machine.limitMs = limitFps > 0.0f ? 1000.0f / limitFps : 0.0f;
    AdaptiveOutcome outcome;
    outcome.smallSeconds = seconds;
    float share = adaptive.Share();
    float nextHitch = 1000.0f;
    for (float ms = 0.0f; ms < seconds * 1000.0f;) {
      const bool larger = adaptive.Larger() && highest > 1.0f;
      Machine card = machine;
      card.fixedMs += larger ? kTargetsMs : 0.0f;
      if (machine.hitchMs > 0.0f && ms >= nextHitch) {
        card.cpuMs = machine.hitchMs;
        nextHitch += 1000.0f;
      }
      const Frame frame = FrameAt(card, share);
      AdaptiveResolution::Settings settings;
      settings.targetFps = targetFps;
      settings.limitFps = limitFps;
      settings.highest = highest;
      settings.ceiling = larger ? highest : 1.0f;
      share = adaptive.Frame(settings, frame.ms, frame.waitMs);
      ms += frame.ms;
      outcome.lowest = std::min(outcome.lowest, share);
      outcome.highest = std::max(outcome.highest, share);
      outcome.frameMs = frame.ms;
      outcome.lateMs += std::max(0.0f, frame.ms - 1000.0f / targetFps);
      if (share < 1.0f && outcome.smallSeconds == seconds) {
        outcome.smallSeconds = ms / 1000.0f;
      }
    }
    outcome.share = share;
    return outcome;
  }
} // namespace

// docs/graphics/RESOLUTION_AND_SIZE.md, "Adaptive", 1: a target that is missed costs resolution first.
TEST(
  GalAdaptiveResolution,
  AMissedTargetLowersTheResolution
)
{
  // 27 ms at full size: 60 frames a second leave 16.7 ms, room for a share of about 0.74.
  AdaptiveResolution adaptive;
  const AdaptiveOutcome outcome = PlayAdaptive(adaptive, Machine{}, 60.0f, 144.0f, 2.0f, 60.0f);
  EXPECT_GT(outcome.share, 0.68f);
  EXPECT_LT(outcome.share, 0.78f);
  EXPECT_FLOAT_EQ(outcome.highest, 1.0f);
  EXPECT_LT(outcome.smallSeconds, 1.0f);
  EXPECT_FALSE(adaptive.Larger());
}

/**
 * 3, first half: at full size, spare time is more frames, not more pixels.
 */
TEST(
  GalAdaptiveResolution,
  SpareTimeIsMoreFramesUpToTheLimit
)
{
  // 11 ms a frame: 90 frames a second, more than the 60 to hold and fewer than the display's 144.
  AdaptiveResolution adaptive;
  const AdaptiveOutcome outcome = PlayAdaptive(adaptive, Machine{1.0f, 10.0f, 3.0f}, 60.0f, 144.0f, 2.0f, 120.0f);
  EXPECT_FLOAT_EQ(outcome.lowest, 1.0f);
  EXPECT_FLOAT_EQ(outcome.highest, 1.0f);
  EXPECT_NEAR(outcome.frameMs, 11.0f, 0.01f);
}

/**
 * 3, second half: a card that holds the limit too draws the world larger, up to the player's highest.
 */
TEST(
  GalAdaptiveResolution,
  TimeBeyondTheLimitIsMorePixels
)
{
  AdaptiveResolution fast;
  const AdaptiveOutcome all = PlayAdaptive(fast, Machine{1.0f, 1.0f, 3.0f}, 60.0f, 144.0f, 2.0f, 60.0f);
  EXPECT_FLOAT_EQ(all.share, 2.0f);
  EXPECT_NEAR(all.frameMs, 1000.0f / 144.0f, 0.1f) << "the limit is held";
  AdaptiveResolution fast125;
  EXPECT_FLOAT_EQ(PlayAdaptive(fast125, Machine{1.0f, 1.0f, 3.0f}, 60.0f, 144.0f, 1.25f, 60.0f).share, 1.25f);
  // 6.9 ms a frame at the limit, 1 ms of it for the larger targets: room for about 130 %.
  AdaptiveResolution some;
  const AdaptiveOutcome part = PlayAdaptive(some, Machine{1.0f, 3.0f, 3.0f}, 60.0f, 144.0f, 2.0f, 120.0f);
  EXPECT_GT(part.share, 1.1f);
  EXPECT_LT(part.share, 1.45f);
  EXPECT_LT(part.frameMs, 1000.0f / 144.0f * 1.05f);
}

TEST(
  GalAdaptiveResolution,
  WithoutALimitOrPermissionItStaysAtTheView
)
{
  AdaptiveResolution unlimited;
  EXPECT_FLOAT_EQ(PlayAdaptive(unlimited, Machine{1.0f, 1.0f, 3.0f}, 60.0f, 0.0f, 2.0f, 60.0f).highest, 1.0f);
  AdaptiveResolution hundred;
  EXPECT_FLOAT_EQ(PlayAdaptive(hundred, Machine{1.0f, 1.0f, 3.0f}, 60.0f, 60.0f, 1.0f, 60.0f).highest, 1.0f);
}

/**
 * A battle begins while the world is drawn at 200 %: the target is what counts from the first late frames on.
 */
TEST(
  GalAdaptiveResolution,
  ASuddenLoadGoesBelowTheViewAtOnce
)
{
  AdaptiveResolution adaptive;
  ASSERT_FLOAT_EQ(PlayAdaptive(adaptive, Machine{1.0f, 1.0f, 3.0f}, 60.0f, 60.0f, 2.0f, 30.0f).share, 2.0f);
  const AdaptiveOutcome battle = PlayAdaptive(adaptive, Machine{3.0f, 20.0f, 5.0f}, 60.0f, 60.0f, 2.0f, 30.0f);
  EXPECT_LT(battle.smallSeconds, 1.5f);
  EXPECT_LT(battle.share, 0.85f);
  EXPECT_LT(battle.frameMs, 1000.0f / 60.0f * 1.05f);
  EXPECT_FALSE(adaptive.Larger());
}

/**
 * A game has a long frame now and then, when a simulation step or a loaded picture takes its time. The limit is held
 * all the same, and the larger world neither waits for a minute without one nor goes at each.
 */
TEST(
  GalAdaptiveResolution,
  AHitchEachSecondDoesNotKeepTheWorldSmall
)
{
  for (const float limitFps : {30.0f, 60.0f, 144.0f}) {
    AdaptiveResolution adaptive;
    Machine machine{1.0f, 1.0f, 3.0f};
    machine.hitchMs = 80.0f;
    EXPECT_FLOAT_EQ(PlayAdaptive(adaptive, machine, 30.0f, limitFps, 2.0f, 40.0f).share, 2.0f) << limitFps;
    EXPECT_GT(PlayAdaptive(adaptive, machine, 30.0f, limitFps, 2.0f, 60.0f).lowest, 1.9f) << limitFps;
  }
}

/**
 * Another program takes its part of the card: frames are late at any size, and more pixels hardly make them longer. The
 * larger world is not kept all the same.
 */
TEST(
  GalAdaptiveResolution,
  ALargerWorldGoesWhenTheLimitIsMissedAtAnySize
)
{
  AdaptiveResolution adaptive;
  ASSERT_FLOAT_EQ(PlayAdaptive(adaptive, Machine{1.0f, 1.0f, 3.0f}, 60.0f, 144.0f, 2.0f, 30.0f).share, 2.0f);
  const AdaptiveOutcome shared = PlayAdaptive(adaptive, Machine{8.5f, 0.1f, 3.0f}, 60.0f, 144.0f, 2.0f, 10.0f);
  EXPECT_FLOAT_EQ(shared.share, 1.0f);
  EXPECT_FALSE(adaptive.Larger());
}

TEST(
  GalAdaptiveResolution,
  ALateProcessorLowersNothing
)
{
  AdaptiveResolution adaptive;
  const AdaptiveOutcome outcome = PlayAdaptive(adaptive, Machine{1.0f, 4.0f, 25.0f}, 60.0f, 144.0f, 2.0f, 60.0f);
  EXPECT_FLOAT_EQ(outcome.lowest, 1.0f);
  EXPECT_FLOAT_EQ(outcome.highest, 1.0f);
}
