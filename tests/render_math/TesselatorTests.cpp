// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The terrain tesselator's vertex cache, collision quads, adaptive shore-budget rebuild
// (moho/render/tess/CTesselator.h), and terrain index-sheet budgeting helpers (moho/terrain/TerrainIndexBudget.h),
// without a GPU device.

#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/tess/CTesselator.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/STIMap.h"
#include "moho/terrain/TerrainIndexBudget.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <vector>

namespace moho
{
  extern float ren_ShoreTessCell;
  extern float ren_ShoreTessCoeff;
} // namespace moho

namespace
{
  using Rect16 = moho::ITesselator::Rect16;

  Rect16 RectAt(
    const std::uint16_t x,
    const std::uint16_t z,
    const std::uint16_t height = 0
  )
  {
    Rect16 rect{};
    rect.xPos = x;
    rect.xSize = height;
    rect.zPos = z;
    rect.zSize = 1u;
    return rect;
  }

  /**
   * A 64 x 64 map's heightfield, whose sample at (x, z) is 100 * x + z over its whole sample grid (Width() by
   * Height(), which may be one more than the map size), and a tesselator over it (1.3 MB, on the heap).
   */
  class TesselatorFixture : public testing::Test
  {
  protected:
    TesselatorFixture()
      : mField(64, 64)
    {
      mLastX = mField.Width() - 1;
      mLastZ = mField.Height() - 1;
      std::vector<std::uint16_t> heights(static_cast<std::size_t>(mField.Width() * mField.Height()));
      for (int z = 0; z <= mLastZ; ++z) {
        for (int x = 0; x <= mLastX; ++x) {
          heights[static_cast<std::size_t>(x + z * mField.Width())] = Sample(x, z);
        }
      }
      scfa::Rect2i all{}; // SetElevationRectRaw's rectangle is inclusive (z <= z1)
      all.x0 = 0;
      all.z0 = 0;
      all.x1 = mLastX;
      all.z1 = mLastZ;
      mField.SetElevationRectRaw(all, heights.data(), mField.Width());
      mTesselator = std::make_unique<moho::CTesselator>(&mField);
    }

    static std::uint16_t Sample(
      const int x,
      const int z
    )
    {
      return static_cast<std::uint16_t>(100 * x + z);
    }

    int mLastX = 0;
    int mLastZ = 0;

    moho::CHeightField mField;
    std::unique_ptr<moho::CTesselator> mTesselator;
  };

  class FakeIndexSheet final : public moho::ID3DIndexSheet
  {
  public:
    static constexpr std::int16_t kGuardSentinel = 0x5A5A;
    static constexpr std::size_t kGuardCount = 4u;

    explicit FakeIndexSheet(
      const std::uint32_t initialSize,
      const bool allowResize = true,
      const bool failLock = false
    )
      : mSize(initialSize)
      , mAllowResize(allowResize)
      , mFailLock(failLock)
      , mData(static_cast<std::size_t>(initialSize) + kGuardCount, kGuardSentinel)
    {}

    void Destroy() override {}
    moho::CD3DDevice* GetDevice() override
    {
      return nullptr;
    }
    bool Func3() override
    {
      return true;
    }
    BufferHandle& GetBuffer(
      BufferHandle& outBuffer
    ) override
    {
      outBuffer.reset();
      return outBuffer;
    }
    std::uint32_t GetSize() const override
    {
      return mSize;
    }
    bool SetSize(
      const std::uint32_t size
    ) override
    {
      ++mResizeCalls;
      if (!mAllowResize) {
        return false;
      }
      mSize = size;
      mData.assign(static_cast<std::size_t>(size) + kGuardCount, kGuardSentinel);
      return true;
    }
    std::int16_t* Lock(
      const std::uint32_t startIndex,
      const std::uint32_t indexCount,
      bool,
      bool
    ) override
    {
      ++mLockCalls;
      mLastLockStart = startIndex;
      mLastLockCount = indexCount;
      if (mFailLock || startIndex > mSize || indexCount > (mSize - startIndex)) {
        return nullptr;
      }
      return mData.data() + startIndex;
    }
    void Unlock() override
    {
      ++mUnlockCalls;
    }
    void SetBufferIndices() override {}

    std::uint32_t mSize = 0u;
    bool mAllowResize = true;
    bool mFailLock = false;
    int mResizeCalls = 0;
    int mLockCalls = 0;
    int mUnlockCalls = 0;
    std::uint32_t mLastLockStart = 0u;
    std::uint32_t mLastLockCount = 0u;
    std::vector<std::int16_t> mData;
  };

  struct ScopedShoreTessVars
  {
    float savedCell = moho::ren_ShoreTessCell;
    float savedCoeff = moho::ren_ShoreTessCoeff;

    ScopedShoreTessVars(
      const float cell,
      const float coeff
    )
    {
      moho::ren_ShoreTessCell = cell;
      moho::ren_ShoreTessCoeff = coeff;
    }

    ~ScopedShoreTessVars()
    {
      moho::ren_ShoreTessCell = savedCell;
      moho::ren_ShoreTessCoeff = savedCoeff;
    }
  };

