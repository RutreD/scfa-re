// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Unit tests for axis-aligned quad, MSDF glyph, and line clipping helpers (`src/moho/render/d3d/PrimClip.h`).

#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/d3d/PrimClip.h"
#include "moho/render/font/MsdfTextGpuRenderer.h"

#include <gtest/gtest.h>

namespace
{
  using Vertex = moho::CD3DPrimBatcher::Vertex;

  [[nodiscard]] Vertex MakeQuadVertex(
    const float x,
    const float y,
    const float u,
    const float v,
    const std::uint32_t color = 0xFFFFFFFFu,
    const float z = 0.0f
  ) noexcept
  {
    return Vertex{x, y, z, color, u, v};
  }

  TEST(
    PrimClip,
    QuadFullyInsideClipIsUnchanged
  )
  {
    Vertex tl = MakeQuadVertex(10.0f, 20.0f, 0.0f, 0.0f);
    Vertex tr = MakeQuadVertex(50.0f, 20.0f, 1.0f, 0.0f);
    Vertex br = MakeQuadVertex(50.0f, 60.0f, 1.0f, 1.0f);
    Vertex bl = MakeQuadVertex(10.0f, 60.0f, 0.0f, 1.0f);
    const scfa::Rect2f clip{0.0f, 0.0f, 100.0f, 100.0f};

    EXPECT_TRUE(moho::ClipAxisAlignedQuad(tl, tr, br, bl, clip));
    EXPECT_FLOAT_EQ(tl.mX, 10.0f);
    EXPECT_FLOAT_EQ(tl.mY, 20.0f);
    EXPECT_FLOAT_EQ(br.mX, 50.0f);
    EXPECT_FLOAT_EQ(br.mY, 60.0f);
    EXPECT_FLOAT_EQ(tl.mU, 0.0f);
    EXPECT_FLOAT_EQ(br.mV, 1.0f);
  }

  /**
   * At 150 % a unit is a pixel and a half: the sides move to whole pixels, neighbours stay neighbours, and a line of
   * one unit is two pixels thick at every place.
   */
  TEST(
    PrimClip,
    SidesOfAQuadMoveOntoWholePixels
  )
  {
    constexpr float kScale = 1.5f;
    const auto snapped = [](const float left, const float right) {
      std::array<Vertex, 4> quad{
        MakeQuadVertex(left, left, 0.0f, 0.0f),
        MakeQuadVertex(right, left, 1.0f, 0.0f),
        MakeQuadVertex(right, right, 1.0f, 1.0f),
        MakeQuadVertex(left, right, 0.0f, 1.0f)
      };
      moho::SnapQuadToPixels(quad[0], quad[1], quad[2], quad[3], kScale);
      EXPECT_TRUE(moho::IsAxisAlignedQuad(quad[0], quad[1], quad[2], quad[3]));
      EXPECT_FLOAT_EQ(quad[0].mX, quad[0].mY);
      EXPECT_FLOAT_EQ(quad[2].mX, quad[2].mY);
      EXPECT_FLOAT_EQ(quad[2].mU, 1.0f);
      return std::array<float, 2>{quad[0].mX * kScale, quad[2].mX * kScale};
    };
    EXPECT_FLOAT_EQ(snapped(10.0f, 21.0f)[0], 15.0f);
    EXPECT_FLOAT_EQ(snapped(10.0f, 21.0f)[1], 32.0f);
    EXPECT_FLOAT_EQ(snapped(21.0f, 40.0f)[0], 32.0f);
    for (const float place : {10.0f, 11.0f, 12.25f}) {
      const auto line = snapped(place, place + 1.0f);
      EXPECT_FLOAT_EQ(line[1] - line[0], 2.0f) << place;
    }
    EXPECT_FLOAT_EQ(snapped(11.0f, 11.0f)[0], snapped(11.0f, 11.0f)[1]);
  }

  TEST(
    PrimClip,
    QuadOutsideClipIsRejected
  )
  {
    Vertex tl = MakeQuadVertex(10.0f, 110.0f, 0.0f, 0.0f);
    Vertex tr = MakeQuadVertex(50.0f, 110.0f, 1.0f, 0.0f);
    Vertex br = MakeQuadVertex(50.0f, 150.0f, 1.0f, 1.0f);
    Vertex bl = MakeQuadVertex(10.0f, 150.0f, 0.0f, 1.0f);
    const scfa::Rect2f clip{0.0f, 0.0f, 100.0f, 100.0f};

    EXPECT_FALSE(moho::ClipAxisAlignedQuad(tl, tr, br, bl, clip));
  }

