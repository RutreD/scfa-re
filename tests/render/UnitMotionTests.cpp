// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation (ren_TaaMotion): the list of moving units that the temporal anti-aliasing's shader
// reads (src/moho/render/UnitMotionGrid.h). What the shader does with a unit is written out here on the processor:
// `Before` is its WasOnUnit. The picture itself: FrameChainShaderTests.cpp, ADrivingUnitKeepsItsLines.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <random>

#include <gtest/gtest.h>

#include "moho/render/UnitMotionGrid.h"

namespace
{
  using moho::MovingUnitRows;
  using moho::UnitMotionGrid;
  using moho::UnitPlace;
  using Point = std::array<float, 3>;

  constexpr int kWidth = 1920;
  constexpr int kHeight = 1080;

  /**
   * A camera that looks straight down from `eye`: rows for (x, y, z, 1), 45 degrees to each side.
   */
  struct Camera
  {
    float rows[4][4]{};
    float eye[3]{};

    explicit Camera(
      const Point& at
    )
    {
      std::copy(at.begin(), at.end(), eye);
      const float tall = static_cast<float>(kWidth) / kHeight;
      rows[0][0] = 1.0f;
      rows[2][1] = -tall;
      rows[1][3] = -1.0f; // the distance along the view: how far under the eye
      rows[3][0] = -at[0];
      rows[3][1] = tall * at[2];
      rows[3][3] = at[1];
    }

    /**
     * The pixel that shows a point.
     */
    [[nodiscard]] std::array<float, 2> Pixel(
      const Point& p
    ) const
    {
      const float w = -p[1] + rows[3][3];
      const float x = (p[0] + rows[3][0]) / w;
      const float y = (p[2] * rows[2][1] + rows[3][1]) / w;
      return {(x * 0.5f + 0.5f) * kWidth, (0.5f - y * 0.5f) * kHeight};
    }
  };

  [[nodiscard]] UnitPlace Placed(
    const Point& origin,
    const float heading
  )
  {
    const float c = std::cos(heading);
    const float s = std::sin(heading);
    return {origin, {{{c, 0.0f, -s}, {0.0f, 1.0f, 0.0f}, {s, 0.0f, c}}}};
  }

  /**
   * A point given along a place's axes, in the world.
   */
  [[nodiscard]] Point At(
    const UnitPlace& place,
    const Point& own
  )
  {
    Point p = place.origin;
    for (std::size_t axis = 0; axis < 3U; ++axis) {
      for (std::size_t side = 0; side < 3U; ++side) {
        p[side] += place.axes[axis][side] * own[axis];
      }
    }
    return p;
  }

  /**
   * The shader's WasOnUnit over one unit: whether `p` is on it, and where that point was.
   */
  [[nodiscard]] bool Before(
    const MovingUnitRows& unit,
    const Camera& camera,
    const Point& p,
    Point& was
  )
  {
    const float at[4] = {p[0] - camera.eye[0], p[1] - camera.eye[1], p[2] - camera.eye[2], 1.0f};
    bool inside = true;
    float own[3]{};
    for (std::size_t row = 0; row < 3U; ++row) {
      float box = 0.0f;
      float before = 0.0f;
      for (std::size_t column = 0; column < 4U; ++column) {
        box += unit.toBox[row][column] * at[column];
        before += unit.before[row][column] * at[column];
      }
      own[row] = box;
      inside = inside && std::abs(box) <= 1.0f;
      was[row] = before + camera.eye[row];
    }
    const float x = own[0] * 0.5f + 0.5f;
    const float z = own[2] * 0.5f + 0.5f;
    const float ground = (unit.ground[0] * (1.0f - x) + unit.ground[1] * x) * (1.0f - z) +
      (unit.ground[2] * (1.0f - x) + unit.ground[3] * x) * z;
    return inside && own[1] > ground;
  }