  moho::GeomCamera3 MakeTopDownCamera(
    const float mapSpan,
    const float waterElevation,
    const float lodScale
  )
  {
    constexpr float kFov = 1.04719755f; // 60 degrees (cam_FarFOV)
    constexpr float kHalfPi = 1.57079633f;
    const float eyeDistance = mapSpan / (2.0f * std::tan(kFov * 0.5f));
    const float halfAngle = -kHalfPi * 0.5f;

    moho::VTransform transform{};
    transform.orient_ = moho::math::Quaternionf{std::cos(halfAngle), std::sin(halfAngle), 0.0f, 0.0f};
    transform.pos_ = {mapSpan * 0.5f, waterElevation + eyeDistance, mapSpan * 0.5f};

    const float nearClip = -std::max(eyeDistance * 0.01f, 0.01f);
    const float farClip = -(eyeDistance + 17000.0f);
    const moho::VMatrix4 projection = moho::VEC_D3DProjectionMatrixFOV(kFov, kFov, nearClip, farClip, 1.0f);

    moho::GeomCamera3 camera(transform, projection);
    camera.viewport.r[3] = moho::Vector4f{0.0f, 0.0f, 1080.0f, 1080.0f};
    camera.SetLODScale(lodScale);
    return camera;
  }

  template <class ConfigureFn>
  std::unique_ptr<moho::IWldTerrainRes> MakeTestTerrainRes(
    const std::uint32_t mapSize,
    const std::uint16_t fillWord,
    ConfigureFn&& configure
  )
  {
    std::unique_ptr<moho::IWldTerrainRes> terrainRes(moho::WLD_CreateHeadlessTerrainRes());
    auto* const map = new moho::STIMap(mapSize, mapSize);
    terrainRes->mMap = map;

    moho::CHeightField& field = *map->mHeightField;
    std::vector<std::uint16_t> heights(
      static_cast<std::size_t>(field.width) * static_cast<std::size_t>(field.height), fillWord
    );
    configure(*map, field, heights);

    scfa::Rect2i all{};
    all.x0 = 0;
    all.z0 = 0;
    all.x1 = field.width - 1;
    all.z1 = field.height - 1;
    field.SetElevationRectRaw(all, heights.data(), field.width);
    field.UpdateBounds(all);
    field.UpdateError(all);
    return terrainRes;
  }

  std::unique_ptr<moho::IWldTerrainRes> MakeUndulatingShoreMap(
    const std::uint32_t mapSize,
    const float waterElevation
  )
  {
    return MakeTestTerrainRes(
      mapSize,
      0u,
      [mapSize,
       waterElevation](moho::STIMap& map, const moho::CHeightField& field, std::vector<std::uint16_t>& heights) {
      map.mWaterEnabled = 1u;
      map.mWaterElevation = waterElevation;
      map.mWaterElevationDeep = waterElevation - 2.0f;
      map.mWaterElevationAbyss = waterElevation - 4.0f;

      const auto waterWord = static_cast<std::uint16_t>(waterElevation * 128.0f);
      // Alternate +/-0.125 world units (0.25 peak-to-trough) every 2 cells so every tier>=1 node crosses water while
      // the stock view error accepts coarse tiers and scfa-re's shore tessellation tries to split all the way to
      // tier 1.
      for (int z = 0; z < field.height; ++z) {
        for (int x = 0; x < field.width; ++x) {
          const bool dry = ((x & 2) == 0) && ((z & 2) == 0);
          heights[static_cast<std::size_t>(x + z * field.width)] =
            static_cast<std::uint16_t>(dry ? (waterWord + 16u) : (waterWord - 16u));
        }
      }
      // Add one small peak in each quadrant so every quadrant still splits below root even at coarse stock LOD.
      const int quarter = static_cast<int>(mapSize / 4u);
      const int threeQuarters = static_cast<int>((mapSize * 3u) / 4u);
      const std::uint16_t peakWord = static_cast<std::uint16_t>(waterWord + 512u);
      heights[static_cast<std::size_t>(quarter + quarter * field.width)] = peakWord;
      heights[static_cast<std::size_t>(threeQuarters + quarter * field.width)] = peakWord;
      heights[static_cast<std::size_t>(quarter + threeQuarters * field.width)] = peakWord;
      heights[static_cast<std::size_t>(threeQuarters + threeQuarters * field.width)] = peakWord;
    }
    );
  }

  std::unique_ptr<moho::IWldTerrainRes> MakeDenseDryPatchMap(
    const std::uint32_t mapSize,
    const int patchSpan
  )
  {
    constexpr std::uint16_t kBaseWord = 4096u; // 32.0 world units
    return MakeTestTerrainRes(
      mapSize,
      kBaseWord,
      [patchSpan](moho::STIMap& map, const moho::CHeightField& field, std::vector<std::uint16_t>& heights) {
      // Enable sea water far below the 32.0-unit plateau so CTesselator::Rebuild activates shore-budget tracking
      // while every terrain node remains strictly dry/inland (neither crossing nor near water).
      map.mWaterEnabled = 1u;
      map.mWaterElevation = 1.0f;
      map.mWaterElevationDeep = 0.0f;
      map.mWaterElevationAbyss = -1.0f;

      // 2.0 world units of alternating relief inside [0, patchSpan) forces full tier-0 splits at the stock view error
      // (~60k vertices when patchSpan=244), while a 2x-4x relaxation of ren_maxViewError accepts coarse nodes.
      for (int z = 0; z < patchSpan; ++z) {
        for (int x = 0; x < patchSpan; ++x) {
          const bool raised = ((x ^ z) & 1) != 0;
          heights[static_cast<std::size_t>(x + z * field.width)] =
            static_cast<std::uint16_t>(raised ? (kBaseWord + 256u) : kBaseWord);
        }
      }
    }
    );
  }

