// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The rectangle of a view that holds some shapes in the world (moho/render/ScreenCover.h): every point of a shape that
// a camera shows lies in it, for cameras near and far, beside, over and among the shapes, and it isn't larger than
// needed.

#include "moho/render/ScreenCover.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

#include <gtest/gtest.h>

namespace
{
  using moho::ScreenCover;
  using moho::ScreenRect;

  constexpr int kLeft = 40;
  constexpr int kTop = 25;
  constexpr int kWidth = 1601;
  constexpr int kHeight = 899;
  constexpr ScreenRect kView{kLeft, kTop, kLeft + kWidth, kTop + kHeight};

  struct Point
  {
    float at[3];
  };

  struct Pixel
  {
    float x, y;
    bool seen;
  };

  struct Camera
  {
    float eye[3]{};
    float matrix[4][4]{}; // for row vectors

    Camera(
      const Point& place,
      const float pitch,
      const float heading,
      const float roll = 0.0f,
      const float farPlane = 6000.0f
    )
    {
      std::copy_n(place.at, 3, eye);
      // Rolled, then pitched, then turned to its heading; the view looks along `ahead`.
      const float level[3] = {std::cos(heading), 0.0f, -std::sin(heading)};
      const float over[3] = {std::sin(pitch) * std::sin(heading), std::cos(pitch), std::sin(pitch) * std::cos(heading)};
      const float ahead[3] = {
        std::cos(pitch) * std::sin(heading), -std::sin(pitch), std::cos(pitch) * std::cos(heading)
      };
      constexpr float kNearPlane = 1.0f;
      const float scaleY = 1.0f / std::tan(0.45f);
      const float scaleX = scaleY * static_cast<float>(kHeight) / static_cast<float>(kWidth);
      const float depth = farPlane / (farPlane - kNearPlane);
      for (int i = 0; i < 3; ++i) {
        matrix[i][0] = (std::cos(roll) * level[i] + std::sin(roll) * over[i]) * scaleX;
        matrix[i][1] = (std::cos(roll) * over[i] - std::sin(roll) * level[i]) * scaleY;
        matrix[i][2] = ahead[i] * depth;
        matrix[i][3] = ahead[i];
      }
      for (int c = 0; c < 4; ++c) {
        matrix[3][c] = -(eye[0] * matrix[0][c] + eye[1] * matrix[1][c] + eye[2] * matrix[2][c]);
      }
      matrix[3][2] -= depth * kNearPlane;
    }

    [[nodiscard]] ScreenCover Cover() const
    {
      return {&matrix[0][0], eye};
    }

    /**
     * Where the card draws a point, and whether the view shows it.
     */
    [[nodiscard]] Pixel Of(
      const Point& point
    ) const
    {
      float clip[4]{};
      for (int c = 0; c < 4; ++c) {
        clip[c] = point.at[0] * matrix[0][c] + point.at[1] * matrix[1][c] + point.at[2] * matrix[2][c] + matrix[3][c];
      }
      const float w = clip[3];
      const bool seen = w > 0.0f && clip[2] >= 0.0f && clip[2] <= w && std::abs(clip[0]) <= w && std::abs(clip[1]) <= w;
      return {
        static_cast<float>(kLeft) + (clip[0] / w * 0.5f + 0.5f) * kWidth,
        static_cast<float>(kTop) + (0.5f - clip[1] / w * 0.5f) * kHeight,
        seen,
      };
    }
  };

  [[nodiscard]] ScreenRect PixelsOf(
    const ScreenCover& cover
  )
  {
    return cover.Pixels(kLeft, kTop, kWidth, kHeight);
  }

  /**
   * The rectangle has to hold a pixel with some of its room to spare: what jitter and rounding may add.
   */
  [[nodiscard]] bool Holds(
    const ScreenRect& rect,
    const Pixel& pixel
  )
  {
    constexpr float kSpare = 6.0f;
    const bool across = (pixel.x >= static_cast<float>(rect.left) + kSpare || rect.left == kView.left) &&
      (pixel.x <= static_cast<float>(rect.right) - kSpare || rect.right == kView.right);
    const bool down = (pixel.y >= static_cast<float>(rect.top) + kSpare || rect.top == kView.top) &&
      (pixel.y <= static_cast<float>(rect.bottom) - kSpare || rect.bottom == kView.bottom);
    return across && down;
  }

  class Dice
  {
  public:
    explicit Dice(
      const unsigned seed
    )
      : mRandom(seed)
    {}

