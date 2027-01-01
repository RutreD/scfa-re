// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the interface's vector shapes (moho/ui/UiShape.h), whose distance and
// shading the GPU repeats line by line.

#include <algorithm>
#include <cmath>
#include <vector>

#include <gtest/gtest.h>

#include "moho/ui/UiShape.h"

namespace
{
  using moho::UiShapeBuild;
  using moho::UiShapeDistance;
  using moho::UiShapeGpu;
  using moho::UiShapeKind;
  using moho::UiShapeLayer;
  using moho::UiShapeQuad;
  using moho::UiShapeShade;

  UiShapeGpu Box(
    const float w,
    const float h
  )
  {
    UiShapeGpu s;
    s.mOriginX = 10.0f;
    s.mOriginY = 10.0f;
    s.mSizeX = w;
    s.mSizeY = h;
    s.mKind = static_cast<std::uint32_t>(UiShapeKind::Box);
    return s;
  }

  TEST(
    UiShape,
    BoxDistanceIsSignedFromTheOutline
  )
  {
    const UiShapeGpu s = Box(100.0f, 40.0f);
    EXPECT_FLOAT_EQ(UiShapeDistance(s, 60.0f, 30.0f), -20.0f); // centre: half the height inside
    EXPECT_FLOAT_EQ(UiShapeDistance(s, 60.0f, 10.0f), 0.0f);   // on the top edge
    EXPECT_FLOAT_EQ(UiShapeDistance(s, 60.0f, 5.0f), 5.0f);    // above it
    EXPECT_FLOAT_EQ(UiShapeDistance(s, 115.0f, 30.0f), 5.0f);  // right of the right edge
  }

  TEST(
    UiShape,
    CutCornerRemovesTheCorner
  )
  {
    UiShapeGpu s = Box(100.0f, 40.0f);
    s.mCorners[0] = 8.0f;                                       // top left
    EXPECT_GT(UiShapeDistance(s, 11.0f, 11.0f), 0.0f);          // the corner itself is cut away
    EXPECT_NEAR(UiShapeDistance(s, 14.0f, 14.0f), 0.0f, 1e-4f); // on the cut: x + y = 8 from the corner
    EXPECT_LT(UiShapeDistance(s, 109.0f, 11.0f), 0.0f);         // the top right corner stays
  }

  TEST(
    UiShape,
    RoundCornerKeepsItsRadius
  )
  {
    UiShapeGpu s = Box(100.0f, 40.0f);
    s.mCorners[2] = -10.0f; // bottom right, rounded
    // The box's corner point is sqrt(2) * r - r from the arc.
    EXPECT_NEAR(UiShapeDistance(s, 110.0f, 50.0f), std::sqrt(2.0f) * 10.0f - 10.0f, 1e-4f);
    EXPECT_NEAR(UiShapeDistance(s, 100.0f, 50.0f), 0.0f, 1e-4f); // the arc's lowest point
  }

  TEST(
    UiShape,
    NotchesCutTheTopAndBottomMiddle
  )
  {
    UiShapeGpu s = Box(200.0f, 60.0f);
    EXPECT_LT(UiShapeDistance(s, 110.0f, 12.0f), 0.0f);
    s.mNotchHalf = 30.0f;
    s.mNotchDepth = 4.0f;
    EXPECT_GT(UiShapeDistance(s, 110.0f, 12.0f), 0.0f);          // inside the top notch
    EXPECT_GT(UiShapeDistance(s, 110.0f, 68.0f), 0.0f);          // and the bottom one
    EXPECT_NEAR(UiShapeDistance(s, 110.0f, 14.0f), 0.0f, 1e-4f); // the notch's floor
    EXPECT_LT(UiShapeDistance(s, 20.0f, 12.0f), 0.0f);           // the edge away from the middle is untouched
  }