  std::unique_ptr<moho::IWldTerrainRes> MakeNearWaterRippleMap(
    const std::uint32_t mapSize,
    const float waterElevation
  )
  {
    return MakeTestTerrainRes(
      mapSize,
      0u,
      [waterElevation](moho::STIMap& map, const moho::CHeightField& field, std::vector<std::uint16_t>& heights) {
      map.mWaterEnabled = 1u;
      map.mWaterElevation = waterElevation;
      map.mWaterElevationDeep = waterElevation - 2.0f;
      map.mWaterElevationAbyss = waterElevation - 4.0f;

      const auto waterWord = static_cast<std::uint16_t>(waterElevation * 128.0f);
      // Keep every sample just above water (water + 0.0625 to water + 0.625) with 1-cell alternating ripples so no
      // node crosses water, every node sits within its own error of the water level (nearWaterSurface == true),
      // the stock view error accepts coarse tiers, and ren_ShoreTessCoeff = 0.1 splits past kTerrainShoreVertexBudget.
      for (int z = 0; z < field.height; ++z) {
        for (int x = 0; x < field.width; ++x) {
          const bool raised = ((x ^ z) & 1) != 0;
          heights[static_cast<std::size_t>(x + z * field.width)] =
            static_cast<std::uint16_t>(raised ? (waterWord + 80u) : (waterWord + 8u));
        }
      }
    }
    );
  }

  void ExpectBudgetedBackoffMesh(
    const moho::CTesselator& tesselator
  )
  {
    const std::int32_t terrainVerts = tesselator.GetSkirtVertexStart();
    const std::int32_t totalVerts = tesselator.GetRectCacheCount();
    const std::int32_t terrainIndices = tesselator.GetSkirtIndexStart();

    EXPECT_GT(moho::CTesselator::LastRebuildPassCount(), 1);
    EXPECT_GT(terrainIndices, 0);
    EXPECT_EQ(terrainIndices % 3, 0);
    EXPECT_LE(terrainVerts, moho::kTerrainShoreVertexBudget);
    EXPECT_LT(totalVerts, 65000);

    // Every emitted triangle must have three distinct, in-bounds vertices (no clamping onto vertex 64999).
    const std::uint16_t* const indices = tesselator.GetCollisionIndexData();
    int degenerateCount = 0;
    for (std::int32_t i = 0; i + 2 < terrainIndices; i += 3) {
      const std::uint16_t i0 = indices[i + 0];
      const std::uint16_t i1 = indices[i + 1];
      const std::uint16_t i2 = indices[i + 2];
      ASSERT_LT(i0, totalVerts);
      ASSERT_LT(i1, totalVerts);
      ASSERT_LT(i2, totalVerts);
      if (i0 == i1 || i1 == i2 || i0 == i2) {
        ++degenerateCount;
      }
    }
    EXPECT_EQ(degenerateCount, 0);
  }
  /**
   * A decal's matrix from the ground to its picture (0 to 1 both ways): moved, turned, tilted by `tilt`, scaled.
   */
  moho::VMatrix4 DecalMatrix(
    const float x,
    const float y,
    const float z,
    const float turn,
    const float tilt,
    const float width,
    const float length
  )
  {
    const float c = std::cos(turn);
    const float s = std::sin(turn);
    const float ct = std::cos(tilt);
    const float st = std::sin(tilt);
    moho::VMatrix4 matrix = moho::VMatrix4::Identity();
    matrix.r[0] = {c / width, 0.0f, -s * ct / length, 0.0f};
    matrix.r[1] = {0.0f, 0.0f, st / length, 0.0f};
    matrix.r[2] = {s / width, 0.0f, c * ct / length, 0.0f};
    matrix.r[3] = {
      -(x * matrix.r[0].x + z * matrix.r[2].x), 0.0f, -(x * matrix.r[0].z + y * matrix.r[1].z + z * matrix.r[2].z), 1.0f
    };
    return matrix;
  }

  /**
   * Hilly ground of 64 x 64 units in cells of `cell`, two triangles each, into the tesselator's lanes.
   */
  void AddHills(
    moho::CTesselator& tesselator,
    const int cell
  )
  {
    const int across = 64 / cell + 1;
    const auto base = static_cast<std::uint16_t>(tesselator.mRectCache.Size());
    for (int z = 0; z < across; ++z) {
      for (int x = 0; x < across; ++x) {
        const float height = 20.0f + 6.0f * std::sin(static_cast<float>(x * cell) * 0.2f) +
          4.0f * std::cos(static_cast<float>(z * cell) * 0.31f);
        tesselator.mRectCache.PushBack(
          Rect16{
            static_cast<std::uint16_t>(x * cell),
            static_cast<std::uint16_t>(height * 128.0f),
            static_cast<std::uint16_t>(z * cell),
            1U
          }
        );
      }
    }
    for (int z = 0; z + 1 < across; ++z) {
      for (int x = 0; x + 1 < across; ++x) {
        const auto at = static_cast<std::uint16_t>(base + z * across + x);
        const auto below = static_cast<std::uint16_t>(at + across);
        for (const int index : {at + 0, below + 0, at + 1, at + 1, below + 0, below + 1}) {
          tesselator.mCollisionRectLut.PushBack(static_cast<std::uint16_t>(index));
        }
      }
    }
  }

