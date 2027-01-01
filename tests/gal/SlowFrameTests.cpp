// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa/gal/backends/common/SlowFrame.h (d3d_SlowFrameLog): which part of a slow frame made it slow. Three frames of
// 16 ms are in flight; each test delays one thing and expects it to be named.

#include <gtest/gtest.h>

#include "scfa/gal/backends/common/SlowFrame.h"

namespace
{
  using scfa::gal::ExplainSlowFrame;
  using scfa::gal::FrameMoments;
  using scfa::gal::SlowFrameCause;
  using scfa::gal::SlowFrameParts;

  /**
   * Frame 5 starts at 0, works 5 ms, presents and waits for frame 3, which the card runs after frame 2.
   */
  struct Frames
  {
    FrameMoments before{.number = 2, .submitted = -40.0, .cardBegin = -16.0, .cardEnd = 0.0};
    FrameMoments waited{.number = 3, .submitted = -24.0, .cardBegin = 0.2, .cardEnd = 16.2};
    FrameMoments slow{
      .number = 5,
      .begin = 0.0,
      .submitted = 5.0,
      .presentBegin = 5.0,
      .presentEnd = 5.3,
      .waitBegin = 5.4,
      .waitEnd = 16.3
    };

    [[nodiscard]] SlowFrameParts Explain() const
    {
      return ExplainSlowFrame(slow, waited, before);
    }
  };

  TEST(
    SlowFrame,
    AnEvenFrameIsTheCardsWork
  )
  {
    const SlowFrameParts parts = Frames{}.Explain();
    EXPECT_EQ(parts.cause, SlowFrameCause::CardBusy);
    EXPECT_NEAR(parts.wall, 16.3, 1e-9);
    EXPECT_NEAR(parts.present, 0.3, 1e-9);
    EXPECT_NEAR(parts.wait, 10.9, 1e-9);
    EXPECT_NEAR(parts.ownWork, 5.1, 1e-9);
    EXPECT_NEAR(parts.cardHeld, 0.2, 1e-9);
    EXPECT_NEAR(parts.cardStarved, 0.0, 1e-9);
  }

  TEST(
    SlowFrame,
    AWaitForThePictureDueIsTheCardsToo
  )
  {
    Frames frames;
    frames.slow.submitted = 13.0;
    frames.slow.earlyCardWait = 8.0;
    frames.slow.presentBegin = 13.0;
    frames.slow.presentEnd = 13.3;
    frames.slow.waitBegin = 16.3;
    const SlowFrameParts parts = frames.Explain();
    EXPECT_NEAR(parts.wait, 8.0, 1e-9);
    EXPECT_NEAR(parts.present, 0.3, 1e-9);
    EXPECT_NEAR(parts.ownWork, 8.0, 1e-9);
    EXPECT_EQ(parts.cause, SlowFrameCause::CardBusy);
  }

  TEST(
    SlowFrame,
    ACardThatDoesNotStartQueuedWork
  )
  {
    Frames frames;
    frames.waited.cardBegin = 20.0;
    frames.waited.cardEnd = 36.0;
    frames.slow.waitEnd = 36.1;
    const SlowFrameParts parts = frames.Explain();
    EXPECT_EQ(parts.cause, SlowFrameCause::CardHeld);
    EXPECT_NEAR(parts.cardHeld, 20.0, 1e-9);
    EXPECT_NEAR(parts.fenceLate, 0.1, 1e-9);
  }

  TEST(
    SlowFrame,
    ACardWithNothingToDo
  )
  {
    Frames frames;
    frames.waited.submitted = 18.0;
    frames.waited.cardBegin = 18.1;
    frames.waited.cardEnd = 34.0;
    frames.slow.waitEnd = 34.1;
    const SlowFrameParts parts = frames.Explain();
    EXPECT_EQ(parts.cause, SlowFrameCause::CardStarved);
    EXPECT_NEAR(parts.cardStarved, 18.0, 1e-9);
    EXPECT_NEAR(parts.cardHeld, 0.1, 1e-9);
  }

  TEST(
    SlowFrame,
    AFenceSignalledLate
  )
  {
    Frames frames;
    frames.slow.waitEnd = 40.0;
    const SlowFrameParts parts = frames.Explain();
    EXPECT_EQ(parts.cause, SlowFrameCause::FenceLate);
    EXPECT_NEAR(parts.fenceLate, 23.8, 1e-9);
  }

  TEST(
    SlowFrame,
    APresentThatDoesNotReturn
  )
  {
    Frames frames;
    frames.slow.presentEnd = 30.0;
    frames.slow.waitBegin = 30.1;
    frames.slow.waitEnd = 30.2;
    const SlowFrameParts parts = frames.Explain();
    EXPECT_EQ(parts.cause, SlowFrameCause::Present);
    EXPECT_NEAR(parts.present, 25.0, 1e-9);
    // The card was done long before the wait began, so nothing was late there.
    EXPECT_NEAR(parts.fenceLate, 0.1, 1e-9);
  }

  TEST(
    SlowFrame,
    TheFrameThreadsOwnWork
  )
  {
    Frames frames;
    frames.slow.submitted = 35.0;
    frames.slow.presentBegin = 35.0;
    frames.slow.presentEnd = 35.2;
    frames.slow.waitBegin = 35.3;
    frames.slow.waitEnd = 35.4;
    EXPECT_EQ(frames.Explain().cause, SlowFrameCause::FrameThread);
  }

  TEST(
    SlowFrame,
    ALongRunOfTheCard
  )
  {
    Frames frames;
    frames.waited.cardEnd = 40.0;
    frames.slow.waitEnd = 40.1;
    EXPECT_EQ(frames.Explain().cause, SlowFrameCause::CardBusy);
  }

  TEST(
    SlowFrame,
    APauseBeforeTheFrameBeganIsNotItsOwn
  )
  {
    Frames frames;
    frames.before.cardEnd = -30.0;
    frames.waited.cardBegin = -1.0;
    EXPECT_NEAR(frames.Explain().cardHeld, 0.0, 1e-9);
    EXPECT_NEAR(frames.Explain().cardStarved, 0.0, 1e-9);
  }
} // namespace
