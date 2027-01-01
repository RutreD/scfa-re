// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "moho/ui/UiVecPack.h"

/**
 * Added in our engine implementation: the vector picture pack's reader and the per-layer distance the GPU repeats.
 * The packs are built here, byte by byte, not with the compiler.
 */
namespace
{
  struct Quad
  {
    float p[6];
  };

  struct LayerSpec
  {
    moho::UiVecLayerKind kind;
    float halfWidth;
    std::vector<Quad> quads;
  };

  std::uint16_t Quantise(
    float value,
    float origin,
    float size
  )
  {
    return static_cast<std::uint16_t>(std::lround((value - (origin - size * 0.5f)) / (size * 2.0f) * 65535.0f));
  }

  Quad Line(
    float x0,
    float y0,
    float x1,
    float y1
  )
  {
    return {{x0, y0, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, x1, y1}};
  }

  std::vector<Quad> Square(
    float l,
    float t,
    float r,
    float b
  )
  {
    return {Line(l, t, r, t), Line(r, t, r, b), Line(r, b, l, b), Line(l, b, l, t)};
  }

  /**
   * One picture "pic" with a 0 0 24 24 view box and these layers, each with a solid white paint.
   */
  std::vector<std::uint8_t> Pack(
    const std::vector<LayerSpec>& layers
  )
  {
    const float vb[4] = {0.0f, 0.0f, 24.0f, 24.0f};
    std::vector<moho::UiVecLayer> layerRows;
    std::vector<moho::UiVecSegment> segments;
    for (const LayerSpec& spec : layers) {
      moho::UiVecLayer row{};
      row.mFirstSegment = static_cast<std::uint32_t>(segments.size());
      row.mSegmentCount = static_cast<std::uint32_t>(spec.quads.size());
      row.mKind = static_cast<std::uint32_t>(spec.kind);
      row.mPaint = 0u;
      row.mHalfWidth = spec.halfWidth;
      for (const Quad& q : spec.quads) {
        moho::UiVecSegment s{};
        for (int i = 0; i < 6; ++i) {
          s.mPoints[i] = Quantise(q.p[i], vb[i % 2], vb[2 + i % 2]);
        }
        segments.push_back(s);
      }
      layerRows.push_back(row);
    }
    const char name[] = "pic\0"; // padded to 4 bytes
    moho::UiVecPicture picture{};
    picture.mNameHash = moho::UiVecNameHash("pic", 3);
    std::memcpy(picture.mViewBox, vb, sizeof(vb));
    picture.mLayerCount = static_cast<std::uint32_t>(layerRows.size());
    moho::UiVecPaint paint{};
    paint.mColor0 = 0xffffffffu;
    moho::UiVecHeader header{};
    header.mPictureCount = 1u;
    header.mLayerCount = static_cast<std::uint32_t>(layerRows.size());
    header.mPaintCount = 1u;
    header.mSegmentCount = static_cast<std::uint32_t>(segments.size());
    header.mNameBytes = 4u;

    std::vector<std::uint8_t> out;
    auto put = [&out](const void* data, std::size_t size) {
      const auto* bytes = static_cast<const std::uint8_t*>(data);
      out.insert(out.end(), bytes, bytes + size);
    };
    put(&header, sizeof(header));
    put(&picture, sizeof(picture));
    put(layerRows.data(), layerRows.size() * sizeof(moho::UiVecLayer));
    put(&paint, sizeof(paint));
    put(segments.data(), segments.size() * sizeof(moho::UiVecSegment));
    put(name, 4u);
    return out;
  }

  float Distance(
    const moho::UiVecPack& pack,
    int layer,
    float x,
    float y
  )
  {
    const moho::UiVecPicture& picture = pack.Pictures()[0];
    return moho::UiVecLayerDistance(pack, picture, pack.Layers()[picture.mFirstLayer + layer], x, y);
  }
} // namespace