  /**
   * Whether any of a triangle's ground shows a part of the decal's picture, by trying points all over it.
   */
  bool ShowsDecal(
    const moho::CTesselator& tesselator,
    const std::uint16_t* const triangle,
    const moho::VMatrix4& toDecal
  )
  {
    constexpr int kSteps = 24;
    const Rect16* const vertices = tesselator.GetRectCacheData();
    for (int i = 0; i <= kSteps; ++i) {
      for (int j = 0; i + j <= kSteps; ++j) {
        const float weights[3] = {
          static_cast<float>(i) / kSteps, static_cast<float>(j) / kSteps, static_cast<float>(kSteps - i - j) / kSteps
        };
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        for (int corner = 0; corner < 3; ++corner) {
          const Rect16& vertex = vertices[triangle[corner]];
          x += weights[corner] * static_cast<float>(vertex.xPos);
          y += weights[corner] * static_cast<float>(vertex.xSize) / 128.0f;
          z += weights[corner] * static_cast<float>(vertex.zPos);
        }
        const float u = x * toDecal.r[0].x + y * toDecal.r[1].x + z * toDecal.r[2].x + toDecal.r[3].x;
        const float v = x * toDecal.r[0].z + y * toDecal.r[1].z + z * toDecal.r[2].z + toDecal.r[3].z;
        if (u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f) {
          return true;
        }
      }
    }
    return false;
  }

  /**
   * ren_DecalTrim: no triangle that shows a part of the decal goes, the others mostly do, and what was in the lane
   * before the decal stays as it was.
   */
  TEST_F(
    TesselatorFixture,
    ADecalDropsOnlyTrianglesOutsideItsSquare
  )
  {
    std::size_t before = 0U;
    std::size_t after = 0U;
    std::size_t showing = 0U;
    for (const float tilt : {0.0f, -0.4783f, 0.3f}) {
      for (const float turn : {0.0f, 0.4f, 0.785f, 2.6f, -1.9f}) {
        for (const int cell : {1, 4, 8}) {
          moho::CTesselator& tesselator = *mTesselator;
          tesselator.mRectCache.clear();
          tesselator.mCollisionRectLut.clear();
          for (const int index : {7, 8, 9}) {
            tesselator.mCollisionRectLut.PushBack(static_cast<std::uint16_t>(index));
          }
          AddHills(tesselator, cell);
          const auto first = static_cast<std::int32_t>(3);
          const std::vector<std::uint16_t> all(
            tesselator.mCollisionRectLut.begin(), tesselator.mCollisionRectLut.end()
          );
          const moho::VMatrix4 toDecal = DecalMatrix(30.0f, 22.0f, 34.0f, turn, tilt, 22.0f, 17.0f);

          const std::uint32_t left = tesselator.DropTrianglesOutsideDecal(first, toDecal, false);

          ASSERT_EQ(tesselator.mCollisionRectLut.Size(), static_cast<std::size_t>(first) + left);
          ASSERT_EQ(left % 3U, 0U);
          ASSERT_TRUE(std::equal(all.begin(), all.begin() + first, tesselator.mCollisionRectLut.begin()));
          std::size_t at = static_cast<std::size_t>(first); // the kept triangles come in their old order
          for (std::size_t old = at; old < all.size(); old += 3U) {
            const bool kept = at + 3U <= tesselator.mCollisionRectLut.Size() &&
              std::equal(all.begin() + old, all.begin() + old + 3U, tesselator.mCollisionRectLut.begin() + at);
            const bool shows = ShowsDecal(tesselator, &all[old], toDecal);
            ASSERT_TRUE(kept || !shows) << "cell " << cell << ", turn " << turn << ", tilt " << tilt;
            at += kept ? 3U : 0U;
            showing += shows ? 1U : 0U;
          }
          ASSERT_EQ(at, tesselator.mCollisionRectLut.Size());
          before += (all.size() - static_cast<std::size_t>(first)) / 3U;
          after += left / 3U;
        }
      }
    }
    std::printf("  %zu triangles, %zu kept, %zu show a decal\n", before, after, showing);
    EXPECT_GT(showing, 1000U);
    EXPECT_LT(after, showing * 5U / 4U);
  }

  TEST_F(
    TesselatorFixture,
    ATiltedDecalLiftedOntoTheWaterKeepsItsTriangles
  )
  {
    AddHills(*mTesselator, 4);
    const auto all = static_cast<std::uint32_t>(mTesselator->mCollisionRectLut.Size());
    const moho::VMatrix4 tilted = DecalMatrix(30.0f, 22.0f, 34.0f, 0.4f, 0.3f, 22.0f, 17.0f);
    EXPECT_EQ(mTesselator->DropTrianglesOutsideDecal(0, tilted, true), all);
    const moho::VMatrix4 level = DecalMatrix(30.0f, 22.0f, 34.0f, 0.4f, 0.0f, 22.0f, 17.0f);
    EXPECT_LT(mTesselator->DropTrianglesOutsideDecal(0, level, true), all / 2U);
    const moho::VMatrix4 away = DecalMatrix(300.0f, 22.0f, 34.0f, 0.4f, 0.0f, 22.0f, 17.0f);
    EXPECT_EQ(mTesselator->DropTrianglesOutsideDecal(0, away, false), 0U);
  }
} // namespace