  TEST(
    UiShape,
    LineDistanceIsFromItsCentre
  )
  {
    UiShapeGpu s;
    s.mKind = static_cast<std::uint32_t>(UiShapeKind::Line) | (3u << 8u);
    const float points[6] = {0.0f, 0.0f, 10.0f, 0.0f, 10.0f, 10.0f};
    for (int i = 0; i < 6; ++i) {
      s.mPoints[i] = points[i];
    }
    EXPECT_FLOAT_EQ(UiShapeDistance(s, 5.0f, 3.0f), 3.0f);
    EXPECT_FLOAT_EQ(UiShapeDistance(s, 13.0f, 5.0f), 3.0f);  // beside the second segment
    EXPECT_FLOAT_EQ(UiShapeDistance(s, 10.0f, 14.0f), 4.0f); // past its end
  }

  TEST(
    UiShape,
    BuildScalesInsetsAndLeavesRoomForTheGlow
  )
  {
    UiShapeLayer layer;
    layer.mInset[0] = 10.0f;
    layer.mInset[1] = 5.0f;
    layer.mCorners[0] = 4.0f;
    layer.mCoreWidth = 2.0f;
    layer.mGlowColor = 0xFF8ED3DEu;
    layer.mHaloWidth = 6.0f;
    UiShapeQuad quad;
    ASSERT_TRUE(UiShapeBuild(layer, 100.0f, 200.0f, 300.0f, 260.0f, 2.0f, quad));
    EXPECT_FLOAT_EQ(quad.mShape.mSizeX, 200.0f - 20.0f);
    EXPECT_FLOAT_EQ(quad.mShape.mSizeY, 60.0f - 10.0f);
    EXPECT_FLOAT_EQ(quad.mShape.mCorners[0], 8.0f);
    // The quad covers the box plus what the halo reaches beyond it.
    const float reach = quad.mShape.mOriginX;
    EXPECT_GT(reach, quad.mShape.mCoreWidth * 0.5f + quad.mShape.mHaloWidth * 0.5f);
    EXPECT_FLOAT_EQ(quad.mLeft, 120.0f - reach);
    EXPECT_FLOAT_EQ(quad.mTop, 210.0f - reach);
    EXPECT_FLOAT_EQ(quad.mRight, 300.0f + reach);
    // Nothing is drawn for a box its insets turn inside out.
    layer.mInset[2] = 200.0f;
    EXPECT_FALSE(UiShapeBuild(layer, 100.0f, 200.0f, 300.0f, 260.0f, 2.0f, quad));
  }

  TEST(
    UiShape,
    LinePointsFollowTheirAnchor
  )
  {
    UiShapeLayer layer;
    layer.mKind = UiShapeKind::Line;
    layer.mPointCount = 2;
    layer.mPoints[0] = -4.0f;
    layer.mPoints[1] = 0.0f;
    layer.mPoints[2] = -4.0f;
    layer.mPoints[3] = 20.0f;
    layer.mAnchors[0] = 1.0f; // both points measured from the right edge
    layer.mAnchors[2] = 1.0f;
    layer.mCoreWidth = 2.0f;
    layer.mCoreColor = 0xFFFFFFFFu;
    UiShapeQuad quad;
    ASSERT_TRUE(UiShapeBuild(layer, 0.0f, 0.0f, 100.0f, 50.0f, 1.0f, quad));
    EXPECT_FLOAT_EQ(quad.mLeft + quad.mShape.mPoints[0], 96.0f);
    EXPECT_FLOAT_EQ(quad.mTop + quad.mShape.mPoints[3], 20.0f);
  }

  TEST(
    UiShape,
    ShadeFillsInsideWithItsGradientAndNothingFarOutside
  )
  {
    UiShapeGpu s = Box(100.0f, 40.0f);
    s.mFillTop = 0xFF000000u | 0x00FF0000u;    // red
    s.mFillBottom = 0xFF000000u | 0x000000FFu; // blue
    float rgba[4];
    UiShapeShade(s, 60.0f, 11.0f, rgba);
    EXPECT_GT(rgba[0], 0.9f);
    EXPECT_NEAR(rgba[3], 1.0f, 1e-4f);
    UiShapeShade(s, 60.0f, 49.0f, rgba);
    EXPECT_GT(rgba[2], 0.9f);
    UiShapeShade(s, 60.0f, 2.0f, rgba);
    EXPECT_FLOAT_EQ(rgba[3], 0.0f);
  }