TEST(
  UiVecPack,
  LoadsAPackAndFindsItsPictureByName
)
{
  moho::UiVecPack pack;
  std::string why;
  ASSERT_TRUE(pack.Load(Pack({{moho::UiVecLayerKind::FillNonZero, 0.0f, Square(4, 4, 20, 20)}}), why)) << why;
  ASSERT_NE(pack.Find("pic"), nullptr);
  EXPECT_EQ(pack.Find("other"), nullptr);
  EXPECT_EQ(pack.NameOf(*pack.Find("pic")), "pic");
  EXPECT_EQ(pack.Segments().size(), 4u);
}

TEST(
  UiVecPack,
  AFillIsNegativeInsideAndMeasuresToItsNearestEdge
)
{
  moho::UiVecPack pack;
  std::string why;
  ASSERT_TRUE(pack.Load(Pack({{moho::UiVecLayerKind::FillNonZero, 0.0f, Square(4, 4, 20, 20)}}), why)) << why;
  EXPECT_NEAR(Distance(pack, 0, 12.0f, 12.0f), -8.0f, 0.01f);
  EXPECT_NEAR(Distance(pack, 0, 6.0f, 12.0f), -2.0f, 0.01f);
  EXPECT_NEAR(Distance(pack, 0, 23.0f, 12.0f), 3.0f, 0.01f);
  EXPECT_NEAR(Distance(pack, 0, 23.0f, 23.0f), std::sqrt(18.0f), 0.01f);
}

TEST(
  UiVecPack,
  EvenOddLeavesAHoleWhereNonZeroFillsIt
)
{
  // the same outer and inner square, both drawn the same way round
  std::vector<Quad> rings = Square(2, 2, 22, 22);
  for (const Quad& q : Square(8, 8, 16, 16)) {
    rings.push_back(q);
  }
  moho::UiVecPack pack;
  std::string why;
  ASSERT_TRUE(pack.Load(
    Pack({{moho::UiVecLayerKind::FillEvenOdd, 0.0f, rings}, {moho::UiVecLayerKind::FillNonZero, 0.0f, rings}}), why
  )) << why;
  EXPECT_GT(Distance(pack, 0, 12.0f, 12.0f), 0.0f); // the hole
  EXPECT_LT(Distance(pack, 0, 5.0f, 12.0f), 0.0f);  // the ring
  EXPECT_LT(Distance(pack, 1, 12.0f, 12.0f), 0.0f); // nonzero: winding 2, filled
}

TEST(
  UiVecPack,
  ARayThroughAVertexCountsOnce
)
{
  // a diamond: the ray from (0, 12) passes exactly through its left and right corners
  const std::vector<Quad> diamond = {
    Line(12, 2, 22, 12), Line(22, 12, 12, 22), Line(12, 22, 2, 12), Line(2, 12, 12, 2)
  };
  moho::UiVecPack pack;
  std::string why;
  ASSERT_TRUE(pack.Load(Pack({{moho::UiVecLayerKind::FillEvenOdd, 0.0f, diamond}}), why)) << why;
  EXPECT_GT(Distance(pack, 0, 0.0f, 12.0f), 0.0f);
  EXPECT_LT(Distance(pack, 0, 12.0f, 12.0f), 0.0f);
  EXPECT_LT(Distance(pack, 0, 3.0f, 12.0f), 0.0f);
  EXPECT_GT(Distance(pack, 0, 23.0f, 12.0f), 0.0f);
  EXPECT_GT(Distance(pack, 0, 12.0f, 1.0f), 0.0f); // above the top corner
}

TEST(
  UiVecPack,
  AStrokeCoversHalfItsWidthEachSide
)
{
  moho::UiVecPack pack;
  std::string why;
  ASSERT_TRUE(pack.Load(Pack({{moho::UiVecLayerKind::Stroke, 1.5f, {Line(4, 12, 20, 12)}}}), why)) << why;
  EXPECT_NEAR(Distance(pack, 0, 12.0f, 12.0f), -1.5f, 0.01f);
  EXPECT_NEAR(Distance(pack, 0, 12.0f, 14.0f), 0.5f, 0.01f);
  EXPECT_NEAR(Distance(pack, 0, 1.0f, 12.0f), 1.5f, 0.01f); // round end: 3 from the end point
  // drawn with its strokes 0.9 times as wide (Bitmap:SetPicture's stroke scale): 1.35 each side
  const moho::UiVecPicture& picture = pack.Pictures()[0];
  const moho::UiVecLayer& layer = pack.Layers()[picture.mFirstLayer];
  EXPECT_NEAR(moho::UiVecLayerDistance(pack, picture, layer, 12.0f, 12.0f, 0.9f), -1.35f, 0.01f);
  EXPECT_NEAR(moho::UiVecLayerDistance(pack, picture, layer, 12.0f, 14.0f, 0.9f), 0.65f, 0.01f);
}

