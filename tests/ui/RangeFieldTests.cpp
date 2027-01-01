// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The range rings sorted into a grid (moho/render/RangeField.h): the grid's answer at a ground point is the one every
// ring together gives, and only cells along an outline list rings.

#include "moho/render/RangeField.h"
#include "moho/render/ScreenCover.h"

#include <random>
#include <vector>

#include <gtest/gtest.h>

namespace
{
  using moho::RangeField;
  using moho::SRangeExtractionPayload;

  constexpr float kRed[4] = {1.0f, 0.0f, 0.0f, 1.0f};
  constexpr float kBlue[4] = {0.0f, 0.0f, 1.0f, 1.0f};

  /**
   * A group of rings (center x, z, inner and outer radius) with bands `band` thick, as the renderer makes them.
   */
  void Add(
    RangeField& field,
    const std::vector<SRangeExtractionPayload>& rings,
    const float band,
    const float color[4],
    const bool keep = false
  )
  {
    std::vector<SRangeExtractionPayload> fills;
    std::vector<SRangeExtractionPayload> edges;
    for (const SRangeExtractionPayload& ring : rings) {
      const float inner = ring.innerRadius <= 0.0f ? 0.0f : ring.innerRadius + band;
      fills.push_back({ring.centerX, ring.centerZ, inner, ring.outerRadius - band});
      edges.push_back({ring.centerX, ring.centerZ, ring.innerRadius, ring.innerRadius + band});
      edges.push_back({ring.centerX, ring.centerZ, ring.outerRadius - band, ring.outerRadius});
    }
    field.AddGroup(fills, edges, color, keep);
  }

  /**
   * Points where the grid and every ring disagree, out of `count` spread over `bounds`.
   */
  int Mismatches(
    const RangeField& field,
    const moho::RangeFieldBounds& bounds,
    const int count,
    int& hits
  )
  {
    std::mt19937 random(7u);
    std::uniform_real_distribution<float> x(bounds.minX, bounds.maxX);
    std::uniform_real_distribution<float> z(bounds.minZ, bounds.maxZ);
    int wrong = 0;
    hits = 0;
    for (int i = 0; i < count; ++i) {
      const float px = x(random);
      const float pz = z(random);
      const int direct = field.GroupAtDirect(px, pz);
      wrong += field.GroupAt(px, pz) != direct ? 1 : 0;
      hits += direct >= 0 ? 1 : 0;
    }
    return wrong;
  }

  TEST(
    RangeField,
    ARingShowsItsBandAndNothingInsideOrOutside
  )
  {
    RangeField field;
    field.Begin();
    Add(field, {{50.0f, 50.0f, 0.0f, 20.0f}}, 1.0f, kRed);
    ASSERT_TRUE(field.Build({0.0f, 0.0f, 100.0f, 100.0f}));
    EXPECT_EQ(field.GroupAt(69.5f, 50.01f), 0);
    EXPECT_EQ(field.GroupAt(68.0f, 50.0f), -1);
    EXPECT_EQ(field.GroupAt(50.0f, 50.0f), -1);
    EXPECT_EQ(field.GroupAt(70.5f, 50.0f), -1);
    EXPECT_EQ(field.GroupAt(-1.0f, 50.0f), -1);
    // most cells hold nothing: the disc's inside and all around it
    const std::size_t cells = static_cast<std::size_t>(field.CellsAcross()) * field.CellsDown();
    EXPECT_LT(field.Cells().size() - cells - 1u, cells / 20u);
  }

  TEST(
    RangeField,
    RingsOfOneGroupMerge
  )
  {
    RangeField field;
    field.Begin();
    Add(field, {{40.0f, 50.0f, 0.0f, 20.0f}, {60.0f, 50.0f, 0.0f, 20.0f}}, 1.0f, kRed);
    ASSERT_TRUE(field.Build({0.0f, 0.0f, 100.0f, 100.0f}));
    EXPECT_EQ(field.GroupAt(59.5f, 50.01f), -1); // the first one's edge, inside the second
    EXPECT_EQ(field.GroupAt(79.5f, 50.01f), 0);
  }