  TEST(
    UiShape,
    TubeLightsTheOutline
  )
  {
    UiShapeGpu s = Box(100.0f, 40.0f);
    s.mCoreWidth = 2.0f;
    s.mHaloWidth = 6.0f;
    s.mGlow = 1.0f;
    s.mCoreColor = 0xFFF2FDFFu;
    s.mGlowColor = 0xFF8ED3DEu;
    float onEdge[4];
    float nearEdge[4];
    float far[4];
    UiShapeShade(s, 60.0f, 10.0f, onEdge);
    UiShapeShade(s, 60.0f, 6.0f, nearEdge);
    UiShapeShade(s, 60.0f, 30.0f, far);
    EXPECT_NEAR(onEdge[3], 1.0f, 1e-3f); // the core is opaque on the outline
    EXPECT_GT(nearEdge[3], 0.05f);       // the halo glows beside it
    EXPECT_LT(nearEdge[3], onEdge[3]);
    EXPECT_FLOAT_EQ(far[3], 0.0f); // no fill: the middle stays clear
  }

  TEST(
    UiShape,
    ScanLinesAreOnePixelEveryPeriod
  )
  {
    UiShapeGpu s = Box(100.0f, 40.0f);
    s.mFillTop = s.mFillBottom = 0x80000000u;
    s.mScanColor = 0x40FFFFFFu;
    s.mScanPeriod = 3.0f;
    float line[4];
    float between[4];
    UiShapeShade(s, 60.0f, 22.5f, line);    // 12.5 px into the box: 0.5 px into its period
    UiShapeShade(s, 60.0f, 24.0f, between); // 2 px into it
    EXPECT_GT(line[0], 0.2f);               // the white line shows over the black fill
    EXPECT_FLOAT_EQ(between[0], 0.0f);
    EXPECT_GT(line[3], between[3]);
  }

  TEST(
    UiShape,
    PlainLineKeepsItsOwnAlpha
  )
  {
    UiShapeGpu s;
    s.mKind = static_cast<std::uint32_t>(UiShapeKind::Line) | (2u << 8u);
    s.mPoints[2] = 100.0f;
    s.mCoreWidth = 2.0f;
    s.mCoreColor = 0xB36A98A2u; // 0.7 alpha
    float rgba[4];
    UiShapeShade(s, 50.0f, 0.0f, rgba);
    EXPECT_NEAR(rgba[3], 179.0f / 255.0f, 1e-3f);
  }

  TEST(
    UiShape,
    ShadowIsAGaussianBlurOfTheShape
  )
  {
    UiShapeGpu s = Box(100.0f, 40.0f);
    s.mShadowBlur = 7.0f;
    s.mShadowAlpha = 0.6f;
    float onOutline[4];
    float deep[4];
    float far[4];
    UiShapeShade(s, 60.0f, 10.0f, onOutline);
    UiShapeShade(s, 60.0f, 30.0f, deep);
    UiShapeShade(s, 60.0f, -40.0f, far);
    EXPECT_NEAR(onOutline[3], 0.3f, 2e-3f); // a blurred edge is half covered on the outline
    EXPECT_NEAR(deep[3], 0.6f, 2e-3f);      // 20 px inside, three standard deviations: full
    EXPECT_LT(far[3], 1e-3f);
  }

  TEST(
    UiShape,
    ThreeStopFillPassesThroughItsMiddle
  )
  {
    UiShapeGpu s = Box(100.0f, 40.0f);
    s.mFillTop = 0xFF000000u;
    s.mFillMid = 0xFFFFFFFFu;
    s.mFillBottom = 0xFF000000u;
    s.mFillMidAt = 0.5f;
    float middle[4];
    float nearTop[4];
    UiShapeShade(s, 60.0f, 30.0f, middle);
    UiShapeShade(s, 60.0f, 12.0f, nearTop);
    EXPECT_NEAR(middle[0], 1.0f, 1e-3f);
    EXPECT_LT(nearTop[0], 0.2f);
  }