  TEST(
    PrimClip,
    QuadPartiallyClippedOnAllFourEdgesRemapsUvsProportionally
  )
  {
    Vertex tl = MakeQuadVertex(-10.0f, -20.0f, 0.0f, 0.0f);
    Vertex tr = MakeQuadVertex(90.0f, -20.0f, 1.0f, 0.0f);
    Vertex br = MakeQuadVertex(90.0f, 80.0f, 1.0f, 1.0f);
    Vertex bl = MakeQuadVertex(-10.0f, 80.0f, 0.0f, 1.0f);
    const scfa::Rect2f clip{15.0f, 5.0f, 65.0f, 55.0f};

    EXPECT_TRUE(moho::ClipAxisAlignedQuad(tl, tr, br, bl, clip));
    EXPECT_FLOAT_EQ(tl.mX, 15.0f);
    EXPECT_FLOAT_EQ(tl.mY, 5.0f);
    EXPECT_FLOAT_EQ(tr.mX, 65.0f);
    EXPECT_FLOAT_EQ(tr.mY, 5.0f);
    EXPECT_FLOAT_EQ(br.mX, 65.0f);
    EXPECT_FLOAT_EQ(br.mY, 55.0f);
    EXPECT_FLOAT_EQ(bl.mX, 15.0f);
    EXPECT_FLOAT_EQ(bl.mY, 55.0f);

    // X span [-10, 90] clipped to [15, 65] => u in [0.25, 0.75]
    EXPECT_NEAR(tl.mU, 0.25f, 1e-5f);
    EXPECT_NEAR(tr.mU, 0.75f, 1e-5f);
    // Y span [-20, 80] clipped to [5, 55] => v in [0.25, 0.75]
    EXPECT_NEAR(tl.mV, 0.25f, 1e-5f);
    EXPECT_NEAR(bl.mV, 0.75f, 1e-5f);
  }

  TEST(
    PrimClip,
    QuadWithFlippedAndSubrectUvsPreservesOrientation
  )
  {
    Vertex tl = MakeQuadVertex(100.0f, 0.0f, 0.8f, 0.2f);
    Vertex tr = MakeQuadVertex(0.0f, 0.0f, 0.2f, 0.2f);
    Vertex br = MakeQuadVertex(0.0f, 40.0f, 0.2f, 0.6f);
    Vertex bl = MakeQuadVertex(100.0f, 40.0f, 0.8f, 0.6f);
    const scfa::Rect2f clip{25.0f, 10.0f, 75.0f, 30.0f};

    EXPECT_TRUE(moho::ClipAxisAlignedQuad(tl, tr, br, bl, clip));
    EXPECT_FLOAT_EQ(tl.mX, 75.0f);
    EXPECT_FLOAT_EQ(tr.mX, 25.0f);
    EXPECT_FLOAT_EQ(tl.mY, 10.0f);
    EXPECT_FLOAT_EQ(bl.mY, 30.0f);
    EXPECT_NEAR(tl.mU, 0.65f, 1e-5f);
    EXPECT_NEAR(tr.mU, 0.35f, 1e-5f);
    EXPECT_NEAR(tl.mV, 0.30f, 1e-5f);
    EXPECT_NEAR(bl.mV, 0.50f, 1e-5f);
  }

  TEST(
    PrimClip,
    NonAxisAlignedQuadPassesThroughUnmodified
  )
  {
    Vertex tl = MakeQuadVertex(10.0f, 10.0f, 0.0f, 0.0f);
    Vertex tr = MakeQuadVertex(50.0f, 15.0f, 1.0f, 0.0f);
    Vertex br = MakeQuadVertex(45.0f, 55.0f, 1.0f, 1.0f);
    Vertex bl = MakeQuadVertex(5.0f, 50.0f, 0.0f, 1.0f);
    const scfa::Rect2f clip{20.0f, 20.0f, 30.0f, 30.0f};

    EXPECT_TRUE(moho::ClipAxisAlignedQuad(tl, tr, br, bl, clip));
    EXPECT_FLOAT_EQ(tl.mX, 10.0f);
    EXPECT_FLOAT_EQ(tr.mY, 15.0f);
  }