    float operator()(
      const float low,
      const float high
    )
    {
      return std::uniform_real_distribution<float>(low, high)(mRandom);
    }

    /**
     * Between two bounds, often at one of them.
     */
    float Edge(
      const float low,
      const float high
    )
    {
      const float pick = (*this)(0.0f, 1.0f);
      return pick < 0.25f ? low : pick < 0.5f ? high : (*this)(low, high);
    }

    Camera AnyCamera()
    {
      const float high = (*this)(0.0f, 1.0f);
      const Point place{(*this)(-300.0f, 1300.0f), 5.0f + 1500.0f * high * high * high, (*this)(-300.0f, 1300.0f)};
      return {place, (*this)(-0.4f, 1.57f), (*this)(-3.14f, 3.14f), (*this)(-0.1f, 0.1f)};
    }

  private:
    std::mt19937 mRandom;
  };

  struct Tally
  {
    int seen = 0;
    int outside = 0;
    int whole = 0;
    int empty = 0;

    void Count(
      const Camera& camera,
      const ScreenRect& rect,
      const std::vector<Point>& points
    )
    {
      whole += rect == kView ? 1 : 0;
      empty += rect.Empty() ? 1 : 0;
      for (const Point& point : points) {
        const Pixel pixel = camera.Of(point);
        if (pixel.seen) {
          ++seen;
          outside += rect.Empty() || !Holds(rect, pixel) ? 1 : 0;
        }
      }
    }
  };
} // namespace

TEST(
  ScreenCoverTests,
  ABoxIsNeverSeenOutsideItsRectangle
)
{
  Dice dice(11u);
  Tally tally;
  constexpr int kCases = 6000;
  for (int i = 0; i < kCases; ++i) {
    const Camera camera = dice.AnyCamera();
    const float size = std::pow(10.0f, dice(0.0f, 3.0f));
    const float x = dice(0.0f, 1000.0f);
    const float z = dice(0.0f, 1000.0f);
    const float low[3] = {x - size, dice(-20.0f, 10.0f), z - size * dice(0.05f, 1.0f)};
    const float high[3] = {x + size, dice(11.0f, 80.0f), z + size * dice(0.05f, 1.0f)};
    std::vector<Point> points;
    for (int k = 0; k < 400; ++k) {
      points.push_back({{dice.Edge(low[0], high[0]), dice.Edge(low[1], high[1]), dice.Edge(low[2], high[2])}});
    }
    ScreenCover cover = camera.Cover();
    cover.AddBox(low, high);
    tally.Count(camera, PixelsOf(cover), points);
  }
  EXPECT_EQ(tally.outside, 0);
  EXPECT_GT(tally.seen, 100000);
  // worth having: many are out of view, and not all the others take the whole of it
  EXPECT_GT(tally.empty, kCases / 10);
  EXPECT_LT(tally.whole, kCases / 2);
}

TEST(
  ScreenCoverTests,
  ABallIsNeverSeenOutsideItsRectangle
)
{
  Dice dice(17u);
  Tally tally;
  constexpr int kCases = 6000;
  double covered = 0.0;
  for (int i = 0; i < kCases; ++i) {
    const Camera camera = dice.AnyCamera();
    const float radius = std::pow(10.0f, dice(-1.0f, 2.0f));
    const float middle[3] = {dice(0.0f, 1000.0f), dice(0.0f, 60.0f), dice(0.0f, 1000.0f)};
    std::vector<Point> points;
    for (int k = 0; k < 300; ++k) {
      float way[3] = {dice(-1.0f, 1.0f), dice(-1.0f, 1.0f), dice(-1.0f, 1.0f)};
      const float length = std::max(std::hypot(way[0], way[1], way[2]), 1.0e-3f);
      const float out = radius * dice.Edge(0.0f, 1.0f) / length;
      points.push_back({{middle[0] + way[0] * out, middle[1] + way[1] * out, middle[2] + way[2] * out}});
    }
    ScreenCover cover = camera.Cover();
    cover.AddBall(middle, radius);
    const ScreenRect rect = PixelsOf(cover);
    tally.Count(camera, rect, points);
    covered += rect.Empty() ? 0.0 : static_cast<double>(rect.right - rect.left) * (rect.bottom - rect.top);
  }
  EXPECT_EQ(tally.outside, 0);
  EXPECT_GT(tally.seen, 100000);
  EXPECT_GT(tally.empty, kCases / 10);
  EXPECT_LT(tally.whole, kCases / 4);
  EXPECT_LT(covered / kCases, 0.25 * kWidth * kHeight);

  ScreenCover cover = Camera({{0.0f, 50.0f, 0.0f}}, 0.0f, 0.0f).Cover();
  const float lost[3] = {0.0f, std::numeric_limits<float>::quiet_NaN(), 100.0f};
  cover.AddBall(lost, 1.0f);
  EXPECT_TRUE(cover.IsWholeView());
}