// The terrain effect's HeightScale: heights are stored in 1/128 units.
TEST_F(
  TesselatorFixture,
  HeightScaleIsOneHundredTwentyEighth
)
{
  EXPECT_EQ(mTesselator->GetHeightScale(), 0.0078125f);
}

/**
 * A rect added at (x, z) is found there through the 512 x 512 lookup ring; another rect landing in the same
 * slot (coordinates equal modulo 512) takes the slot over, and the first no longer answers.
 */
TEST_F(
  TesselatorFixture,
  LookupFindsTheLatestRectInEachSlot
)
{
  EXPECT_EQ(mTesselator->AddRect(RectAt(10, 20)), 0u);
  EXPECT_EQ(mTesselator->AddRect(RectAt(11, 20)), 1u);
  EXPECT_EQ(mTesselator->GetData(20, 10), 0);
  EXPECT_EQ(mTesselator->GetData(20, 11), 1);

  EXPECT_EQ(mTesselator->AddRect(RectAt(10 + 512, 20 + 512)), 2u);
  EXPECT_EQ(mTesselator->GetData(20 + 512, 10 + 512), 2);
  EXPECT_EQ(mTesselator->GetData(20, 10), -1); // the slot now holds the other rect
  EXPECT_EQ(mTesselator->GetRectCacheCount(), 3);
}

/**
 * GetIndexAt samples the heightfield at the cell times 2^size, clamped to the field, stores the height in the
 * rect's xSize (word * 1/128 * 128), and hands back the cached index on the next request.
 */
TEST_F(
  TesselatorFixture,
  IndexAtSamplesClampsAndCaches
)
{
  const std::uint16_t first = mTesselator->GetIndexAt(1, 3, 5); // sample (6, 10)
  const Rect16 sampled = mTesselator->GetRectCacheData()[first];
  EXPECT_EQ(sampled.xPos, 6u);
  EXPECT_EQ(sampled.zPos, 10u);
  EXPECT_EQ(sampled.xSize, 610u);
  EXPECT_EQ(sampled.zSize, 1u);
  EXPECT_EQ(mTesselator->GetIndexAt(1, 3, 5), first);
  EXPECT_EQ(mTesselator->GetRectCacheCount(), 1);

  // Past the edge the sample clamps to the last column or row, but the rect keeps the asked-for position.
  const auto heightAt = [this](const int size, const int x, const int z) {
    return mTesselator->GetRectCacheData()[mTesselator->GetIndexAt(size, x, z)].xSize;
  };
  const std::uint16_t outside = mTesselator->GetIndexAt(2, 50, 60); // (200, 240)
  const Rect16 clamped = mTesselator->GetRectCacheData()[outside];
  EXPECT_EQ(clamped.xPos, 200u);
  EXPECT_EQ(clamped.zPos, 240u);
  EXPECT_EQ(clamped.xSize, Sample(mLastX, mLastZ));
  EXPECT_EQ(heightAt(0, 200, 40), Sample(mLastX, 40)) << "x past the edge";
  EXPECT_EQ(heightAt(0, 40, 200), Sample(40, mLastZ)) << "z past the edge";
  EXPECT_EQ(heightAt(0, mLastX, mLastZ), Sample(mLastX, mLastZ)) << "the last sample itself";
  EXPECT_EQ(heightAt(0, 30, 31), Sample(30, 31)) << "inside";
}

/**
 * A collision quad adds four rects (x, height * 128, z, 1) and the two triangles {2, 1, 0} and {1, 2,
 * 3}, reporting where they start.
 */
TEST_F(
  TesselatorFixture,
  CollisionQuadAddsFourRectsAndTwoTriangles
)
{
  ASSERT_EQ(mTesselator->AddRect(RectAt(1, 1)), 0u); // something before, so the starts are not zero
  const moho::math::Vector3f corners[4] = {
    {10.0f, 1.5f, 20.0f}, {11.0f, 2.0f, 20.0f}, {10.0f, 2.5f, 21.0f}, {11.0f, 3.0f, 21.0f}
  };
  std::int32_t indexStart = -1;
  std::uint32_t indexCount = 0;
  std::int32_t rectStart = -1;
  std::int32_t lastRect = 0;
  const std::uint16_t* const last =
    mTesselator->EmitCollisionQuad(corners, &indexStart, &indexCount, &rectStart, &lastRect);

  EXPECT_EQ(rectStart, 1);
  EXPECT_EQ(lastRect, 4);
  EXPECT_EQ(indexStart, 0);
  EXPECT_EQ(indexCount, 6u);
  ASSERT_EQ(mTesselator->GetCollisionIndexCount(), 6);
  const std::uint16_t* const indices = mTesselator->GetCollisionIndexData();
  const std::uint16_t expected[6] = {3, 2, 1, 2, 3, 4};
  for (int i = 0; i < 6; ++i) {
    EXPECT_EQ(indices[i], expected[i]) << "index " << i;
  }
  EXPECT_EQ(last, indices + 5);

  const Rect16* const rects = mTesselator->GetRectCacheData();
  EXPECT_EQ(rects[1].xPos, 10u);
  EXPECT_EQ(rects[1].xSize, 192u); // 1.5 * 128
  EXPECT_EQ(rects[1].zPos, 20u);
  EXPECT_EQ(rects[4].xPos, 11u);
  EXPECT_EQ(rects[4].xSize, 384u); // 3.0 * 128
  EXPECT_EQ(rects[4].zPos, 21u);
}

