// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Where the head was drawn into since its clear (src/moho/render/HeadDraws.h, ren_HdrBeginRect): the pixels of the
// interface's pictures lie in the rectangle, a draw that doesn't say its place makes it unknown, and points that can't
// be measured take the whole view. Header only.

#include <limits>
#include <optional>

#include <gtest/gtest.h>

#include "moho/render/HeadDraws.h"

namespace
{
  using moho::HeadDraws;
  using moho::PointsCover;
  using moho::ScreenRect;

  constexpr int kRoom = moho::ScreenCover::kRoom;
  constexpr ScreenRect kView{0, 0, 1920, 1080};

  struct Point
  {
    float mX, mY, mZ;
  };

  /**
   * The interface's own matrix for row vectors: its units are the view's pixels, down is positive.
   */
  constexpr float kPixels[16] = {
    2.0f / 1920.0f,
    0.0f,
    0.0f,
    0.0f, //
    0.0f,
    -2.0f / 1080.0f,
    0.0f,
    0.0f, //
    0.0f,
    0.0f,
    1.0f,
    0.0f, //
    -1.0f,
    1.0f,
    0.0f,
    1.0f, //
  };

  [[nodiscard]] ScreenRect Quad(
    const float left,
    const float top,
    const float right,
    const float bottom,
    const ScreenRect& view = kView
  )
  {
    const Point points[4] = {{left, top, 0.0f}, {right, top, 0.0f}, {right, bottom, 0.0f}, {left, bottom, 0.0f}};
    return PointsCover(kPixels, points, 4U, view);
  }
} // namespace

TEST(
  HeadDraws,
  APictureTakesItsOwnPixelsAndSomeRoom
)
{
  const ScreenRect rect = Quad(100.0f, 200.0f, 420.0f, 500.0f);
  EXPECT_LE(rect.left, 100 - kRoom + 1);
  EXPECT_GE(rect.left, 100 - kRoom - 1);
  EXPECT_LE(rect.top, 200 - kRoom + 1);
  EXPECT_GE(rect.top, 200 - kRoom - 1);
  EXPECT_GE(rect.right, 420 + kRoom - 1);
  EXPECT_LE(rect.right, 420 + kRoom + 1);
  EXPECT_GE(rect.bottom, 500 + kRoom - 1);
  EXPECT_LE(rect.bottom, 500 + kRoom + 1);
}

TEST(
  HeadDraws,
  APictureOverTheEdgeIsCutToTheViewAndOneBesideItIsEmpty
)
{
  const ScreenRect over = Quad(-300.0f, 900.0f, 60.0f, 1400.0f);
  EXPECT_EQ(over.left, 0);
  EXPECT_EQ(over.bottom, 1080);
  EXPECT_GE(over.right, 60);
  EXPECT_LE(over.top, 900);
  EXPECT_TRUE(Quad(-300.0f, 0.0f, -100.0f, 1080.0f).Empty());
  EXPECT_TRUE(Quad(1.0e9f, 0.0f, 2.0e9f, 10.0f).Empty());
  EXPECT_EQ(Quad(-1.0e9f, -1.0e9f, 1.0e9f, 1.0e9f), kView);
}

TEST(
  HeadDraws,
  AViewWithItsOwnPlaceMovesTheRectangle
)
{
  const ScreenRect rect = Quad(960.0f, 540.0f, 1920.0f, 1080.0f, ScreenRect{100, 50, 1060, 590});
  EXPECT_LE(rect.left, 100 + 480);
  EXPECT_GE(rect.left, 100 + 480 - kRoom - 1);
  EXPECT_LE(rect.top, 50 + 270);
  EXPECT_EQ(rect.right, 1060);
  EXPECT_EQ(rect.bottom, 590);
}

TEST(
  HeadDraws,
  PointsThatCannotBeMeasuredTakeTheWholeView
)
{
  const float kNan = std::numeric_limits<float>::quiet_NaN();
  const float kFar = std::numeric_limits<float>::infinity();
  EXPECT_EQ(Quad(100.0f, kNan, 200.0f, 300.0f), kView);
  EXPECT_EQ(Quad(100.0f, 100.0f, kFar, 300.0f), kView);
  // w is the depth here, so the first point lies behind the eye
  constexpr float kDeep[16] = {
    1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f
  };
  const Point behind[3] = {{0.0f, 0.0f, -1.0f}, {0.1f, 0.0f, 2.0f}, {0.0f, 0.1f, 2.0f}};
  EXPECT_EQ(PointsCover(kDeep, behind, 3U, kView), kView);
  EXPECT_NE(PointsCover(kDeep, behind + 1, 2U, kView), kView);
  EXPECT_TRUE(PointsCover(kDeep, behind, 0U, kView).Empty());
}

TEST(
  HeadDraws,
  QuadsTakeTheRectangleRoundAllOfThem
)
{
  struct UiQuad
  {
    float mX[4], mY[4], mZ;
  };
  // the second is turned, so its corners are not the rectangle's
  const UiQuad quads[3] = {
    {{100.0f, 420.0f, 420.0f, 100.0f}, {200.0f, 200.0f, 500.0f, 500.0f}, 0.0f},
    {{700.0f, 800.0f, 700.0f, 600.0f}, {300.0f, 400.0f, 500.0f, 400.0f}, 0.0f},
    {{-90.0f, -50.0f, -50.0f, -90.0f}, {10.0f, 10.0f, 50.0f, 50.0f}, 0.0f}, // beside the view
  };
  EXPECT_TRUE(moho::QuadsCover(kPixels, quads, 0U, kView).Empty());
  EXPECT_EQ(moho::QuadsCover(kPixels, quads, 1U, kView), Quad(100.0f, 200.0f, 420.0f, 500.0f));
  EXPECT_EQ(moho::QuadsCover(kPixels, quads, 3U, kView), Quad(100.0f, 200.0f, 800.0f, 500.0f));
  const UiQuad broken{
    {100.0f, std::numeric_limits<float>::quiet_NaN(), 420.0f, 100.0f}, {200.0f, 200.0f, 500.0f, 500.0f}, 0.0f
  };
  EXPECT_EQ(moho::QuadsCover(kPixels, &broken, 1U, kView), kView);
}

TEST(
  HeadDraws,
  EveryDrawMustSayItsPlace
)
{
  HeadDraws draws;
  EXPECT_FALSE(draws.Watching());
  draws.Start(7U);
  EXPECT_TRUE(draws.Watching());
  ASSERT_TRUE(draws.Part(7U).has_value());
  EXPECT_TRUE(draws.Part(7U)->Empty());
  EXPECT_FALSE(draws.Part(8U).has_value()); // a draw that said nothing

  draws.Note(1U, ScreenRect{10, 20, 30, 40});
  draws.Note(1U, ScreenRect{100, 5, 130, 25});
  draws.Note(0U, kView); // not drawn after all
  EXPECT_FALSE(draws.Part(7U).has_value());
  EXPECT_FALSE(draws.Part(10U).has_value());
  EXPECT_EQ(draws.Part(9U), std::optional<ScreenRect>(ScreenRect{10, 5, 130, 40}));
  draws.Stop();
  EXPECT_FALSE(draws.Watching());
  EXPECT_TRUE(draws.Part(9U).has_value());

  draws.Start(2U); // the next frame
  ASSERT_TRUE(draws.Part(2U).has_value());
  EXPECT_TRUE(draws.Part(2U)->Empty());
}
