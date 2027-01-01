// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// moho/render/FrameTimes.h: what the benchmark says about the frames it counted, and what it says held them back.

#include <cmath>
#include <limits>

#include <gtest/gtest.h>

#include "moho/render/FrameTimes.h"

namespace
{
  using moho::benchmark::FrameTimes;
  using moho::benchmark::LimitOf;
  using moho::benchmark::Result;
  using moho::framerate::Limit;

  TEST(
    FrameTimes,
    NothingCounted
  )
  {
    const Result result = FrameTimes().Summary();
    EXPECT_EQ(result.frames, 0U);
    EXPECT_EQ(result.fps, 0.0);
    EXPECT_EQ(result.lowFps, 0.0);
    EXPECT_EQ(LimitOf(result, 60.0), Limit::Unknown);
  }

  /**
   * The rate is frames by time, not the mean of each frame's own rate, which a few short frames would raise.
   */
  TEST(
    FrameTimes,
    RateIsFramesByTime
  )
  {
    FrameTimes times;
    times.Add(10.0f, 0.0f, 1.0f);
    times.Add(30.0f, 0.0f, 1.0f);
    const Result result = times.Summary();
    EXPECT_NEAR(result.fps, 50.0, 1e-6);
    EXPECT_NEAR(result.seconds, 0.04, 1e-9);
    EXPECT_NEAR(result.longestMs, 30.0, 1e-6);
    EXPECT_NEAR(result.lowFps, 1000.0 / 30.0, 1e-6); // too few for a hundredth: the longest one
  }

  TEST(
    FrameTimes,
    LowIsWhat99OfAHundredReach
  )
  {
    FrameTimes times;
    for (int frame = 0; frame < 297; ++frame) {
      times.Add(10.0f, 0.0f, 1.0f);
    }
    times.Add(20.0f, 0.0f, 1.0f);
    times.Add(40.0f, 0.0f, 1.0f);
    times.Add(60.0f, 0.0f, 1.0f);
    const Result result = times.Summary();
    EXPECT_EQ(result.frames, 300U);
    EXPECT_NEAR(result.lowFps, 100.0, 1e-6); // 297 of 300 took 10 ms
    times.Add(20.0f, 0.0f, 1.0f);
    EXPECT_NEAR(times.Summary().lowFps, 50.0, 1e-6); // 297 of 301 are fewer than 99 %
    EXPECT_NEAR(result.longestMs, 60.0, 1e-6);
  }

  TEST(
    FrameTimes,
    FramesWithoutATimeAreLeftOut
  )
  {
    FrameTimes times;
    times.Add(0.0f, 0.0f, 1.0f);
    times.Add(-1.0f, 0.0f, 1.0f);
    times.Add(std::numeric_limits<float>::quiet_NaN(), 0.0f, 1.0f);
    times.Add(std::numeric_limits<float>::infinity(), 0.0f, 1.0f);
    times.Add(20.0f, 0.0f, 0.5f);
    const Result result = times.Summary();
    EXPECT_EQ(result.frames, 1U);
    EXPECT_NEAR(result.fps, 50.0, 1e-6);
    EXPECT_NEAR(result.worldShare, 0.5, 1e-6);
  }

  /**
   * The share of the time spent on the card counts only frames whose wait is known.
   */
  TEST(
    FrameTimes,
    WaitForTheCard
  )
  {
    FrameTimes times;
    times.Add(10.0f, 5.0f, 1.0f);
    times.Add(10.0f, -1.0f, 1.0f);
    times.Add(10.0f, 50.0f, 1.0f); // the frame before's wait can be longer than this frame
    EXPECT_NEAR(times.Summary().cardWait, 0.75, 1e-6);

    FrameTimes unknown;
    unknown.Add(10.0f, -1.0f, 1.0f);
    EXPECT_LT(unknown.Summary().cardWait, 0.0);
  }

  TEST(
    FrameTimes,
    WhatHeldTheRateBack
  )
  {
    Result result;
    result.frames = 100U;
    result.fps = 45.0;
    EXPECT_EQ(LimitOf(result, 60.0), Limit::Unknown);
    result.cardWait = 0.4;
    EXPECT_EQ(LimitOf(result, 60.0), Limit::Gpu);
    result.cardWait = 0.02;
    EXPECT_EQ(LimitOf(result, 60.0), Limit::Cpu);
    // held to the display, which looks like a wait for the card
    result.fps = 59.8;
    result.cardWait = 0.4;
    EXPECT_EQ(LimitOf(result, 60.0), Limit::Display);
    EXPECT_EQ(LimitOf(result, 120.0), Limit::Display); // every other picture
    EXPECT_EQ(LimitOf(result, 0.0), Limit::Gpu);
    EXPECT_EQ(LimitOf(result, 144.0), Limit::Gpu);
  }
} // namespace