/**
 * The cache holds at most 65000 rects; past that AddRect stores nothing and
 * answers the last index.
 */
TEST_F(
  TesselatorFixture,
  CacheStopsAtSixtyFiveThousandRects
)
{
  for (std::uint32_t i = 0; i < 65000u; ++i) {
    ASSERT_EQ(
      mTesselator->AddRect(RectAt(static_cast<std::uint16_t>(i % 256), static_cast<std::uint16_t>(i / 256))), i
    );
  }
  EXPECT_EQ(mTesselator->AddRect(RectAt(300, 300)), 64999u);
  EXPECT_EQ(mTesselator->GetRectCacheCount(), 65000);
}

TEST(
  TerrainIndexBudget,
  GrowsIndexCapacityAndClampsDrawRanges
)
{
  EXPECT_EQ(moho::NextTerrainIndexCapacity(moho::kInitialTerrainIndexCapacity, 120000), 199998);
  EXPECT_EQ(moho::NextTerrainIndexCapacity(moho::kInitialTerrainIndexCapacity, 302781), 399996);
  EXPECT_EQ(moho::NextTerrainIndexCapacity(moho::kInitialTerrainIndexCapacity, 412707), 799992);
  EXPECT_EQ(moho::NextTerrainIndexCapacity(799992, 50000), 799992);
  EXPECT_EQ(
    moho::NextTerrainIndexCapacity(moho::kInitialTerrainIndexCapacity, 10000000), moho::kMaxTerrainIndexCapacity
  );
  EXPECT_EQ(moho::NextTerrainIndexCapacity(moho::kInitialTerrainIndexCapacity, 302781) % 3, 0);
  EXPECT_EQ(moho::kMaxTerrainIndexCapacity % 3, 0);

  // Grown index buffer draws ranges past the legacy 199998 cap.
  EXPECT_EQ(moho::ClampTerrainIndexRange(0, 260598, 399996), 260598);

  // Overflowing normal-map tile range clamps to a triangle-aligned prefix instead of skipping the whole tile.
  EXPECT_EQ(moho::ClampTerrainIndexRange(184998, 60504, 199998), 15000);
  EXPECT_EQ(moho::ClampTerrainIndexRange(199990, 30, 199998), 6);

  // Exact-fit draw is preserved, while out-of-bounds skirt ranges return 0.
  EXPECT_EQ(moho::ClampTerrainIndexRange(0, 199998, 199998), 199998);
  EXPECT_EQ(moho::ClampTerrainIndexRange(199998, 600, 199998), 0);
  EXPECT_EQ(moho::ClampTerrainIndexRange(210000, 600, 199998), 0);
  EXPECT_EQ(moho::ClampTerrainIndexRange(-3, 60, 199998), 0);
  EXPECT_EQ(moho::ClampTerrainIndexRange(0, 0, 199998), 0);

  // Decal/range bounds check rejects negative starts, non-positive counts, and out-of-range spans.
  EXPECT_TRUE(moho::TerrainIndexRangeFits(0, 6));
  EXPECT_TRUE(moho::TerrainIndexRangeFits(moho::kMaxTerrainIndexCapacity - 6, 6));
  EXPECT_FALSE(moho::TerrainIndexRangeFits(moho::kMaxTerrainIndexCapacity - 3, 6));
  EXPECT_TRUE(moho::TerrainIndexRangeFits(0, 6, 199998));
  EXPECT_TRUE(moho::TerrainIndexRangeFits(199992, 6, 199998));
  EXPECT_FALSE(moho::TerrainIndexRangeFits(199995, 6, 199998));
  EXPECT_FALSE(moho::TerrainIndexRangeFits(-3, 6, 199998));
  EXPECT_FALSE(moho::TerrainIndexRangeFits(0, 0, 199998));
  EXPECT_FALSE(moho::TerrainIndexRangeFits(0, -6, 199998));
  constexpr std::int32_t kMaxI32 = std::numeric_limits<std::int32_t>::max();
  EXPECT_FALSE(moho::TerrainIndexRangeFits(kMaxI32 - 3, 6, kMaxI32));
  EXPECT_TRUE(moho::TerrainIndexRangeFits(kMaxI32 - 6, 6, kMaxI32));
}