TEST(
  ScreenCoverTests,
  TilesAreNeverSeenOutsideTheirRectangle
)
{
  Dice dice(12u);
  Tally tally;
  for (int i = 0; i < 6000; ++i) {
    const Camera camera = dice.AnyCamera();
    const float size = dice(0.5f, 30.0f);
    const float x = dice(0.0f, 1000.0f);
    const float z = dice(0.0f, 1000.0f);
    float places[4][3];
    float offsets[4][3];
    const float side = dice(0.1f, 4.0f);
    constexpr float kSigns[4][2] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
    for (int k = 0; k < 4; ++k) {
      const float place[3] = {x + size * kSigns[k][0], dice(0.0f, 30.0f), z + size * kSigns[k][1]};
      const float offset[3] = {side * kSigns[k][0], side * dice(-0.5f, 0.5f), side * kSigns[k][1]};
      std::copy_n(place, 3, places[k]);
      std::copy_n(offset, 3, offsets[k]);
    }
    // a tile is drawn as two triangles: anywhere between its corners
    std::vector<Point> points;
    for (int k = 0; k < 200; ++k) {
      const auto& place = places[k % 4];
      float share[4];
      float sum = 0.0f;
      for (float& s : share) {
        s = dice(0.0f, 1.0f) < 0.4f ? 0.0f : dice(0.01f, 1.0f);
        sum += s;
      }
      Point point{{place[0], place[1], place[2]}};
      for (int corner = 0; corner < 4 && sum > 0.0f; ++corner) {
        for (int axis = 0; axis < 3; ++axis) {
          point.at[axis] += offsets[corner][axis] * share[corner] / sum;
        }
      }
      points.push_back(point);
    }
    ScreenCover cover = camera.Cover();
    cover.AddTiles(places, offsets);
    tally.Count(camera, PixelsOf(cover), points);
  }
  EXPECT_EQ(tally.outside, 0);
  EXPECT_GT(tally.seen, 20000);
  EXPECT_LT(tally.whole, 300);
}

TEST(
  ScreenCoverTests,
  TheStripsRoundABoxHoldWhatLiesBetweenTheTwo
)
{
  Dice dice(13u);
  Tally tally;
  for (int i = 0; i < 3000; ++i) {
    const Camera camera = dice.AnyCamera();
    const float low[3] = {0.0f, -256.0f, 0.0f};
    const float high[3] = {1000.0f, 250.0f, 1000.0f};
    const bool someSides = i % 2 == 0;
    const float innerLow[3] = {someSides ? 0.0f : dice(0.0f, 400.0f), low[1], dice(0.0f, 400.0f)};
    const float innerHigh[3] = {dice(600.0f, 1000.0f), high[1], someSides ? 1000.0f : dice(600.0f, 1000.0f)};
    std::vector<Point> points;
    for (int k = 0; k < 400; ++k) {
      const Point point{{dice.Edge(low[0], high[0]), dice(low[1], high[1]), dice.Edge(low[2], high[2])}};
      const bool inner = point.at[0] >= innerLow[0] && point.at[0] <= innerHigh[0] && point.at[2] >= innerLow[2] &&
        point.at[2] <= innerHigh[2];
      if (!inner) {
        points.push_back(point);
      }
    }
    ScreenCover cover = camera.Cover();
    CoverBoxAround(cover, low, high, innerLow, innerHigh);
    tally.Count(camera, PixelsOf(cover), points);
  }
  EXPECT_EQ(tally.outside, 0);
  EXPECT_GT(tally.seen, 50000);
  EXPECT_GT(tally.empty, 30);

  // In the middle of the map, looking down: nothing of the border is in view.
  const Camera inside({{500.0f, 200.0f, 500.0f}}, 1.57f, 0.0f);
  const float low[3] = {0.0f, -256.0f, 0.0f};
  const float high[3] = {1000.0f, 250.0f, 1000.0f};
  const float innerLow[3] = {20.0f, -256.0f, 20.0f};
  const float innerHigh[3] = {980.0f, 250.0f, 980.0f};
  ScreenCover none = inside.Cover();
  CoverBoxAround(none, low, high, innerLow, innerHigh);
  EXPECT_TRUE(PixelsOf(none).Empty());
  // A playable area that isn't inside the map: no strips to go by.
  ScreenCover odd = inside.Cover();
  CoverBoxAround(odd, innerLow, innerHigh, low, high);
  EXPECT_TRUE(odd.IsWholeView());
}