  /**
   * The numbers of the units that a pixel asks.
   */
  [[nodiscard]] std::vector<std::uint32_t> Listed(
    const UnitMotionGrid& grid,
    const std::array<float, 2>& pixel
  )
  {
    const int square = static_cast<int>(pixel[1]) / UnitMotionGrid::kSquare * grid.Columns() +
      static_cast<int>(pixel[0]) / UnitMotionGrid::kSquare;
    const std::uint32_t tile = grid.Tiles()[static_cast<std::size_t>(square)];
    const auto first = grid.Tiles().begin() + static_cast<std::ptrdiff_t>(tile >> 8U);
    return {first, first + static_cast<std::ptrdiff_t>(tile & 0xFFU)};
  }

  constexpr Point kHalf{1.0f, 0.75f, 1.6f};

  constexpr float kSlope = 0.2f;

  /**
   * Adds a unit whose box stands on its origin, on ground that rises to +x and falls to +z.
   */
  void AddUnit(
    UnitMotionGrid& grid,
    const UnitPlace& now,
    const UnitPlace& before
  )
  {
    const Point& at = now.origin;
    grid.Add(now, before, At(now, {0.0f, kHalf[1], 0.0f}), kHalf, [&at](const float x, const float z) {
      return at[1] + kSlope * (x - at[0]) - kSlope * (z - at[2]);
    });
  }
} // namespace

// Every point of a unit goes back to where it was, at a map's far corner too, and every pixel that shows it asks the
// unit's square.
TEST(
  UnitMotionTests,
  APointOnAUnitGoesBackToWhereItWas
)
{
  std::mt19937 random{7};
  std::uniform_real_distribution<float> share{-1.0f, 1.0f};
  for (const Point& eye : {Point{100.0f, 90.0f, 100.0f}, Point{4050.0f, 60.0f, 4070.0f}}) {
    const Camera camera(eye);
    for (int round = 0; round < 200; ++round) {
      const Point origin{eye[0] + 30.0f * share(random), 20.0f + 3.0f * share(random), eye[2] + 16.0f * share(random)};
      const float heading = 3.0f * share(random);
      const UnitPlace now = Placed(origin, heading);
      const UnitPlace before =
        Placed({origin[0] - 0.1f * share(random), origin[1], origin[2] + 0.1f}, heading + 0.03f * share(random));
      UnitMotionGrid grid;
      grid.Begin(camera.rows, camera.eye, kWidth, kHeight);
      AddUnit(grid, now, before);
      ASSERT_TRUE(grid.Finish());
      ASSERT_EQ(grid.Units().size(), 1U);
      for (int point = 0; point < 20; ++point) {
        const Point own{kHalf[0] * share(random), kHalf[1] * (1.6f + 0.4f * share(random)), kHalf[2] * share(random)};
        const Point p = At(now, own);
        Point was{};
        ASSERT_TRUE(Before(grid.Units()[0], camera, p, was));
        const Point want = At(before, own);
        for (std::size_t side = 0; side < 3U; ++side) {
          EXPECT_NEAR(was[side], want[side], 1.0e-3f);
        }
        const std::array<float, 2> pixel = camera.Pixel(p);
        if (pixel[0] >= 0.0f && pixel[1] >= 0.0f && pixel[0] < kWidth && pixel[1] < kHeight) {
          EXPECT_EQ(Listed(grid, pixel).size(), 1U);
        }
      }
      // The ground under it and beside it stays.
      Point was{};
      const float x = 0.9f * kHalf[0] * share(random);
      const float z = 0.9f * kHalf[2] * share(random);
      Point under = At(now, {x, 0.0f, z});
      under[1] = now.origin[1] + kSlope * (under[0] - now.origin[0]) - kSlope * (under[2] - now.origin[2]);
      EXPECT_FALSE(Before(grid.Units()[0], camera, under, was)) << "the slope under it";
      under[1] += 0.2f;
      EXPECT_TRUE(Before(grid.Units()[0], camera, under, was) || under[1] < now.origin[1]) << "its foot over that";
      EXPECT_FALSE(Before(grid.Units()[0], camera, At(now, {1.1f * kHalf[0], kHalf[1], 0.0f}), was));
    }
  }
}

/**
 * What the camera's movement already explains, or nobody could see, costs nothing.
 */