TEST(
  TerrainIndexBudget,
  UploadsAndClampsIntoLockedSheet
)
{
  const std::vector<std::uint16_t> source = {10u, 20u, 30u, 40u, 50u, 60u, 70u, 80u, 90u};

  // Null sheet, null source, or non-positive count must not resize, lock, or unlock.
  FakeIndexSheet sheet(6u);
  EXPECT_EQ(moho::ClampTerrainIndexRange(nullptr, 0, 100), 0);
  EXPECT_EQ(moho::UploadTerrainIndices(nullptr, source.data(), 6), 0);
  EXPECT_EQ(moho::UploadTerrainIndices(&sheet, nullptr, 6), 0);
  EXPECT_EQ(moho::UploadTerrainIndices(&sheet, source.data(), 0), 0);
  EXPECT_EQ(moho::UploadTerrainIndices(&sheet, source.data(), -12), 0);
  EXPECT_EQ(sheet.mResizeCalls, 0);
  EXPECT_EQ(sheet.mLockCalls, 0);
  EXPECT_EQ(sheet.mUnlockCalls, 0);

  // Within-capacity upload does not trigger a resize.
  EXPECT_EQ(moho::UploadTerrainIndices(&sheet, source.data(), 6), 6);
  EXPECT_EQ(sheet.mResizeCalls, 0);
  EXPECT_EQ(sheet.mLockCalls, 1);
  EXPECT_EQ(sheet.mUnlockCalls, 1);
  EXPECT_EQ(sheet.mLastLockCount, 6u);

  // Sheet grows to fit the requested upload, copies every requested index without touching trailing guard slots,
  // and sheet-based range clamping reflects the grown capacity.
  EXPECT_EQ(moho::UploadTerrainIndices(&sheet, source.data(), static_cast<std::int32_t>(source.size())), 9);
  EXPECT_EQ(sheet.mResizeCalls, 1);
  EXPECT_EQ(sheet.GetSize(), 12u);
  EXPECT_EQ(sheet.mLockCalls, 2);
  EXPECT_EQ(sheet.mUnlockCalls, 2);
  EXPECT_EQ(sheet.mLastLockStart, 0u);
  EXPECT_EQ(sheet.mLastLockCount, 9u);
  for (std::size_t i = 0; i < source.size(); ++i) {
    EXPECT_EQ(static_cast<std::uint16_t>(sheet.mData[i]), source[i]);
  }
  EXPECT_EQ(sheet.mData[sheet.mSize], FakeIndexSheet::kGuardSentinel);
  EXPECT_EQ(moho::ClampTerrainIndexRange(&sheet, 6, 9), 6);

  // Over-max upload caps both resize and Lock count at kMaxTerrainIndexCapacity.
  FakeIndexSheet capSheet(static_cast<std::uint32_t>(moho::kInitialTerrainIndexCapacity), true, true);
  EXPECT_EQ(moho::UploadTerrainIndices(&capSheet, source.data(), 10000000), 0);
  EXPECT_EQ(capSheet.mResizeCalls, 1);
  EXPECT_EQ(capSheet.GetSize(), static_cast<std::uint32_t>(moho::kMaxTerrainIndexCapacity));
  EXPECT_EQ(capSheet.mLastLockCount, static_cast<std::uint32_t>(moho::kMaxTerrainIndexCapacity));
  EXPECT_EQ(capSheet.mUnlockCalls, 0);

  // If SetSize fails, upload clamps both Lock and std::copy_n to the sheet's actual capacity.
  FakeIndexSheet fixedSheet(6u, false);
  EXPECT_EQ(moho::UploadTerrainIndices(&fixedSheet, source.data(), static_cast<std::int32_t>(source.size())), 6);
  EXPECT_EQ(fixedSheet.mResizeCalls, 1);
  EXPECT_EQ(fixedSheet.mLockCalls, 1);
  EXPECT_EQ(fixedSheet.mUnlockCalls, 1);
  EXPECT_EQ(fixedSheet.mLastLockCount, 6u);
  for (std::size_t i = 0; i < 6u; ++i) {
    EXPECT_EQ(static_cast<std::uint16_t>(fixedSheet.mData[i]), source[i]);
  }
  for (std::size_t i = 0; i < FakeIndexSheet::kGuardCount; ++i) {
    EXPECT_EQ(fixedSheet.mData[fixedSheet.mSize + i], FakeIndexSheet::kGuardSentinel);
  }

  // If Lock returns nullptr, upload reports 0 without writing or unlocking.
  FakeIndexSheet nullLockSheet(12u, true, true);
  EXPECT_EQ(moho::UploadTerrainIndices(&nullLockSheet, source.data(), 6), 0);
  EXPECT_EQ(nullLockSheet.mLockCalls, 1);
  EXPECT_EQ(nullLockSheet.mUnlockCalls, 0);
}

TEST(
  TesselatorShoreBudget,
  RebuildBacksOffShoreSplitsBeforeVertexCap
)
{
  constexpr float kWaterElevation = 17.5f;

  // Dense 512x512 undulating shoreline map that overflows 65,000 vertices under default shore tessellation.
  std::unique_ptr<moho::IWldTerrainRes> terrainRes = MakeUndulatingShoreMap(512u, kWaterElevation);
  moho::GeomCamera3 camera = MakeTopDownCamera(512.0f, kWaterElevation, 0.70f);
  auto tesselator = std::make_unique<moho::CTesselator>(terrainRes->GetHeightField());

  // Baseline check: stock shore settings stay well below the vertex budget on this map.
  {
    const ScopedShoreTessVars retailGuard(0.0f, 1.0f);
    tesselator->Rebuild(&camera, terrainRes.get());
    ASSERT_LT(tesselator->GetSkirtVertexStart(), moho::kTerrainShoreVertexBudget);
  }

  const ScopedShoreTessVars guard(0.002f, 0.1f);
  tesselator->Rebuild(&camera, terrainRes.get());

  ExpectBudgetedBackoffMesh(*tesselator);

  // Bottom-right quadrant still receives real tessellated triangles.
  std::int32_t brStart = 0;
  std::uint32_t brCount = 0;
  std::int32_t brMin = 0;
  std::int32_t brMax = 0;
  EXPECT_TRUE(tesselator->Tesselate(256, 256, 256, &brStart, &brCount, &brMin, &brMax));
  EXPECT_GT(brCount, 0u);
  EXPECT_LE(brStart + static_cast<std::int32_t>(brCount), tesselator->GetCollisionIndexCount());
}

