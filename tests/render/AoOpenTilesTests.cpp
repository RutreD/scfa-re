// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// ren_AoOpenTiles (moho/render/AoOpenTiles.h): how many marks and tiles a view has, and the numbers its draws get. The
// shaders that set and read the marks run in FrameChainShaderTests.cpp.

#include <cstdint>

#include <gtest/gtest.h>

#include "moho/render/AoOpenTiles.h"

namespace
{
  /**
   * Every pixel lies in a mark and every mark in a tile, with none left over, also where the size is no multiple of 16.
   */
  TEST(
    AoOpenTiles,
    MarksAndTilesCoverAViewOnce
  )
  {
    for (std::uint32_t pixels = 8U; pixels < 200U; ++pixels) {
      const std::uint32_t points = (pixels + 1U) / 2U;
      const std::uint32_t marks = moho::AoMarks(points);
      EXPECT_GE(marks * 8U, pixels) << pixels;
      EXPECT_LT((marks - 1U) * 8U, pixels) << pixels;
      const std::uint32_t tiles = moho::AoTileVertices(points, 4U) / 6U;
      EXPECT_GE(tiles * 16U, pixels) << pixels;
      EXPECT_LT((tiles - 1U) * 16U, pixels) << pixels;
    }
    EXPECT_EQ(moho::AoMarkElements(960U, 540U), 240U * 135U);
    EXPECT_EQ(moho::AoTileVertices(960U, 540U), 6U * 120U * 68U);
  }

  /**
   * A draw never gets the number of the one before, nor 0, which no draw has, and each is the same as a float.
   */
  TEST(
    AoOpenTiles,
    EachDrawHasItsOwnNumber
  )
  {
    moho::AoMarkCount first;
    EXPECT_EQ(first.Next(), 1.0f);
    EXPECT_EQ(first.Next(), 2.0f);

    moho::AoMarkCount late(moho::AoMarkCount::kLast - 2U);
    const float before = late.Next();
    const float last = late.Next();
    EXPECT_NE(before, last);
    EXPECT_EQ(static_cast<std::uint32_t>(last), moho::AoMarkCount::kLast);
    EXPECT_EQ(late.Next(), 1.0f);
    EXPECT_EQ(late.Next(), 2.0f);
  }
} // namespace