TEST(
  ScreenCoverTests,
  TheRectangleIsNoLargerThanItsRoom
)
{
  // Straight down on a flat square: its corners are what it covers.
  const Camera camera({{500.0f, 400.0f, 500.0f}}, 1.5707963f, 0.0f);
  const float corners[4][3] = {
    {480.0f, 0.0f, 480.0f}, {520.0f, 0.0f, 480.0f}, {520.0f, 0.0f, 520.0f}, {480.0f, 0.0f, 520.0f}
  };
  ScreenCover cover = camera.Cover();
  cover.AddPolygon(corners, 4U);
  const ScreenRect rect = PixelsOf(cover);
  float low[2] = {1.0e9f, 1.0e9f};
  float high[2] = {-1.0e9f, -1.0e9f};
  for (const auto& corner : corners) {
    const Pixel pixel = camera.Of({{corner[0], corner[1], corner[2]}});
    ASSERT_TRUE(pixel.seen);
    low[0] = std::min(low[0], pixel.x);
    low[1] = std::min(low[1], pixel.y);
    high[0] = std::max(high[0], pixel.x);
    high[1] = std::max(high[1], pixel.y);
  }
  constexpr float kMost = ScreenCover::kRoom + 2.0f;
  EXPECT_NEAR(static_cast<float>(rect.left), low[0] - ScreenCover::kRoom, 2.0f);
  EXPECT_NEAR(static_cast<float>(rect.top), low[1] - ScreenCover::kRoom, 2.0f);
  EXPECT_LE(static_cast<float>(rect.right) - high[0], kMost);
  EXPECT_LE(static_cast<float>(rect.bottom) - high[1], kMost);
  EXPECT_GE(static_cast<float>(rect.right) - high[0], ScreenCover::kRoom - 1.0f);
  EXPECT_GE(static_cast<float>(rect.bottom) - high[1], ScreenCover::kRoom - 1.0f);
}

TEST(
  ScreenCoverTests,
  NothingInViewIsEmptyAndWhatCantBeMeasuredIsTheWholeView
)
{
  const Camera camera({{0.0f, 50.0f, 0.0f}}, 0.3f, 0.0f); // looks along z
  EXPECT_TRUE(PixelsOf(camera.Cover()).Empty());

  const float behindLow[3] = {-10.0f, 0.0f, -90.0f};
  const float behindHigh[3] = {10.0f, 10.0f, -60.0f};
  ScreenCover behind = camera.Cover();
  behind.AddBox(behindLow, behindHigh);
  EXPECT_TRUE(PixelsOf(behind).Empty());

  const float roundLow[3] = {-10.0f, 0.0f, -10.0f};
  const float roundHigh[3] = {10.0f, 49.5f, 10.0f}; // ends just under the camera
  ScreenCover round = camera.Cover();
  round.AddBox(roundLow, roundHigh);
  EXPECT_EQ(PixelsOf(round), kView);

  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float infinite = std::numeric_limits<float>::infinity();
  for (const float bad : {nan, infinite}) {
    const float low[3] = {5.0f, 0.0f, 60.0f};
    const float high[3] = {bad, 10.0f, 70.0f};
    ScreenCover box = camera.Cover();
    box.AddBox(low, high);
    EXPECT_EQ(PixelsOf(box), kView);
    float places[4][3] = {{0.0f, 0.0f, 60.0f}, {0.0f, 0.0f, 70.0f}, {5.0f, 0.0f, bad}, {5.0f, 0.0f, 70.0f}};
    const float offsets[4][3] = {{-1.0f, 0.0f, -1.0f}, {1.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 1.0f}, {-1.0f, 0.0f, 1.0f}};
    ScreenCover tiles = camera.Cover();
    tiles.AddTiles(places, offsets);
    EXPECT_EQ(PixelsOf(tiles), kView);
  }
}

TEST(
  ScreenCoverTests,
  RectanglesJoinToTheSmallestRoundBoth
)
{
  const ScreenRect a{10, 20, 30, 40};
  const ScreenRect b{25, 5, 60, 35};
  EXPECT_EQ(a.With(b), (ScreenRect{10, 5, 60, 40}));
  EXPECT_EQ(b.With(a), a.With(b));
  EXPECT_EQ(a.With({}), a);
  EXPECT_EQ(ScreenRect{}.With(a), a);
}
