// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which row of a list is at a place (src/moho/ui/ListRows.h, issue #1413).

#include "moho/ui/ListRows.h"

#include <limits>

#include <gtest/gtest.h>

namespace
{
  constexpr moho::ListRows kRows{.height = 18.0f, .spacing = 20.0f, .first = 100, .shown = 10};
}

TEST(
  ListRows,
  APlaceIsInTheRowDrawnThere
)
{
  for (int row = kRows.first; row < kRows.first + kRows.shown; ++row) {
    const float top = moho::RowTop(kRows, row);
    EXPECT_EQ(moho::RowAt(kRows, top), row);
    EXPECT_EQ(moho::RowAt(kRows, top + 17.9f), row);
    EXPECT_EQ(moho::RowAt(kRows, top + 18.0f), moho::kNoRow) << "the gap below row " << row;
  }
}

TEST(
  ListRows,
  APlaceOutsideTheRowsIsInNone
)
{
  constexpr float kInfinite = std::numeric_limits<float>::infinity();
  for (const float place : {-0.1f, -500.0f, 200.0f, 1e30f, kInfinite, -kInfinite, std::nanf("")}) {
    EXPECT_EQ(moho::RowAt(kRows, place), moho::kNoRow) << place;
  }
}

TEST(
  ListRows,
  AListWithoutRowsOrMeasuresHasNone
)
{
  EXPECT_EQ(moho::RowAt({.height = 18.0f, .spacing = 20.0f}, 5.0f), moho::kNoRow);
  EXPECT_EQ(moho::RowAt({.height = 18.0f, .spacing = 20.0f, .first = 3, .shown = -3}, 5.0f), moho::kNoRow);
  EXPECT_EQ(moho::RowAt({.first = 0, .shown = 3}, 0.0f), moho::kNoRow);
}