  TEST(
    PrimClip,
    MsdfGlyphClipRemapsAtlasCoordsAndPreservesPixelRange
  )
  {
    moho::MsdfUiQuad quad{};
    quad.mX[0] = 0.0f;
    quad.mY[0] = 0.0f;
    quad.mX[1] = 20.0f;
    quad.mY[1] = 0.0f;
    quad.mX[2] = 20.0f;
    quad.mY[2] = 20.0f;
    quad.mX[3] = 0.0f;
    quad.mY[3] = 20.0f;
    quad.mU[0] = 0.1f;
    quad.mV[0] = 0.2f;
    quad.mU[1] = 0.5f;
    quad.mV[1] = 0.2f;
    quad.mU[2] = 0.5f;
    quad.mV[2] = 0.6f;
    quad.mU[3] = 0.1f;
    quad.mV[3] = 0.6f;
    for (std::uint32_t& c : quad.mColor) {
      c = 0xFFFFFFFFu;
    }
    quad.mZ = 0.0f;
    quad.mPixelRange = 4.5f;

    const scfa::Rect2f clip{0.0f, 10.0f, 20.0f, 30.0f};
    EXPECT_TRUE(moho::ClipMsdfQuad(quad, clip));
    EXPECT_FLOAT_EQ(quad.mY[0], 10.0f);
    EXPECT_FLOAT_EQ(quad.mY[2], 20.0f);
    EXPECT_NEAR(quad.mV[0], 0.4f, 1e-5f);
    EXPECT_NEAR(quad.mV[2], 0.6f, 1e-5f);
    EXPECT_FLOAT_EQ(quad.mPixelRange, 4.5f);

    const scfa::Rect2f miss{0.0f, 25.0f, 20.0f, 40.0f};
    EXPECT_FALSE(moho::ClipMsdfQuad(quad, miss));
  }

  TEST(
    PrimClip,
    LineSegmentClipsToRectAndRejectsOutside
  )
  {
    Vertex a = MakeQuadVertex(-10.0f, 5.0f, 0.0f, 0.0f, 0x00000000u);
    Vertex b = MakeQuadVertex(30.0f, 25.0f, 1.0f, 1.0f, 0xFF8040C0u);
    const scfa::Rect2f clip{0.0f, 0.0f, 20.0f, 20.0f};

    EXPECT_TRUE(moho::ClipLineSegment(a, b, clip));
    EXPECT_NEAR(a.mX, 0.0f, 1e-5f);
    EXPECT_NEAR(a.mY, 10.0f, 1e-5f);
    EXPECT_NEAR(b.mX, 20.0f, 1e-5f);
    EXPECT_NEAR(b.mY, 20.0f, 1e-5f);
    EXPECT_NEAR(a.mU, 0.25f, 1e-5f);
    EXPECT_NEAR(b.mU, 0.75f, 1e-5f);
    // t0 = 0.25 -> (0x40, 0x20, 0x10, 0x30); t1 = 0.75 -> (0xBF, 0x60, 0x30, 0x90)
    EXPECT_EQ(a.mColor, 0x40201030u);
    EXPECT_EQ(b.mColor, 0xBF603090u);

    Vertex outA = MakeQuadVertex(-5.0f, -5.0f, 0.0f, 0.0f);
    Vertex outB = MakeQuadVertex(-1.0f, 10.0f, 1.0f, 1.0f);
    EXPECT_FALSE(moho::ClipLineSegment(outA, outB, clip));
  }

  TEST(
    PrimClip,
    RotatedConvexQuadClipsToPolygonAndRejectsOutside
  )
  {
    // Diamond centered at (20, 20) extending +/-20 along X and Y axes.
    const Vertex top = MakeQuadVertex(20.0f, 0.0f, 0.0f, 0.0f);
    const Vertex right = MakeQuadVertex(40.0f, 20.0f, 1.0f, 0.0f);
    const Vertex bottom = MakeQuadVertex(20.0f, 40.0f, 1.0f, 1.0f);
    const Vertex left = MakeQuadVertex(0.0f, 20.0f, 0.0f, 1.0f);

    EXPECT_FALSE(moho::IsAxisAlignedQuad(top, right, bottom, left));

    // Clip to [5, 35] x [5, 35]: cuts all four diamond corners, producing an octagon (8 vertices).
    const scfa::Rect2f clip{5.0f, 5.0f, 35.0f, 35.0f};
    std::array<Vertex, 8> clipped{};
    const std::size_t polyCount = moho::ClipConvexQuad(top, right, bottom, left, clip, clipped);
    EXPECT_EQ(polyCount, 8u);
    for (std::size_t i = 0u; i < polyCount; ++i) {
      EXPECT_GE(clipped[i].mX, clip.x0);
      EXPECT_LE(clipped[i].mX, clip.x1);
      EXPECT_GE(clipped[i].mY, clip.z0);
      EXPECT_LE(clipped[i].mY, clip.z1);
      EXPECT_GE(clipped[i].mU, 0.0f);
      EXPECT_LE(clipped[i].mU, 1.0f);
      EXPECT_GE(clipped[i].mV, 0.0f);
      EXPECT_LE(clipped[i].mV, 1.0f);
    }

    const scfa::Rect2f outsideClip{50.0f, 50.0f, 80.0f, 80.0f};
    EXPECT_EQ(moho::ClipConvexQuad(top, right, bottom, left, outsideClip, clipped), 0u);
  }

