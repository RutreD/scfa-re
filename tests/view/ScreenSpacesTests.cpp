// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The sizes of a frame and the ways between them (src/scfa/view/ScreenSpaces.h): where a picture of its own resolution
// stands in the window, and which of its pixels the mouse is over. No window and no graphics card.

#include "scfa/view/ScreenSpaces.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <ostream>
#include <vector>

namespace scfa::view
{
  void PrintTo(
    const Point& point,
    std::ostream* const out
  )
  {
    *out << point.x << "," << point.y;
  }

  void PrintTo(
    const Area& area,
    std::ostream* const out
  )
  {
    *out << area.width << "x" << area.height << " at " << area.x << "," << area.y;
  }
} // namespace scfa::view

namespace
{
  using scfa::view::Area;
  using scfa::view::Extent;
  using scfa::view::Point;
  using scfa::view::ScreenSpaces;

  const std::vector<Extent> kWindows =
    {{3840, 2160}, {2560, 1440}, {1920, 1080}, {1920, 1200}, {3440, 1440}, {1080, 1920}, {1366, 768}, {1280, 720}};
  const std::vector<Extent> kPictures = {
    {3840, 2160},
    {2560, 1440},
    {1920, 1080},
    {1920, 1200},
    {1680, 1050},
    {1600, 900},
    {1366, 768},
    {1360, 768},
    {1280, 1024},
    {1280, 720},
    {1024, 768},
    {800, 600},
    {2560, 1080},
    {720, 1280},
    {1, 1}
  };

  /**
   * Every picture in every window: larger, smaller, of another shape.
   */
  template <class Check>
  void ForEachPair(
    const Check check
  )
  {
    for (const Extent& window : kWindows) {
      for (const Extent& picture : kPictures) {
        const testing::ScopedTrace trace(
          __FILE__,
          __LINE__,
          testing::Message() << picture.width << "x" << picture.height << " in " << window.width << "x" << window.height
        );
        check(ScreenSpaces(window, picture));
      }
    }
  }
} // namespace

TEST(
  ScreenSpaces,
  APictureOfTheWindowsShapeFillsIt
)
{
  EXPECT_EQ(ScreenSpaces({3840, 2160}, {2560, 1440}).PictureArea(), (Area{0, 0, 3840, 2160}));
  EXPECT_FLOAT_EQ(ScreenSpaces({3840, 2160}, {2560, 1440}).Enlargement(), 1.5f);
  EXPECT_EQ(ScreenSpaces({1920, 1080}, {3840, 2160}).PictureArea(), (Area{0, 0, 1920, 1080}));
  EXPECT_EQ(ScreenSpaces({1366, 768}, {1280, 720}).PictureArea(), (Area{0, 0, 1366, 768}))
    << "its shape to the nearest pixel";
  EXPECT_EQ(ScreenSpaces({768, 1366}, {720, 1280}).PictureArea(), (Area{0, 0, 768, 1366})) << "and upright";
  // The other way round, where one of the picture's pixels is more than one of the window's.
  for (const Extent& window : std::vector<Extent>{{1920, 1080}, {2560, 1440}, {3840, 2160}}) {
    EXPECT_EQ(ScreenSpaces(window, {1366, 768}).PictureArea(), (Area{0, 0, window.width, window.height}));
    EXPECT_EQ(
      ScreenSpaces({window.height, window.width}, {768, 1366}).PictureArea(), (Area{0, 0, window.height, window.width})
    );
  }
  EXPECT_EQ(ScreenSpaces({1920, 1080}, {5760, 3241}).PictureArea(), (Area{0, 0, 1920, 1080})) << "and made smaller";
  EXPECT_EQ(ScreenSpaces({1080, 1920}, {3241, 5760}).PictureArea(), (Area{0, 0, 1080, 1920}));
  EXPECT_EQ(ScreenSpaces({1920, 1080}, {1360, 768}).PictureArea(), (Area{3, 0, 1913, 1080})) << "a shape of its own";
}

TEST(
  ScreenSpaces,
  AnotherShapeGetsBarsOnTwoSides
)
{
  EXPECT_EQ(ScreenSpaces({3840, 2160}, {1024, 768}).PictureArea(), (Area{480, 0, 2880, 2160}));
  EXPECT_EQ(ScreenSpaces({3840, 2160}, {1920, 1200}).PictureArea(), (Area{192, 0, 3456, 2160}));
  EXPECT_EQ(ScreenSpaces({3840, 2160}, {2560, 1080}).PictureArea(), (Area{0, 270, 3840, 1620}));
  EXPECT_EQ(ScreenSpaces({1920, 1200}, {2560, 1440}).PictureArea(), (Area{0, 60, 1920, 1080}));

  const ScreenSpaces spaces({3840, 2160}, {1024, 768});
  EXPECT_FALSE(spaces.ShowsPicture({479, 1000}));
  EXPECT_TRUE(spaces.ShowsPicture({480, 0}));
  EXPECT_TRUE(spaces.ShowsPicture({3359, 2159}));
  EXPECT_FALSE(spaces.ShowsPicture({3360, 1000}));
  EXPECT_FALSE(spaces.ShowsPicture({1000, 2160}));
}

