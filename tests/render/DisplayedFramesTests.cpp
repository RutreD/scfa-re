// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include <limits>
#include <gtest/gtest.h>

#include "scfa/gal/DisplayedFrames.h"

namespace
{
  using namespace scfa::gal;

  TEST(
    DisplayedFrames,
    CountsAtMostThePresentsAndRefreshes
  )
  {
    EXPECT_EQ(DisplayedFramesBetween({10U, 20U}, {12U, 25U}).count, 2U);
    EXPECT_EQ(DisplayedFramesBetween({10U, 20U}, {15U, 22U}).count, 2U);
    EXPECT_EQ(DisplayedFramesBetween({10U, 20U}, {15U, 20U}).count, 0U);
    const DisplayFrameStep samePresent = DisplayedFramesBetween({10U, 20U}, {10U, 25U});
    EXPECT_EQ(samePresent.count, 0U);
    EXPECT_EQ(DisplayedFramesBetween(samePresent.baseline, {12U, 26U}).count, 1U);
  }

  TEST(
    DisplayedFrames,
    StartsAgainAfterMissingOrBackwardReadings
  )
  {
    constexpr DisplayFrameSample kBefore{10U, 20U};
    constexpr DisplayFrameSample kAfter{16U, 27U};
    constexpr DisplayFrameSample kBad[] = {{}, {0U, 21U}, {11U, 0U}, {9U, 21U}, {11U, 19U}};
    for (const DisplayFrameSample bad : kBad) {
      const DisplayFrameStep gap = DisplayedFramesBetween(kBefore, bad);
      EXPECT_EQ(gap.count, 0U);
      EXPECT_FALSE(gap.baseline.Valid());
      const DisplayFrameStep first = DisplayedFramesBetween(gap.baseline, kAfter);
      EXPECT_EQ(first.count, 0U);
      EXPECT_TRUE(first.baseline.Valid());
      EXPECT_EQ(DisplayedFramesBetween(first.baseline, {18U, 28U}).count, 1U);
    }
  }

  TEST(
    DisplayedFrames,
    PresentIdsOrderAcrossWrap
  )
  {
    constexpr auto kLast = std::numeric_limits<std::uint32_t>::max();
    EXPECT_TRUE(PresentIdAfter(0U, kLast));
    EXPECT_TRUE(PresentIdAfter(1U, kLast));
    EXPECT_FALSE(PresentIdAfter(kLast, 1U));
    EXPECT_FALSE(PresentIdAfter(1U, 1U));
    EXPECT_FALSE(PresentIdAfter(0x80000000U, 0U));
  }

  TEST(
    DisplayedFrames,
    CountsLateAndRepeatedPresentIdsOnlyOnce
  )
  {
    constexpr auto kLast = std::numeric_limits<std::uint32_t>::max();
    DisplayedPresentIds ids{kLast - 2U};
    EXPECT_FALSE(ids.Note(kLast - 2U));
    EXPECT_TRUE(ids.Note(kLast));
    EXPECT_TRUE(ids.Note(65U));
    EXPECT_TRUE(ids.Note(kLast - 1U));
    EXPECT_TRUE(ids.Note(1U));
    EXPECT_FALSE(ids.Note(kLast - 1U));
    EXPECT_FALSE(ids.Note(kLast));
    EXPECT_FALSE(ids.Note(0U));
    EXPECT_FALSE(ids.Note(1U));
    EXPECT_FALSE(ids.Note(kLast - 2U));
  }

  TEST(
    DisplayedFrames,
    WhatWasMadeBeforeTheOpeningOrIsToldFarTooLateNeverCounts
  )
  {
    DisplayedPresentIds seen(100U);
    EXPECT_FALSE(seen.Note(100U));
    EXPECT_FALSE(seen.Note(37U));
    EXPECT_TRUE(seen.Note(101U));
    EXPECT_TRUE(seen.Note(500U)) << "a gap of any length is stepped over";
    EXPECT_TRUE(seen.Note(245U)) << "255 presents late";
    EXPECT_FALSE(seen.Note(244U));
    EXPECT_FALSE(seen.Note(500U));
  }
} // namespace