  TEST(
    RangeField,
    ALaterGroupShowsOverAnEarlierOneAndAKeptShapeHidesTheNext
  )
  {
    RangeField field;
    field.Begin();
    Add(field, {{50.0f, 50.0f, 0.0f, 20.0f}}, 1.0f, kRed);
    Add(field, {{50.0f, 50.0f, 0.0f, 20.0f}}, 1.0f, kBlue);
    ASSERT_TRUE(field.Build({0.0f, 0.0f, 100.0f, 100.0f}));
    EXPECT_EQ(field.GroupAt(69.5f, 50.01f), 1);

    field.Begin();
    Add(field, {{50.0f, 50.0f, 0.0f, 20.0f}}, 1.0f, kRed, true);
    Add(field, {{60.0f, 50.0f, 0.0f, 20.0f}}, 1.0f, kBlue);
    Add(field, {{60.0f, 50.0f, 0.0f, 20.0f}}, 1.0f, kRed);
    ASSERT_TRUE(field.Build({0.0f, 0.0f, 100.0f, 100.0f}));
    EXPECT_EQ(field.GroupAt(69.5f, 50.01f), 0); // the kept ring's own band
    EXPECT_EQ(field.GroupAt(79.5f, 50.01f), 2); // the third group isn't held back
    EXPECT_EQ(field.GroupAt(40.5f, 50.01f), 2); // inside the kept shape only the third shows
  }

  TEST(
    RangeField,
    TheGridAnswersAsEveryRingTogetherDoes
  )
  {
    std::mt19937 random(11u);
    std::uniform_real_distribution<float> place(-60.0f, 260.0f);
    std::uniform_real_distribution<float> size(0.5f, 90.0f);
    std::uniform_real_distribution<float> share(0.0f, 1.0f);
    for (const float band : {0.05f, 0.6f, 4.0f, 30.0f}) {
      RangeField field;
      field.Begin();
      for (int group = 0; group < 6; ++group) {
        std::vector<SRangeExtractionPayload> rings;
        for (int i = 0; i < 25; ++i) {
          const float outer = size(random);
          rings.push_back({place(random), place(random), share(random) < 0.5f ? 0.0f : outer * share(random), outer});
        }
        Add(field, rings, band, kRed, group % 2 == 0);
      }
      const moho::RangeFieldBounds bounds{0.0f, 10.0f, 200.0f, 130.0f};
      ASSERT_TRUE(field.Build(bounds));
      int hits = 0;
      EXPECT_EQ(Mismatches(field, bounds, 20000, hits), 0) << "band " << band;
      EXPECT_GT(hits, 0) << "band " << band;
    }
  }

  TEST(
    RangeField,
    CountsTheRingsThatReachIntoView
  )
  {
    RangeField field;
    field.Begin();
    Add(field, {{50.0f, 50.0f, 0.0f, 20.0f}, {500.0f, 50.0f, 0.0f, 20.0f}}, 1.0f, kRed, true);
    Add(field, {{-15.0f, 50.0f, 0.0f, 20.0f}}, 1.0f, kBlue); // holds the kept shapes too, which aren't counted again
    EXPECT_EQ(field.RingsNear({0.0f, 0.0f, 100.0f, 100.0f}), 2u);
    EXPECT_EQ(field.RingsNear({200.0f, 0.0f, 300.0f, 100.0f}), 0u);
  }