TEST(
  ScreenSpaces,
  TheAreaIsTheLargestThatFits
)
{
  ForEachPair([](const ScreenSpaces& spaces) {
    const Area area = spaces.PictureArea();
    const Extent window = spaces.Window();
    EXPECT_TRUE(area.width == window.width || area.height == window.height);
    EXPECT_GE(area.x, 0);
    EXPECT_GE(area.y, 0);
    EXPECT_LE(area.x + area.width, window.width);
    EXPECT_LE(area.y + area.height, window.height);
    // Its own shape to the pixel: a side is the other's share, at most half a pixel off. Where it fills the window that
    // may be one of the picture's pixels.
    const auto hasShapeOf = [](const Extent& size, const Extent& other) {
      const double wide = static_cast<double>(size.height) * other.width / other.height;
      const double high = static_cast<double>(size.width) * other.height / other.width;
      return std::abs(size.width - wide) <= 0.5 || std::abs(size.height - high) <= 0.5;
    };
    const Extent shown{area.width, area.height};
    EXPECT_TRUE(hasShapeOf(shown, spaces.Picture()) || (shown == window && hasShapeOf(spaces.Picture(), window)));
    // In the middle, to the pixel.
    EXPECT_LE(window.width - area.width - 2 * area.x, 1);
    EXPECT_LE(window.height - area.height - 2 * area.y, 1);
  });
}

TEST(
  ScreenSpaces,
  TheFirstAndTheLastPixelAreReachedAndTheBarsAreBeside
)
{
  ForEachPair([](const ScreenSpaces& spaces) {
    const Area area = spaces.PictureArea();
    const Point last{spaces.Picture().width - 1, spaces.Picture().height - 1};
    const Point lower{area.x + area.width - 1, area.y + area.height - 1};
    EXPECT_EQ(spaces.ToPicture({area.x, area.y}), (Point{0, 0}));
    EXPECT_EQ(spaces.ToPicture(lower), last);
    // A drag that leaves the picture goes on outside it, as it does past a window's edge.
    const Point before = spaces.ToPicture({area.x - area.width, area.y - area.height});
    EXPECT_LT(before.x, 0);
    EXPECT_LT(before.y, 0);
    const Point after = spaces.ToPicture({lower.x + area.width, lower.y + area.height});
    EXPECT_GT(after.x, last.x);
    EXPECT_GT(after.y, last.y);
    // A bar belongs to the edge it lies at.
    EXPECT_EQ(spaces.ToNearestInPicture({area.x - 1, lower.y}), (Point{0, last.y}));
    EXPECT_EQ(spaces.ToNearestInPicture({lower.x + area.width, area.y - area.height}), (Point{last.x, 0}));
  });
}

TEST(
  ScreenSpaces,
  APixelGoesThereAndComesBack
)
{
  // The smaller of the two pictures of a place has one pixel for it, the larger one several: from the smaller one to
  // the larger and back.
  ForEachPair([](const ScreenSpaces& spaces) {
    const Area area = spaces.PictureArea();
    const Extent picture = spaces.Picture();
    int lost = 0;
    if (area.width >= picture.width) {
      for (int x = 0; x < picture.width; ++x) {
        lost += spaces.ToPicture(spaces.ToWindow({x, 0})).x != x ? 1 : 0;
      }
    } else {
      for (int x = 0; x < area.width; ++x) {
        lost += spaces.ToWindow(spaces.ToPicture({area.x + x, area.y})).x != area.x + x ? 1 : 0;
      }
    }
    if (area.height >= picture.height) {
      for (int y = 0; y < picture.height; ++y) {
        lost += spaces.ToPicture(spaces.ToWindow({0, y})).y != y ? 1 : 0;
      }
    } else {
      for (int y = 0; y < area.height; ++y) {
        lost += spaces.ToWindow(spaces.ToPicture({area.x, area.y + y})).y != area.y + y ? 1 : 0;
      }
    }
    EXPECT_EQ(lost, 0);
  });
}

