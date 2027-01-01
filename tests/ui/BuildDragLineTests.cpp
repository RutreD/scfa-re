// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The cells of a line of buildings drawn with the mouse (moho/ui/BuildDragLine.h).

#include <vector>

#include <gtest/gtest.h>

#include "moho/ui/BuildDragLine.h"

namespace
{
  std::vector<int> RowsOfLine(
    const float stepLength,
    const float endX,
    const float endZ
  )
  {
    moho::SBuildDragStep step{};
    moho::InitBuildDragStepState(&step, stepLength, 100.0f, 100.0f, 100.0f + endX, 100.0f + endZ);
    std::vector<int> rows;
    for (; step.mStepCount > 0; --step.mStepCount) {
      rows.push_back(step.Cell().z - 100);
      step.mX += step.mXStep;
      step.mZ += step.mZStep;
    }
    return rows;
  }

  TEST(
    BuildDragLine,
    ALineOneCellOffLevelChangesRowInItsMiddle
  )
  {
    std::vector<int> down(22, 0);
    std::vector<int> up(22, 0);
    for (std::size_t index = 11; index < 22; ++index) {
      down[index] = 1;
      up[index] = -1;
    }
    EXPECT_EQ(RowsOfLine(2.0f, 42.0f, 1.0f), down);
    EXPECT_EQ(RowsOfLine(2.0f, 42.0f, -1.0f), up);
  }

  TEST(
    BuildDragLine,
    ASlantedLineTakesTheNearestRowOfEachStep
  )
  {
    EXPECT_EQ(RowsOfLine(2.0f, 14.0f, 13.0f), (std::vector<int>{0, 2, 4, 6, 7, 9, 11, 13}));
  }

  TEST(
    BuildDragLine,
    ALevelLineStaysInItsRow
  )
  {
    EXPECT_EQ(RowsOfLine(2.0f, 9.0f, 0.0f), (std::vector<int>{0, 0, 0, 0, 0}));
  }

  TEST(
    BuildDragLine,
    AClickIsOneBuilding
  )
  {
    EXPECT_EQ(RowsOfLine(2.0f, 0.0f, 0.0f), (std::vector<int>{0}));
  }
} // namespace