  TEST(
    UiShape,
    RimShadesInsideTheOutlineOnly
  )
  {
    UiShapeGpu s = Box(100.0f, 40.0f);
    s.mEdgeColor = 0x47000000u; // the glass's dark rim
    s.mEdgeWidth = 9.0f;
    float inRim[4];
    float pastRim[4];
    float outside[4];
    UiShapeShade(s, 60.0f, 12.0f, inRim);   // 2 px inside
    UiShapeShade(s, 60.0f, 20.0f, pastRim); // 10 px inside: past the 4.5 px half width
    UiShapeShade(s, 60.0f, 8.0f, outside);  // 2 px outside: the rim stays inside
    EXPECT_NEAR(inRim[3], 0x47 / 255.0f, 1e-3f);
    EXPECT_FLOAT_EQ(pastRim[3], 0.0f);
    EXPECT_FLOAT_EQ(outside[3], 0.0f);
  }

  TEST(
    UiShape,
    BlurredHaloFadesSmoothlyAway
  )
  {
    UiShapeGpu s;
    s.mKind = static_cast<std::uint32_t>(UiShapeKind::Line) | (2u << 8u);
    s.mPoints[2] = 100.0f;
    s.mGlowColor = 0xFFFFFFFFu;
    s.mGlow = 1.0f;
    s.mHaloWidth = 6.0f;
    s.mHaloBlur = 3.4f;
    float previous = 2.0f;
    for (int i = 0; i <= 16; ++i) {
      float rgba[4];
      UiShapeShade(s, 50.0f, static_cast<float>(i), rgba);
      EXPECT_LE(rgba[3], previous + 1e-6f);
      previous = rgba[3];
    }
    EXPECT_LT(previous, 0.01f);
  }

  TEST(
    UiShape,
    PlotSpreadsValuesAcrossTheControl
  )
  {
    moho::UiPlot plot;
    plot.mValues = {0.0f, 5.0f, 10.0f, 20.0f};
    plot.mTop = 10.0f;
    plot.mSlots = 5; // one empty place at the left
    plot.mLineColor = 0xffffffffu;
    plot.mFillColor = 0x40ffffffu;
    std::vector<UiShapeLayer> layers;
    moho::UiPlotLayers(plot, 200.0f, 50.0f, layers);
    ASSERT_EQ(layers.size(), 6u); // three fill strips, then three segments
    const UiShapeLayer& first = layers[3];
    EXPECT_EQ(first.mKind, UiShapeKind::Line);
    EXPECT_FLOAT_EQ(first.mAnchors[0], 0.25f);    // the second of five places
    EXPECT_FLOAT_EQ(first.mAnchors[1], 1.0f);     // 0 at the bottom
    EXPECT_FLOAT_EQ(first.mAnchors[3], 0.5f);     // 5 of 10 halfway up
    EXPECT_FLOAT_EQ(layers[5].mAnchors[3], 0.0f); // above the top it stays at the top
    EXPECT_FLOAT_EQ(layers[5].mAnchors[2], 1.0f); // the last value at the right edge
    // the fill under the first segment: from its middle height to the bottom
    EXPECT_FLOAT_EQ(layers[0].mInset[0], 50.0f);
    EXPECT_FLOAT_EQ(layers[0].mInset[1], 0.75f * 50.0f);
    EXPECT_FLOAT_EQ(layers[0].mInset[2], 100.0f);
    EXPECT_FLOAT_EQ(layers[0].mInset[3], 0.0f);
  }