  TEST(
    RangeField,
    TellsWhetherAnEdgeShowsInView
  )
  {
    RangeField field;
    field.Begin();
    const moho::RangeFieldBounds view{0.0f, 0.0f, 100.0f, 100.0f};
    EXPECT_FALSE(field.AnyEdgeIn(view));
    Add(field, {{500.0f, 50.0f, 0.0f, 20.0f}}, 1.0f, kRed);  // off to the side
    Add(field, {{50.0f, 50.0f, 0.0f, 400.0f}}, 1.0f, kRed);  // the view lies deep inside
    Add(field, {{-15.0f, -15.0f, 0.0f, 19.0f}}, 1.0f, kRed); // its square reaches the corner, its circle doesn't
    EXPECT_FALSE(field.AnyEdgeIn(view));
    Add(field, {{110.0f, 50.0f, 0.0f, 20.0f}}, 1.0f, kBlue);
    EXPECT_TRUE(field.AnyEdgeIn(view));
    // whatever a pixel of the view can find is never left out
    field.Begin();
    Add(field, {{50.0f, 50.0f, 0.0f, 70.0f}}, 1.0f, kBlue); // only the corners reach the edge
    ASSERT_TRUE(field.Build(view));
    EXPECT_EQ(field.GroupAt(0.4f, 0.4f) >= 0, field.GroupAtDirect(0.4f, 0.4f) >= 0);
    EXPECT_TRUE(field.AnyEdgeIn(view));
  }

  TEST(
    RangeField,
    CoversEveryPointOfItsEdgesAndNoFills
  )
  {
    // From high above, a unit of ground 10 pixels wide, (50, 50) in the middle of a view 1000 pixels wide.
    constexpr float kMatrix[16] = {
      0.02f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.02f, 0.0f, 0.0f, -1.0f, -1.0f, 0.0f, 1.0f
    };
    constexpr float kEye[3] = {50.0f, 10000.0f, 50.0f};
    const auto pixels = [&](const RangeField& field) {
      moho::ScreenCover cover(kMatrix, kEye);
      field.CoverEdges(cover, -300.0f, 300.0f);
      return cover.Pixels(0, 0, 1000, 1000);
    };
    RangeField field;
    field.Begin();
    EXPECT_TRUE(pixels(field).Empty());
    Add(field, {{500.0f, 50.0f, 0.0f, 20.0f}}, 1.0f, kRed);
    EXPECT_TRUE(pixels(field).Empty()); // off to the side
    const std::vector<SRangeExtractionPayload> disc{{20.0f, 20.0f, 0.0f, 15.0f}};
    field.AddGroup(disc, {}, kRed, false);
    EXPECT_TRUE(pixels(field).Empty()); // a fill alone draws nothing
    Add(field, {{40.0f, 60.0f, 0.0f, 10.0f}, {55.0f, 65.0f, 2.0f, 8.0f}}, 1.0f, kBlue);
    const moho::ScreenRect rect = pixels(field);
    EXPECT_LT(rect.right - rect.left, 360); // 33 units and the room
    EXPECT_LT(rect.bottom - rect.top, 260);
    int hits = 0;
    int outside = 0;
    for (int y = 0; y < 1000; ++y) {
      for (int x = 0; x < 1000; ++x) {
        if (field.GroupAtDirect((x + 0.5f) * 0.1f, (1000 - y - 0.5f) * 0.1f) >= 0) {
          ++hits;
          outside += x < rect.left || x >= rect.right || y < rect.top || y >= rect.bottom ? 1 : 0;
        }
      }
    }
    EXPECT_GT(hits, 1000);
    EXPECT_EQ(outside, 0);
  }

  TEST(
    RangeField,
    NothingInViewBuildsNothing
  )
  {
    RangeField field;
    field.Begin();
    EXPECT_FALSE(field.Build({0.0f, 0.0f, 10.0f, 10.0f}));
    Add(field, {{500.0f, 500.0f, 0.0f, 20.0f}}, 1.0f, kRed);
    EXPECT_FALSE(field.Build({0.0f, 0.0f, 10.0f, 10.0f}));
    EXPECT_FALSE(field.Build({5.0f, 5.0f, 5.0f, 9.0f}));
    // the view inside one ring's fill
    field.Begin();
    Add(field, {{5.0f, 5.0f, 0.0f, 100.0f}}, 1.0f, kRed);
    EXPECT_FALSE(field.Build({0.0f, 0.0f, 10.0f, 10.0f}));
  }
} // namespace