TEST(
  UiVecPack,
  TheCurveDistanceMatchesSampling
)
{
  const float p[6] = {2.0f, 20.0f, 12.0f, -4.0f, 22.0f, 20.0f};
  for (float x = 0.0f; x <= 24.0f; x += 3.0f) {
    for (float y = 0.0f; y <= 24.0f; y += 3.0f) {
      float best = 1e9f;
      for (int i = 0; i <= 4000; ++i) {
        const float t = static_cast<float>(i) / 4000.0f, u = 1.0f - t;
        const float bx = u * u * p[0] + 2 * u * t * p[2] + t * t * p[4];
        const float by = u * u * p[1] + 2 * u * t * p[3] + t * t * p[5];
        best = std::min(best, std::hypot(bx - x, by - y));
      }
      EXPECT_NEAR(moho::UiVecQuadDistance(p, x, y), best, 0.02f) << x << ", " << y;
    }
  }
}

TEST(
  UiVecPack,
  ANearlyStraightSegmentMeasuresAsItsChord
)
{
  // a line whose stored middle is a rounding step off the chord: the distance is the chord's, not the cubic's noise
  const float p[6] = {2.0f, 12.0f, 12.0007f, 12.0007f, 22.0f, 12.0f};
  for (float x = 0.0f; x <= 24.0f; x += 1.5f) {
    for (float y = 8.0f; y <= 16.0f; y += 0.5f) {
      const float cx = std::clamp(x, 2.0f, 22.0f);
      const float chord = std::sqrt((x - cx) * (x - cx) + (y - 12.0f) * (y - 12.0f));
      EXPECT_NEAR(moho::UiVecQuadDistance(p, x, y), chord, 0.002f) << x << "," << y;
    }
  }
}

TEST(
  UiVecPack,
  RefusesBrokenPacks
)
{
  const std::vector<std::uint8_t> good = Pack({{moho::UiVecLayerKind::FillNonZero, 0.0f, Square(4, 4, 20, 20)}});
  moho::UiVecPack pack;
  std::string why;

  std::vector<std::uint8_t> bad = good;
  bad[0] ^= 0xffu; // magic
  EXPECT_FALSE(pack.Load(bad, why));

  bad = good;
  bad.resize(bad.size() - 6u); // the segments and names cut short
  EXPECT_FALSE(pack.Load(bad, why));

  bad = good;
  moho::UiVecLayer layer;
  const std::size_t layerAt = sizeof(moho::UiVecHeader) + sizeof(moho::UiVecPicture);
  std::memcpy(&layer, bad.data() + layerAt, sizeof(layer));
  layer.mSegmentCount = 99u; // more segments than the pack has
  std::memcpy(bad.data() + layerAt, &layer, sizeof(layer));
  EXPECT_FALSE(pack.Load(bad, why));

  bad = good;
  bad.back() = 'x'; // names not ending in a NUL
  EXPECT_FALSE(pack.Load(bad, why));

  bad = good;
  moho::UiVecPaint paint;
  const std::size_t paintAt = layerAt + sizeof(moho::UiVecLayer);
  std::memcpy(&paint, bad.data() + paintAt, sizeof(paint));
  paint.mStopCount = 5u; // over 4 stops needs a Stops record after it
  std::memcpy(bad.data() + paintAt, &paint, sizeof(paint));
  EXPECT_FALSE(pack.Load(bad, why));

  EXPECT_TRUE(pack.Load(good, why)) << why;
}