  TEST(
    UiShape,
    PlotWithTooFewValuesOrNoSizeDrawsNothing
  )
  {
    moho::UiPlot plot;
    plot.mValues = {1.0f};
    std::vector<UiShapeLayer> layers{UiShapeLayer{}};
    moho::UiPlotLayers(plot, 100.0f, 10.0f, layers);
    EXPECT_TRUE(layers.empty());
    plot.mValues = {1.0f, std::nanf(""), 2.0f};
    moho::UiPlotLayers(plot, 0.0f, 10.0f, layers);
    EXPECT_TRUE(layers.empty());
    moho::UiPlotLayers(plot, 100.0f, 10.0f, layers);
    EXPECT_EQ(layers.size(), 2u); // no fill colour: segments only; the NaN reads as 0
    EXPECT_FLOAT_EQ(layers[0].mAnchors[3], 1.0f);
  }

  TEST(
    UiShape,
    PlotBarsAreFilledBoxesBeforeTheLine
  )
  {
    moho::UiPlot plot;
    plot.mBars = {
      {10.0f, 20.0f, 5.0f, 30.0f, 0xcc00ff00u},
      {0.0f, 0.0f, 0.0f, 4.0f, 0xffffffffu},
      {1.0f, 1.0f, 2.0f, 2.0f, 0x00ffffffu}
    };
    plot.mValues = {1.0f, 2.0f};
    plot.mLineColor = 0xffffffffu;
    std::vector<UiShapeLayer> layers;
    moho::UiPlotLayers(plot, 100.0f, 50.0f, layers);
    ASSERT_EQ(layers.size(), 2u); // the empty and the clear bar draw nothing; then the line's one segment
    const UiShapeLayer& bar = layers[0];
    EXPECT_EQ(bar.mKind, UiShapeKind::Box);
    EXPECT_FLOAT_EQ(bar.mInset[0], 10.0f);
    EXPECT_FLOAT_EQ(bar.mInset[1], 20.0f);
    EXPECT_FLOAT_EQ(bar.mInset[2], 85.0f);
    EXPECT_FLOAT_EQ(bar.mInset[3], 0.0f);
    EXPECT_EQ(bar.mFillTop, 0xcc00ff00u);
    EXPECT_EQ(bar.mFillBottom, 0xcc00ff00u);
    EXPECT_EQ(layers[1].mKind, UiShapeKind::Line);
    plot.mValues.clear(); // bars alone
    moho::UiPlotLayers(plot, 100.0f, 50.0f, layers);
    EXPECT_EQ(layers.size(), 1u);
  }

  /**
   * The most any pixel centre inside [l, r) x [t, b) (screen) draws, by the CPU mirror of the shader.
   */
  float MostAlphaIn(
    const UiShapeQuad& quad,
    const float l,
    const float t,
    const float r,
    const float b
  )
  {
    float most = 0.0f;
    for (float y = std::floor(t) + 0.5f; y < b; y += 1.0f) {
      for (float x = std::floor(l) + 0.5f; x < r; x += 1.0f) {
        float rgba[4];
        UiShapeShade(quad.mShape, x - quad.mLeft, y - quad.mTop, rgba);
        most = std::max(most, rgba[3]);
      }
    }
    return most;
  }