TEST(
  ScreenSpaces,
  APartOfThePictureStandsInTheWindow
)
{
  EXPECT_EQ(ScreenSpaces({3840, 2160}, {2560, 1440}).AreaInWindow({100, 200, 300, 20}), (Area{150, 300, 450, 30}));
  EXPECT_EQ(ScreenSpaces({3840, 2160}, {960, 720}).AreaInWindow({0, 0, 960, 720}), (Area{481, 1, 2880, 2160}))
    << "between the bars, from the middle of the first pixel";
  EXPECT_EQ(ScreenSpaces({1920, 1080}, {1920, 1080}).AreaInWindow({7, 8, 9, 10}), (Area{7, 8, 9, 10}));
}

TEST(
  ScreenSpaces,
  TheInterfaceIsAsLargeOnTheDisplayAsWithoutTheFit
)
{
  const Extent window{3840, 2160};
  EXPECT_FLOAT_EQ(ScreenSpaces(window, window).ScaleInPicture(1.5f), 1.5f);
  EXPECT_FLOAT_EQ(ScreenSpaces(window, {2560, 1440}).ScaleInPicture(1.5f), 1.0f) << "enlarging the picture does it all";
  EXPECT_FLOAT_EQ(ScreenSpaces(window, {1920, 1080}).ScaleInPicture(2.5f), 1.25f);
  EXPECT_FLOAT_EQ(ScreenSpaces(window, {3200, 1800}).ScaleInPicture(2.0f), 2.0f / 1.2f);
  EXPECT_FLOAT_EQ(ScreenSpaces(window, {5120, 2880}).ScaleInPicture(1.5f), 2.0f) << "a picture that is made smaller";
  EXPECT_FLOAT_EQ(ScreenSpaces(window, {1024, 768}).ScaleInPicture(1.5f), 1.0f) << "no smaller than drawn";
  EXPECT_FLOAT_EQ(ScreenSpaces().ScaleInPicture(1.5f), 1.5f) << "before there is a window";
}

TEST(
  ScreenSpaces,
  APictureOfTheWindowsSizeChangesNoPlace
)
{
  const ScreenSpaces same({1920, 1080}, {1920, 1080});
  EXPECT_FALSE(same.Fitted());
  EXPECT_TRUE(ScreenSpaces({1920, 1080}, {1280, 720}).Fitted());
  EXPECT_FLOAT_EQ(same.Enlargement(), 1.0f);
  // Outside as well, where a second window's places are; and before there is any window.
  for (const Point& point : std::vector<Point>{{0, 0}, {700, 400}, {1919, 1079}, {-1, -5}, {4000, 3000}}) {
    EXPECT_EQ(same.ToPicture(point), point);
    EXPECT_EQ(same.ToWindow(point), point);
    EXPECT_EQ(ScreenSpaces().ToPicture(point), point);
    EXPECT_EQ(ScreenSpaces().ToWindow(point), point);
  }
  EXPECT_FALSE(ScreenSpaces().Fitted());
}

TEST(
  ScreenSpaces,
  AWindowWithoutAreaIsNoDivisionByZero
)
{
  const ScreenSpaces minimized({0, 0}, {1920, 1080});
  EXPECT_EQ(minimized.PictureArea(), (Area{0, 0, 0, 0}));
  EXPECT_EQ(minimized.ToPicture({5, 7}), (Point{5, 7}));
  EXPECT_EQ(minimized.ToPicture({-1, -1}), (Point{-1, -1}));
  EXPECT_FALSE(minimized.ShowsPicture({0, 0}));
  EXPECT_FLOAT_EQ(ScreenSpaces({1920, 1080}, {0, 0}).Enlargement(), 1.0f);
}

TEST(
  ScreenSpaces,
  AnAreaOfTheWindowIsAsLargeOnTheScreenAsTheWindowSystemMeasuresIt
)
{
  using scfa::view::ToScreenUnits;
  const Area whole{0, 0, 3024, 1964};
  EXPECT_EQ(ToScreenUnits(whole, {0, 0}, 2.0f), (Area{0, 0, 1512, 982})) << "the full screen of a Retina display";
  EXPECT_EQ(ToScreenUnits(whole, {-1512, 40}, 2.0f), (Area{-1512, 40, 1512, 982})) << "a display left of the first";
  EXPECT_EQ(ToScreenUnits(whole, {100, 50}, 1.0f), (Area{100, 50, 3024, 1964}));
  EXPECT_EQ(ToScreenUnits({480, 0, 2880, 2160}, {0, 0}, 2.0f), (Area{240, 0, 1440, 1080})) << "between two bars";
  EXPECT_EQ(ToScreenUnits(whole, {7, 9}, 0.0f), (Area{7, 9, 3024, 1964})) << "a density that is not known";
}