  TEST(
    PrimClip,
    RotatedMsdfQuadOutsideClipIsCulled
  )
  {
    // Rotated diamond glyph centered at (20, 20), bounding box [0, 40] x [0, 40].
    moho::MsdfUiQuad quad{};
    quad.mX[0] = 20.0f;
    quad.mY[0] = 0.0f;
    quad.mX[1] = 40.0f;
    quad.mY[1] = 20.0f;
    quad.mX[2] = 20.0f;
    quad.mY[2] = 40.0f;
    quad.mX[3] = 0.0f;
    quad.mY[3] = 20.0f;
    for (std::uint32_t& c : quad.mColor) {
      c = 0xFFFFFFFFu;
    }
    quad.mZ = 0.0f;
    quad.mPixelRange = 4.0f;

    const scfa::Rect2f overlapClip{10.0f, 10.0f, 30.0f, 30.0f};
    EXPECT_TRUE(moho::ClipMsdfQuad(quad, overlapClip));
    EXPECT_FLOAT_EQ(quad.mX[0], 20.0f);
    EXPECT_FLOAT_EQ(quad.mY[0], 0.0f);

    const scfa::Rect2f outsideClip{50.0f, 50.0f, 80.0f, 80.0f};
    EXPECT_FALSE(moho::ClipMsdfQuad(quad, outsideClip));
  }

  TEST(
    PrimClip,
    DegenerateNonConvexQuadDoesNotOverflowClipPolygon
  )
  {
    // Self-intersecting bowtie quad crossing all four edges of the clip rect.
    const Vertex v0 = MakeQuadVertex(0.0f, 0.0f, 0.0f, 0.0f);
    const Vertex v1 = MakeQuadVertex(40.0f, 40.0f, 1.0f, 1.0f);
    const Vertex v2 = MakeQuadVertex(40.0f, 0.0f, 1.0f, 0.0f);
    const Vertex v3 = MakeQuadVertex(0.0f, 40.0f, 0.0f, 1.0f);
    const scfa::Rect2f clip{10.0f, 10.0f, 30.0f, 30.0f};

    std::array<Vertex, 8> clipped{};
    const std::size_t polyCount = moho::ClipConvexQuad(v0, v1, v2, v3, clip, clipped);
    EXPECT_LE(polyCount, clipped.size());
  }

  TEST(
    PrimClip,
    ShapeMsdfQuadRemapsLocalPixelUvsAndCullsOutside
  )
  {
    // Shape quad covering [10, 110] x [20, 70] with local pixel UVs [0, 100] x [0, 50].
    moho::MsdfUiQuad shape{};
    shape.mX[0] = 10.0f;
    shape.mY[0] = 20.0f;
    shape.mU[0] = 0.0f;
    shape.mV[0] = 0.0f;
    shape.mX[1] = 110.0f;
    shape.mY[1] = 20.0f;
    shape.mU[1] = 100.0f;
    shape.mV[1] = 0.0f;
    shape.mX[2] = 110.0f;
    shape.mY[2] = 70.0f;
    shape.mU[2] = 100.0f;
    shape.mV[2] = 50.0f;
    shape.mX[3] = 10.0f;
    shape.mY[3] = 70.0f;
    shape.mU[3] = 0.0f;
    shape.mV[3] = 50.0f;
    for (std::uint32_t& c : shape.mColor) {
      c = 0xFFFFFFFFu;
    }
    shape.mZ = 0.0f;
    shape.mKind = 1u;
    shape.mShape = 7u;

    const scfa::Rect2f clip{35.0f, 30.0f, 85.0f, 65.0f};
    EXPECT_TRUE(moho::ClipMsdfQuad(shape, clip));
    EXPECT_FLOAT_EQ(shape.mX[0], 35.0f);
    EXPECT_FLOAT_EQ(shape.mY[0], 30.0f);
    EXPECT_FLOAT_EQ(shape.mU[0], 25.0f);
    EXPECT_FLOAT_EQ(shape.mV[0], 10.0f);
    EXPECT_FLOAT_EQ(shape.mX[2], 85.0f);
    EXPECT_FLOAT_EQ(shape.mY[2], 65.0f);
    EXPECT_FLOAT_EQ(shape.mU[2], 75.0f);
    EXPECT_FLOAT_EQ(shape.mV[2], 45.0f);
    EXPECT_EQ(shape.mKind, 1u);
    EXPECT_EQ(shape.mShape, 7u);

    const scfa::Rect2f outsideClip{200.0f, 200.0f, 300.0f, 300.0f};
    EXPECT_FALSE(moho::ClipMsdfQuad(shape, outsideClip));
  }
} // namespace