  TEST(
    UiShape,
    HollowFrameLeavesOutOnlyPixelsThatDrawNothing
  )
  {
    UiShapeLayer layer;
    layer.mCorners[0] = 6.0f;  // cut
    layer.mCorners[2] = -5.0f; // rounded
    layer.mNotchHalf = 20.0f;
    layer.mNotchDepth = 4.0f;
    layer.mCoreWidth = 1.5f;
    layer.mCoreColor = 0xFFE9F7FBu;
    layer.mGlowColor = 0xFF8ED3DEu;
    layer.mHaloWidth = 6.0f;
    layer.mEdgeColor = 0x80FFFFFFu;
    layer.mEdgeWidth = 3.0f;
    layer.mWashColor = 0x40FFFFFFu;
    layer.mWashWidth = 8.0f;
    layer.mWashBlur = 2.0f;
    UiShapeQuad quad;
    ASSERT_TRUE(UiShapeBuild(layer, 100.0f, 100.0f, 400.0f, 260.0f, 1.0f, quad));
    ASSERT_TRUE(quad.mHasHole);
    const float* hole = quad.mHole;
    EXPECT_LT(MostAlphaIn(quad, hole[0], hole[1], hole[2], hole[3]), 1.0f / 255.0f);
    // the frame itself is still drawn, and the hole is most of the box
    EXPECT_GT(MostAlphaIn(quad, quad.mLeft, quad.mTop, quad.mRight, hole[1]), 0.5f);
    EXPECT_GT((hole[2] - hole[0]) * (hole[3] - hole[1]), 0.5f * 300.0f * 160.0f);

    // a fill, scan lines or a shadow draw inside: no hole
    layer.mFillTop = 0x20000000u;
    ASSERT_TRUE(UiShapeBuild(layer, 100.0f, 100.0f, 400.0f, 260.0f, 1.0f, quad));
    EXPECT_FALSE(quad.mHasHole);
    layer.mFillTop = 0u;
    layer.mShadowAlpha = 0.5f;
    layer.mShadowBlur = 4.0f;
    ASSERT_TRUE(UiShapeBuild(layer, 100.0f, 100.0f, 400.0f, 260.0f, 1.0f, quad));
    EXPECT_FALSE(quad.mHasHole);
  }

  /**
   * Every pixel centre of `quad`'s middle shades the same through the short path as through the whole one.
   */
  int InteriorMismatches(
    const UiShapeQuad& quad,
    int& checked
  )
  {
    int mismatches = 0;
    const float* m = quad.mInterior;
    for (float y = std::floor(m[1]) + 0.5f; y < m[3]; y += 1.0f) {
      for (float x = std::floor(m[0]) + 0.5f; x < m[2]; x += 1.0f) {
        if (x < m[0] || y < m[1]) {
          continue;
        }
        float whole[4];
        float middle[4];
        UiShapeShade(quad.mShape, x - quad.mLeft, y - quad.mTop, whole);
        moho::UiShapeInteriorShade(quad.mShape, x - quad.mLeft, y - quad.mTop, middle);
        ++checked;
        for (int i = 0; i < 4; ++i) {
          if (whole[i] != middle[i]) {
            ++mismatches;
            break;
          }
        }
      }
    }
    return mismatches;
  }

  TEST(
    UiShape,
    FilledBoxMiddleShadesTheSameThroughTheShortPath
  )
  {
    // the window frame's layers: a shadow alone, a glass gradient with its rim and wash, a flat fill; cut and
    // rounded corners and the notch
    UiShapeLayer shade;
    shade.mCorners[0] = 23.0f;
    shade.mCorners[2] = -12.0f;
    shade.mNotchHalf = 200.0f;
    shade.mNotchDepth = 7.0f;
    shade.mShadowAlpha = 0.6f;
    shade.mShadowBlur = 7.0f;
    shade.mShadowDrop = 4.0f;
    UiShapeLayer glass = shade;
    glass.mShadowAlpha = 0.0f;
    glass.mFillTop = 0xD10A1820u;
    glass.mFillMid = 0xC8102030u;
    glass.mFillBottom = 0xE0050A0Cu;
    glass.mFillMidAt = 0.4f;
    glass.mEdgeColor = 0x47000000u;
    glass.mEdgeWidth = 9.0f;
    glass.mWashColor = 0x5C8ED3DEu;
    glass.mWashWidth = 30.0f;
    glass.mWashBlur = 6.0f;
    glass.mCoreWidth = 1.5f;
    glass.mCoreColor = 0xFFE9F7FBu;
    glass.mGlowColor = 0xFF8ED3DEu;
    glass.mGlow = 0.9f;
    glass.mHaloWidth = 6.0f;
    glass.mHaloBlur = 3.4f;
    glass.mScanColor = 0x10FFFFFFu;
    glass.mScanPeriod = 3.0f;
    UiShapeLayer flat;
    flat.mFillTop = flat.mFillBottom = 0x4D05090Bu;
    int checked = 0;
    for (const UiShapeLayer& layer : {shade, glass, flat}) {
      UiShapeQuad quad;
      ASSERT_TRUE(UiShapeBuild(layer, 0.5f, 3.25f, 900.5f, 603.25f, 1.25f, quad));
      ASSERT_TRUE(quad.mHasInterior);
      ASSERT_FALSE(quad.mHasHole);
      EXPECT_EQ(InteriorMismatches(quad, checked), 0);
      // most of the box
      const float* m = quad.mInterior;
      EXPECT_GT((m[2] - m[0]) * (m[3] - m[1]), 0.5f * 900.0f * 600.0f);
    }
    EXPECT_GT(checked, 3 * 200000);

    // a hollow frame keeps its hole and has no middle to shade
    UiShapeLayer ring;
    ring.mCoreWidth = 1.5f;
    ring.mCoreColor = 0xFFE9F7FBu;
    UiShapeQuad quad;
    ASSERT_TRUE(UiShapeBuild(ring, 0.0f, 0.0f, 400.0f, 300.0f, 1.0f, quad));
    EXPECT_TRUE(quad.mHasHole);
    EXPECT_FALSE(quad.mHasInterior);
  }