TEST(
  TesselatorShoreBudget,
  RebuildBacksOffShoreCoeffOnlyBeforeVertexCap
)
{
  constexpr float kWaterElevation = 17.5f;

  std::unique_ptr<moho::IWldTerrainRes> terrainRes = MakeNearWaterRippleMap(512u, kWaterElevation);
  moho::GeomCamera3 camera = MakeTopDownCamera(512.0f, kWaterElevation, 0.70f);
  auto tesselator = std::make_unique<moho::CTesselator>(terrainRes->GetHeightField());

  // Baseline check: stock shore settings stay well below the vertex budget on this near-water map.
  {
    const ScopedShoreTessVars retailGuard(0.0f, 1.0f);
    tesselator->Rebuild(&camera, terrainRes.get());
    ASSERT_LT(tesselator->GetSkirtVertexStart(), moho::kTerrainShoreVertexBudget);
  }

  // With ren_ShoreTessCell disabled, overflow comes purely from ren_ShoreTessCoeff near the water surface.
  const ScopedShoreTessVars coeffOnlyGuard(0.0f, 0.1f);
  tesselator->Rebuild(&camera, terrainRes.get());

  ExpectBudgetedBackoffMesh(*tesselator);
}

TEST(
  TesselatorShoreBudget,
  RebuildPreservesSmallMapShoreDetail
)
{
  constexpr float kWaterElevation = 17.5f;

  // Within-budget 64x64 shoreline map still receives full shore refinement.
  std::unique_ptr<moho::IWldTerrainRes> terrainRes = MakeUndulatingShoreMap(64u, kWaterElevation);
  moho::GeomCamera3 camera = MakeTopDownCamera(64.0f, kWaterElevation, 0.70f);
  auto tesselator = std::make_unique<moho::CTesselator>(terrainRes->GetHeightField());

  std::int32_t retailIndices = 0;
  {
    const ScopedShoreTessVars retailGuard(0.0f, 1.0f);
    tesselator->Rebuild(&camera, terrainRes.get());
    retailIndices = tesselator->GetSkirtIndexStart();
  }

  std::int32_t refinedIndices = 0;
  {
    const ScopedShoreTessVars refinedGuard(0.002f, 0.1f);
    tesselator->Rebuild(&camera, terrainRes.get());
    refinedIndices = tesselator->GetSkirtIndexStart();
  }

  EXPECT_GT(refinedIndices, retailIndices);
  EXPECT_LT(tesselator->GetRectCacheCount(), moho::kTerrainShoreVertexBudget);
}

TEST(
  TesselatorShoreBudget,
  RetailSettingsDoNotRelaxViewError
)
{
  std::unique_ptr<moho::IWldTerrainRes> terrainRes = MakeDenseDryPatchMap(512u, 244);
  moho::GeomCamera3 camera = MakeTopDownCamera(512.0f, 32.0f, 0.70f);
  auto tesselator = std::make_unique<moho::CTesselator>(terrainRes->GetHeightField());

  const ScopedShoreTessVars retailGuard(0.0f, 1.0f);
  tesselator->Rebuild(&camera, terrainRes.get());

  // With shore tessellation disabled (stock settings), a ~60k-vertex dry terrain must not be globally coarsened
  // below kTerrainShoreVertexBudget.
  EXPECT_EQ(moho::CTesselator::LastRebuildPassCount(), 1);
  EXPECT_GT(tesselator->GetSkirtVertexStart(), moho::kTerrainShoreVertexBudget);
  EXPECT_LT(tesselator->GetRectCacheCount(), 65000);
}

TEST(
  TesselatorShoreBudget,
  DryTerrainWithDefaultShoreSettingsRunsSinglePass
)
{
  std::unique_ptr<moho::IWldTerrainRes> terrainRes = MakeDenseDryPatchMap(512u, 244);
  moho::GeomCamera3 camera = MakeTopDownCamera(512.0f, 32.0f, 0.70f);
  auto tesselator = std::make_unique<moho::CTesselator>(terrainRes->GetHeightField());

  const ScopedShoreTessVars defaultGuard(0.002f, 0.1f);
  tesselator->Rebuild(&camera, terrainRes.get());

  EXPECT_EQ(moho::CTesselator::LastRebuildPassCount(), 1);
  EXPECT_GT(tesselator->GetSkirtVertexStart(), moho::kTerrainShoreVertexBudget);
  EXPECT_LT(tesselator->GetRectCacheCount(), 65000);
}
