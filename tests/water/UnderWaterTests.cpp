// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which meshes make the water look for shapes under it (src/moho/terrain/water/UnderWater.h).

#include <gtest/gtest.h>

#include <limits>

#include "moho/terrain/water/UnderWater.h"

namespace
{
  /**
   * A shore along z: the ground rises from 0 at x = 0 to 40 at x = 80; the sea at 20 ends at x = 40.
   */
  bool Reaches(
    const float x,
    const float y,
    const float radius,
    const float sea = 20.0f
  )
  {
    return moho::water::ReachesUnderWater(x, y, 100.0f, radius, [](const float px, float) {
      return 0.5f * px;
    }, [sea](float, float) {
      return sea;
    });
  }

  TEST(
    UnderWater,
    WhatStandsInTheWaterCounts
  )
  {
    EXPECT_TRUE(Reaches(10.0f, 6.0f, 1.0f));  // on the bed
    EXPECT_TRUE(Reaches(10.0f, 14.0f, 2.0f)); // a submarine
    EXPECT_TRUE(Reaches(10.0f, 20.5f, 3.0f)); // a ship at the surface
    EXPECT_TRUE(Reaches(43.0f, 22.0f, 8.0f)); // a yard on the beach, with its pier over the water
  }

  TEST(
    UnderWater,
    WhatStandsAshoreOrFliesDoesNot
  )
  {
    EXPECT_FALSE(Reaches(60.0f, 30.5f, 12.0f));          // its sphere dips below the sea's level, into the ground
    EXPECT_FALSE(Reaches(10.0f, 40.0f, 5.0f));           // an aircraft over the sea
    EXPECT_FALSE(Reaches(10.0f, 6.0f, 1.0f, -10000.0f)); // no water there
  }

  TEST(
    UnderWater,
    ALargeUnitOverANarrowRiverCounts
  )
  {
    // A river 4 wide and 10 deep in flat ground at 20, its water at 19, wherever it runs under the unit.
    for (const float radius : {4.0f, 9.0f, 14.0f, 18.0f}) {
      for (float from = -radius + 0.5f; from + 4.0f < radius; from += 0.25f) {
        EXPECT_TRUE(
          moho::water::ReachesUnderWater(
            0.0f,
            16.0f,
            0.0f,
            radius,
            [from](const float px, float) {
          return px >= from && px <= from + 4.0f ? 9.0f : 20.0f;
        },
            [](float, float) {
          return 19.0f;
        }
          )
        ) << radius
          << " from " << from;
      }
    }
  }

  TEST(
    UnderWater,
    AMeshWithoutASphereCountsByItsBox
  )
  {
    const float unknown = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE((moho::water::Reach{unknown, unknown, unknown, unknown}.IsKnown()));
    const moho::water::Reach sunk = moho::water::ReachOfBox(8.0f, 4.0f, 97.0f, 12.0f, 8.0f, 103.0f);
    EXPECT_TRUE(sunk.IsKnown());
    EXPECT_TRUE(Reaches(sunk.x, sunk.y, sunk.radius));
    const moho::water::Reach ashore = moho::water::ReachOfBox(68.0f, 34.0f, 97.0f, 72.0f, 38.0f, 103.0f);
    EXPECT_FALSE(Reaches(ashore.x, ashore.y, ashore.radius));
  }
} // namespace
