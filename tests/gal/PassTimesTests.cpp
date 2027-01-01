// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/gal/PassTimes.h"

#include <gtest/gtest.h>

namespace
{
  using scfa::gal::PassTimes;

  TEST(
    PassTimes,
    NothingTimedIsNothing
  )
  {
    PassTimes times;
    EXPECT_EQ(times.Middle(), 0.0);
  }

  TEST(
    PassTimes,
    AFewLongFramesLeaveTheMiddleAlone
  )
  {
    PassTimes times;
    for (std::uint32_t frame = 0U; frame < 60U; ++frame) {
      times.Add(frame, frame % 8U == 0U ? 3.5 : 0.25);
    }
    EXPECT_DOUBLE_EQ(times.Middle(), 0.25);
  }

  TEST(
    PassTimes,
    PartsOfOneFrameCountTogether
  )
  {
    PassTimes times;
    for (std::uint32_t frame = 7U; frame < 12U; ++frame) {
      times.Add(frame, 0.5);
      times.Add(frame, 0.0);
      times.Add(frame, 0.0);
      times.Add(frame, 0.25);
    }
    EXPECT_DOUBLE_EQ(times.Middle(), 0.75);
  }

  TEST(
    PassTimes,
    OnlyTheLastFramesCount
  )
  {
    PassTimes times;
    for (std::uint32_t frame = 0U; frame < 3U * PassTimes::kKept; ++frame) {
      times.Add(frame, frame < 2U * PassTimes::kKept ? 8.0 : 1.0);
    }
    EXPECT_DOUBLE_EQ(times.Middle(), 1.0);
  }

  TEST(
    PassTimes,
    ClearStartsOverInTheMiddleOfAFrame
  )
  {
    PassTimes times;
    times.Add(3U, 4.0);
    times.Clear();
    EXPECT_EQ(times.Middle(), 0.0);
    times.Add(3U, 1.0);
    EXPECT_DOUBLE_EQ(times.Middle(), 1.0);
  }
} // namespace