  /**
   * `top` over `bottom`, both straight-alpha RGBA, as two blends would leave them.
   */
  void Composite(
    const float top[4],
    const float bottom[4],
    float out[4]
  )
  {
    out[3] = top[3] + bottom[3] * (1.0f - top[3]);
    for (int i = 0; i < 3; ++i) {
      const float premultiplied = top[i] * top[3] + bottom[i] * bottom[3] * (1.0f - top[3]);
      out[i] = out[3] > 0.0f ? premultiplied / out[3] : 0.0f;
    }
  }

  TEST(
    UiShape,
    TwoBoxesShareAMiddleOnlyWhereTheHollowLayersBetweenDrawNothing
  )
  {
    // a lobby window: the glass with its shadow, the rim's light band (hollow), a dark tint; at slightly different
    // offsets, as a frame's layers are
    UiShapeLayer glass;
    glass.mCorners[0] = 23.0f;
    glass.mNotchHalf = 200.0f;
    glass.mNotchDepth = 7.0f;
    glass.mFillTop = 0xD10A1820u;
    glass.mFillBottom = 0xE0050A0Cu;
    glass.mScanColor = 0x10FFFFFFu;
    glass.mScanPeriod = 3.0f;
    glass.mShadowAlpha = 0.6f;
    glass.mShadowBlur = 7.0f;
    glass.mShadowDrop = 4.0f;
    UiShapeLayer rim;
    rim.mCorners[0] = 23.0f;
    rim.mWashColor = 0x5C8ED3DEu;
    rim.mWashWidth = 30.0f;
    rim.mWashBlur = 6.0f;
    rim.mCoreWidth = 1.5f;
    rim.mCoreColor = 0xFFE9F7FBu;
    UiShapeLayer tint;
    tint.mCorners[0] = 23.0f;
    tint.mFillTop = tint.mFillBottom = 0x4D05090Bu;
    UiShapeQuad lower;
    UiShapeQuad between;
    UiShapeQuad upper;
    ASSERT_TRUE(UiShapeBuild(glass, 8.5f, 12.25f, 1912.5f, 1066.25f, 1.0f, lower));
    ASSERT_TRUE(UiShapeBuild(rim, 8.0f, 12.0f, 1912.0f, 1066.0f, 1.0f, between));
    ASSERT_TRUE(UiShapeBuild(tint, 9.0f, 13.0f, 1911.0f, 1065.0f, 1.0f, upper));
    ASSERT_TRUE(between.mHasHole);
    float rect[4];
    ASSERT_TRUE(moho::UiShapeMergeMiddle(lower, &between, 1, upper, rect));
    EXPECT_GT((rect[2] - rect[0]) * (rect[3] - rect[1]), 0.7f * 1904.0f * 1054.0f); // inside the rim's band
    int checked = 0;
    for (float y = std::floor(rect[1]) + 0.5f; y < rect[3]; y += 7.0f) {
      for (float x = std::floor(rect[0]) + 0.5f; x < rect[2]; x += 7.0f) {
        if (x < rect[0] || y < rect[1]) {
          continue;
        }
        // one by one: the glass, the rim over it, the tint over that
        float g[4];
        float r[4];
        float t[4];
        float two[4];
        float three[4];
        UiShapeShade(lower.mShape, x - lower.mLeft, y - lower.mTop, g);
        UiShapeShade(between.mShape, x - between.mLeft, y - between.mTop, r);
        UiShapeShade(upper.mShape, x - upper.mLeft, y - upper.mTop, t);
        EXPECT_EQ(r[3], 0.0f);
        Composite(r, g, two);
        Composite(t, two, three);
        // at once: both middles, the tint over the glass
        float gm[4];
        float tm[4];
        float merged[4];
        moho::UiShapeInteriorShade(lower.mShape, x - lower.mLeft, y - lower.mTop, gm);
        moho::UiShapeInteriorShade(upper.mShape, x - upper.mLeft, y - upper.mTop, tm);
        Composite(tm, gm, merged);
        for (int i = 0; i < 4; ++i) {
          ASSERT_NEAR(merged[i], three[i], 1e-5f) << x << "," << y;
        }
        ++checked;
      }
    }
    EXPECT_GT(checked, 30000);

    // a filled layer between them: nothing shared
    EXPECT_FALSE(moho::UiShapeMergeMiddle(lower, &upper, 1, upper, rect));
  }