TEST(
  UnitMotionTests,
  WhatNeedNotBeAskedIsLeftOut
)
{
  const Camera camera({500.0f, 80.0f, 500.0f});
  const auto listed = [&camera](const UnitPlace& now, const UnitPlace& before) {
    UnitMotionGrid grid;
    grid.Begin(camera.rows, camera.eye, kWidth, kHeight);
    AddUnit(grid, now, before);
    return grid.Finish();
  };
  const Point here{500.0f, 20.0f, 500.0f};
  EXPECT_TRUE(listed(Placed(here, 0.0f), Placed({499.95f, 20.0f, 500.0f}, 0.0f))) << "it drives";
  EXPECT_TRUE(listed(Placed(here, 0.01f), Placed(here, 0.0f))) << "it turns on the spot";
  EXPECT_FALSE(listed(Placed(here, 0.0f), Placed(here, 0.0f))) << "it stands";
  EXPECT_FALSE(listed(Placed(here, 0.0f), Placed({100.0f, 20.0f, 100.0f}, 0.0f))) << "it was brought here";
  EXPECT_FALSE(listed(Placed({900.0f, 20.0f, 500.0f}, 0.0f), Placed({899.9f, 20.0f, 500.0f}, 0.0f)))
    << "beside the view";
  EXPECT_FALSE(listed(Placed({500.0f, 200.0f, 500.0f}, 0.0f), Placed({499.9f, 200.0f, 500.0f}, 0.0f))) << "behind it";
  const Camera high({500.0f, 6000.0f, 500.0f});
  UnitMotionGrid grid;
  grid.Begin(high.rows, high.eye, kWidth, kHeight);
  AddUnit(grid, Placed(here, 0.0f), Placed({499.0f, 20.0f, 500.0f}, 0.0f));
  EXPECT_FALSE(grid.Finish()) << "smaller than a pixel";
}

/**
 * A unit that the camera stands in may show anywhere.
 */
TEST(
  UnitMotionTests,
  AUnitAtTheCameraIsAskedEverywhere
)
{
  const Camera camera({500.0f, 21.0f, 500.0f});
  UnitMotionGrid grid;
  grid.Begin(camera.rows, camera.eye, kWidth, kHeight);
  AddUnit(grid, Placed({500.0f, 20.0f, 500.0f}, 0.0f), Placed({499.99f, 20.0f, 500.0f}, 0.0f));
  ASSERT_TRUE(grid.Finish());
  EXPECT_EQ(Listed(grid, {1.0f, 1.0f}).size(), 1U);
  EXPECT_EQ(Listed(grid, {kWidth - 1.0f, kHeight - 1.0f}).size(), 1U);
}

/**
 * A square full of units lists so many and no more, and each list holds units of its own.
 */
TEST(
  UnitMotionTests,
  ACrowdedSquareListsAsManyAsItMay
)
{
  const Camera camera({500.0f, 90.0f, 500.0f});
  UnitMotionGrid grid;
  grid.Begin(camera.rows, camera.eye, kWidth, kHeight);
  for (int unit = 0; unit < 300; ++unit) {
    const float x = unit < 100 ? 500.0f : 440.0f + 0.4f * static_cast<float>(unit);
    AddUnit(grid, Placed({x, 20.0f, 500.0f}, 0.0f), Placed({x - 0.05f, 20.0f, 500.0f}, 0.0f));
  }
  ASSERT_TRUE(grid.Finish());
  ASSERT_EQ(grid.Units().size(), 300U);
  const std::vector<std::uint32_t> crowd = Listed(grid, camera.Pixel({500.0f, 20.0f, 500.0f}));
  EXPECT_EQ(crowd.size(), UnitMotionGrid::kMost);
  for (const std::uint32_t unit : crowd) {
    EXPECT_LT(unit, 300U);
  }
  const std::uint32_t last = grid.Tiles()[static_cast<std::size_t>(grid.Columns() * ((kHeight + 15) / 16) - 1)];
  EXPECT_EQ((last >> 8U) + (last & 0xFFU), grid.Tiles().size());
  // The next frame starts empty.
  grid.Begin(camera.rows, camera.eye, kWidth, kHeight);
  EXPECT_FALSE(grid.Finish());
}