  TEST(
    UiShape,
    DiagonalLineQuadCoversEveryPixelItDraws
  )
  {
    UiShapeLayer layer;
    layer.mKind = UiShapeKind::Line;
    layer.mPointCount = 2;
    layer.mPoints[0] = 10.0f;
    layer.mPoints[1] = 15.0f;
    layer.mPoints[2] = 170.0f;
    layer.mPoints[3] = 95.0f;
    layer.mCoreWidth = 2.0f;
    layer.mCoreColor = 0xFFFFFFFFu;
    layer.mGlowColor = 0xFF8ED3DEu;
    UiShapeQuad quad;
    ASSERT_TRUE(UiShapeBuild(layer, 0.0f, 0.0f, 200.0f, 120.0f, 1.0f, quad));
    ASSERT_TRUE(quad.mOriented);
    const float* c = quad.mCorners;
    const auto Inside = [&](const float x, const float y) {
      float sign = 0.0f;
      for (int i = 0; i < 4; ++i) {
        const int j = (i + 1) % 4;
        const float cross = (c[j * 2] - c[i * 2]) * (y - c[i * 2 + 1]) - (c[j * 2 + 1] - c[i * 2 + 1]) * (x - c[i * 2]);
        if (sign == 0.0f) {
          sign = cross;
        } else if (cross * sign < 0.0f) {
          return false;
        }
      }
      return true;
    };
    int drawn = 0;
    int missed = 0;
    for (float y = std::floor(quad.mTop) + 0.5f; y < quad.mBottom; y += 1.0f) {
      for (float x = std::floor(quad.mLeft) + 0.5f; x < quad.mRight; x += 1.0f) {
        float rgba[4];
        UiShapeShade(quad.mShape, x - quad.mLeft, y - quad.mTop, rgba);
        if (rgba[3] >= 1.0f / 255.0f) {
          ++drawn;
          missed += Inside(x, y) ? 0 : 1;
        }
      }
    }
    EXPECT_GT(drawn, 100);
    EXPECT_EQ(missed, 0);
    // a level line keeps its plain rectangle
    layer.mPoints[3] = 15.0f;
    ASSERT_TRUE(UiShapeBuild(layer, 0.0f, 0.0f, 200.0f, 120.0f, 1.0f, quad));
    EXPECT_FALSE(quad.mOriented);
  }
} // namespace
