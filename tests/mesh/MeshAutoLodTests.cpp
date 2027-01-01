// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <set>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "moho/mesh/MeshAutoLod.h"
#include "moho/mesh/MeshBatchKey.h"
#include "moho/mesh/MeshDrawLimits.h"
#include "moho/resource/SScmFile.h"

namespace
{
  using moho::SScmVertex;
  using moho::autolod::Generate;
  using moho::autolod::Level;
  using moho::autolod::LevelSet;
  using moho::autolod::Options;

  struct TestMesh
  {
    std::vector<SScmVertex> vertices;
    std::vector<std::uint16_t> indices;

    [[nodiscard]] LevelSet Levels(
      const Options& options = {}
    ) const
    {
      return Generate(
        vertices.data(),
        static_cast<std::uint32_t>(vertices.size()),
        indices.data(),
        static_cast<std::uint32_t>(indices.size()),
        options
      );
    }
  };

  [[nodiscard]] SScmVertex Vertex(
    const float x,
    const float y,
    const float z,
    const float u,
    const float v,
    const std::uint8_t bone
  )
  {
    SScmVertex vertex{};
    vertex.mLocalPositionX = x;
    vertex.mLocalPositionY = y;
    vertex.mLocalPositionZ = z;
    vertex.mNormal[1] = 1.0f;
    vertex.mTangent[0] = 1.0f;
    vertex.mBinormal[2] = 1.0f;
    vertex.mTexCoord0[0] = u;
    vertex.mTexCoord0[1] = v;
    vertex.mBoneIndex = bone;
    return vertex;
  }

  /**
   * Appends a gently curved sheet of `cells` x `cells` quads from (x0, 0) to (x0 + size, size) and returns its
   * first vertex. The curve keeps the simplifier from flattening it for free.
   */
  std::uint16_t AppendSheet(
    TestMesh& mesh,
    const int cells,
    const float x0,
    const float size,
    const float u0,
    const float u1,
    const std::uint8_t bone
  )
  {
    const auto base = static_cast<std::uint16_t>(mesh.vertices.size());
    for (int row = 0; row <= cells; ++row) {
      for (int column = 0; column <= cells; ++column) {
        const float s = static_cast<float>(column) / static_cast<float>(cells);
        const float t = static_cast<float>(row) / static_cast<float>(cells);
        const float height = 0.05f * size * std::sin(s * 6.0f) * std::cos(t * 5.0f);
        mesh.vertices.push_back(Vertex(x0 + s * size, height, t * size, u0 + s * (u1 - u0), t, bone));
      }
    }
    const int stride = cells + 1;
    for (int row = 0; row < cells; ++row) {
      for (int column = 0; column < cells; ++column) {
        const auto a = static_cast<std::uint16_t>(base + row * stride + column);
        const auto b = static_cast<std::uint16_t>(a + 1);
        const auto c = static_cast<std::uint16_t>(a + stride);
        const auto d = static_cast<std::uint16_t>(c + 1);
        mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
      }
    }
    return base;
  }

  [[nodiscard]] std::uint64_t TriangleKey(
    std::uint16_t a,
    std::uint16_t b,
    std::uint16_t c
  )
  {
    std::uint16_t sorted[3] = {a, b, c};
    std::sort(sorted, sorted + 3);
    return (static_cast<std::uint64_t>(sorted[0]) << 32U) | (static_cast<std::uint64_t>(sorted[1]) << 16U) | sorted[2];
  }

  TEST(
    MeshAutoLod,
    LevelsShrinkAndTheirErrorsGrow
  )
  {
    TestMesh mesh;
    AppendSheet(mesh, 32, 0.0f, 4.0f, 0.0f, 1.0f, 0U);

    const LevelSet set = mesh.Levels();
    ASSERT_GE(set.levels.size(), 3U);

    std::uint32_t previousCount = static_cast<std::uint32_t>(mesh.indices.size());
    float previousError = 0.0f;
    std::uint32_t expectedFirst = 0U;
    for (const Level& level : set.levels) {
      EXPECT_EQ(level.firstIndex, expectedFirst);
      EXPECT_EQ(level.indexCount % 3U, 0U);
      EXPECT_LE(static_cast<float>(level.indexCount), static_cast<float>(previousCount) * Options{}.minimumGain);
      EXPECT_GE(level.indexCount, Options{}.minimumTriangles * 3U);
      EXPECT_GE(level.error, previousError);
      EXPECT_GT(level.error, 0.0f);
      for (std::uint32_t at = 0U; at < level.indexCount; at += 3U) {
        const std::uint16_t* const triangle = &set.indices[level.firstIndex + at];
        EXPECT_LT(triangle[0], mesh.vertices.size());
        EXPECT_LT(triangle[1], mesh.vertices.size());
        EXPECT_LT(triangle[2], mesh.vertices.size());
        EXPECT_TRUE(triangle[0] != triangle[1] && triangle[1] != triangle[2] && triangle[0] != triangle[2]);
      }
      expectedFirst += level.indexCount;
      previousCount = level.indexCount;
      previousError = level.error;
    }
    EXPECT_EQ(set.indices.size(), expectedFirst);
  }

  TEST(
    MeshAutoLod,
    NoCornerMovesToAnotherBone
  )
  {
    // Two sheets on different bones, a gap apart, joined by a strip of triangles that span both.
    TestMesh mesh;
    constexpr int kCells = 24;
    const std::uint16_t left = AppendSheet(mesh, kCells, 0.0f, 3.0f, 0.0f, 0.45f, 1U);
    const std::uint16_t right = AppendSheet(mesh, kCells, 3.2f, 3.0f, 0.55f, 1.0f, 2U);
    const int stride = kCells + 1;
    for (int row = 0; row < kCells; ++row) {
      const auto a = static_cast<std::uint16_t>(left + row * stride + kCells);
      const auto b = static_cast<std::uint16_t>(right + row * stride);
      const auto c = static_cast<std::uint16_t>(a + stride);
      const auto d = static_cast<std::uint16_t>(b + stride);
      mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
    }

    std::set<std::uint64_t> originals;
    for (std::size_t at = 0U; at < mesh.indices.size(); at += 3U) {
      originals.insert(TriangleKey(mesh.indices[at], mesh.indices[at + 1U], mesh.indices[at + 2U]));
    }

    const std::vector<std::uint8_t> locks = moho::autolod::BoneBoundaryLocks(
      mesh.vertices.data(),
      static_cast<std::uint32_t>(mesh.vertices.size()),
      mesh.indices.data(),
      static_cast<std::uint32_t>(mesh.indices.size())
    );
    EXPECT_EQ(locks[left + kCells], 1U);
    EXPECT_EQ(locks[right], 1U);
    EXPECT_EQ(locks[left], 0U);
    EXPECT_EQ(locks[right + kCells], 0U);

    const LevelSet set = mesh.Levels();
    ASSERT_GE(set.levels.size(), 2U);
    for (const Level& level : set.levels) {
      for (std::uint32_t at = 0U; at < level.indexCount; at += 3U) {
        const std::uint16_t* const triangle = &set.indices[level.firstIndex + at];
        const std::uint8_t bone = mesh.vertices[triangle[0]].mBoneIndex;
        if (mesh.vertices[triangle[1]].mBoneIndex != bone || mesh.vertices[triangle[2]].mBoneIndex != bone) {
          EXPECT_TRUE(originals.contains(TriangleKey(triangle[0], triangle[1], triangle[2])))
            << "a new triangle joins two bones";
        }
      }
    }
  }

  TEST(
    MeshAutoLod,
    PartsOfDifferentBonesThatTouchKeepTheirSharedEdge
  )
  {
    // Two sheets that meet along x = 2, each with its own vertices there.
    TestMesh mesh;
    constexpr int kCells = 16;
    const std::uint16_t left = AppendSheet(mesh, kCells, 0.0f, 2.0f, 0.0f, 0.5f, 1U);
    const std::uint16_t right = AppendSheet(mesh, kCells, 2.0f, 2.0f, 0.5f, 1.0f, 2U);
    // The curve makes the two edges' heights differ; give them one position each.
    const int stride = kCells + 1;
    for (int row = 0; row <= kCells; ++row) {
      SScmVertex& a = mesh.vertices[left + row * stride + kCells];
      SScmVertex& b = mesh.vertices[right + row * stride];
      b.mLocalPositionX = a.mLocalPositionX;
      b.mLocalPositionY = a.mLocalPositionY;
      b.mLocalPositionZ = a.mLocalPositionZ;
    }

    const std::vector<std::uint8_t> locks = moho::autolod::BoneBoundaryLocks(
      mesh.vertices.data(),
      static_cast<std::uint32_t>(mesh.vertices.size()),
      mesh.indices.data(),
      static_cast<std::uint32_t>(mesh.indices.size())
    );
    for (int row = 0; row <= kCells; ++row) {
      EXPECT_EQ(locks[left + row * stride + kCells], 1U);
      EXPECT_EQ(locks[right + row * stride], 1U);
    }

    // Every vertex of the shared edge is still drawn in every level, on both sides.
    const LevelSet set = mesh.Levels();
    ASSERT_FALSE(set.levels.empty());
    for (const Level& level : set.levels) {
      std::set<std::uint16_t> used(
        set.indices.begin() + level.firstIndex, set.indices.begin() + level.firstIndex + level.indexCount
      );
      for (int row = 0; row <= kCells; ++row) {
        EXPECT_TRUE(used.contains(static_cast<std::uint16_t>(left + row * stride + kCells)));
        EXPECT_TRUE(used.contains(static_cast<std::uint16_t>(right + row * stride)));
      }
    }
  }

  TEST(
    MeshAutoLod,
    NoTriangleCrossesATextureSeam
  )
  {
    // One bone, two sheets that meet along x = 2 with unrelated texture coordinates on each side.
    TestMesh mesh;
    constexpr int kCells = 16;
    const std::uint16_t left = AppendSheet(mesh, kCells, 0.0f, 2.0f, 0.0f, 0.4f, 0U);
    const std::uint16_t right = AppendSheet(mesh, kCells, 2.0f, 2.0f, 0.9f, 0.6f, 0U);
    const int stride = kCells + 1;
    for (int row = 0; row <= kCells; ++row) {
      SScmVertex& a = mesh.vertices[left + row * stride + kCells];
      SScmVertex& b = mesh.vertices[right + row * stride];
      b.mLocalPositionX = a.mLocalPositionX;
      b.mLocalPositionY = a.mLocalPositionY;
      b.mLocalPositionZ = a.mLocalPositionZ;
    }

    const LevelSet set = mesh.Levels();
    ASSERT_FALSE(set.levels.empty());
    for (const Level& level : set.levels) {
      for (std::uint32_t at = 0U; at < level.indexCount; at += 3U) {
        const std::uint16_t* const triangle = &set.indices[level.firstIndex + at];
        const bool first = triangle[0] < right;
        EXPECT_EQ(triangle[1] < right, first) << "a triangle takes corners from both sides of the seam";
        EXPECT_EQ(triangle[2] < right, first) << "a triangle takes corners from both sides of the seam";
      }
    }
  }

  TEST(
    MeshAutoLod,
    RefusesWhatItCannotSimplify
  )
  {
    TestMesh small;
    AppendSheet(small, 2, 0.0f, 1.0f, 0.0f, 1.0f, 0U); // 8 triangles, under the floor of 12
    EXPECT_TRUE(small.Levels().levels.empty());

    TestMesh broken;
    AppendSheet(broken, 16, 0.0f, 1.0f, 0.0f, 1.0f, 0U);
    broken.indices[10] = static_cast<std::uint16_t>(broken.vertices.size()); // one past the last vertex
    EXPECT_TRUE(broken.Levels().levels.empty());
    EXPECT_TRUE(broken.Levels().indices.empty());

    TestMesh none;
    EXPECT_TRUE(Generate(nullptr, 0U, nullptr, 0U, Options{}).levels.empty());

    TestMesh off;
    AppendSheet(off, 16, 0.0f, 1.0f, 0.0f, 1.0f, 0U);
    Options noLevels;
    noLevels.maximumLevels = 0U;
    EXPECT_TRUE(off.Levels(noLevels).levels.empty());
  }

  TEST(
    MeshAutoLod,
    SelectsTheCoarsestLevelWithinThePixelError
  )
  {
    LevelSet set;
    set.levels = {Level{0U, 300U, 0.01f}, Level{300U, 150U, 0.04f}, Level{450U, 60U, 0.20f}};

    // 1000 pixels per unit at distance one: at distance 100 a unit is 10 pixels.
    constexpr float kPixels = 1000.0f;
    EXPECT_EQ(moho::autolod::SelectLevel(set, 1.0f, 1.0f, kPixels, 1.0f), -1);  // 0.01 units = 10 pixels
    EXPECT_EQ(moho::autolod::SelectLevel(set, 10.0f, 1.0f, kPixels, 1.0f), 0);  // 1 pixel, 4, 20
    EXPECT_EQ(moho::autolod::SelectLevel(set, 40.0f, 1.0f, kPixels, 1.0f), 1);  // 0.25, 1, 5
    EXPECT_EQ(moho::autolod::SelectLevel(set, 200.0f, 1.0f, kPixels, 1.0f), 2); // 0.05, 0.2, 1
    EXPECT_EQ(moho::autolod::SelectLevel(set, 40.0f, 4.0f, kPixels, 1.0f), 0);  // a model four times the size
    EXPECT_EQ(moho::autolod::SelectLevel(set, 40.0f, 1.0f, kPixels, 0.2f), -1); // a stricter error
    EXPECT_EQ(moho::autolod::SelectLevel(set, 0.0f, 1.0f, kPixels, 1.0f), -1);  // at the eye
    EXPECT_EQ(moho::autolod::SelectLevel(LevelSet{}, 100.0f, 1.0f, kPixels, 1.0f), -1);
  }

  TEST(
    MeshAutoLod,
    MakesTheSameLevelsInTheBackground
  )
  {
    std::vector<std::shared_ptr<const moho::autolod::ComingLevels>> coming;
    std::vector<LevelSet> expected;
    for (int size = 8; size < 24; ++size) {
      TestMesh mesh; // gone before the other thread is done with it
      AppendSheet(mesh, size, 0.0f, 1.0f, 0.0f, 1.0f, 0U);
      expected.push_back(mesh.Levels());
      coming.push_back(
        moho::autolod::GenerateInBackground(
          mesh.vertices.data(),
          static_cast<std::uint32_t>(mesh.vertices.size()),
          mesh.indices.data(),
          static_cast<std::uint32_t>(mesh.indices.size()),
          Options{}
        )
      );
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    for (std::size_t index = 0U; index < coming.size(); ++index) {
      while (!coming[index]->ready.load(std::memory_order_acquire)) {
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        moho::autolod::TendBackground();
        std::this_thread::yield();
      }
      ASSERT_FALSE(expected[index].levels.empty());
      EXPECT_EQ(coming[index]->levels.indices, expected[index].indices);
      EXPECT_EQ(coming[index]->levels.levels.size(), expected[index].levels.size());
    }
    const auto nothing = moho::autolod::GenerateInBackground(nullptr, 0U, nullptr, 0U, Options{});
    EXPECT_TRUE(nothing->ready.load());
    EXPECT_TRUE(nothing->levels.levels.empty());
  }

  TEST(
    MeshAutoLod,
    CountsThePixelsASphereIsAcross
  )
  {
    EXPECT_FLOAT_EQ(moho::autolod::PixelsAcross(0.5f, 1920.0f, 1920.0f), 1.0f);
    EXPECT_FLOAT_EQ(moho::autolod::PixelsAcross(2.0f, 480.0f, 1920.0f), 16.0f);
    EXPECT_GT(moho::autolod::PixelsAcross(1.0f, 0.0f, 1920.0f), 1000.0f);  // at the eye
    EXPECT_GT(moho::autolod::PixelsAcross(1.0f, -5.0f, 1920.0f), 1000.0f); // behind it
  }

  TEST(
    MeshAutoLod,
    KnowsAWreckByItsShaderOrItsBlueprint
  )
  {
    EXPECT_TRUE(moho::autolod::IsWreckModel("Wreckage", "/units/uel0201/uel0201_mesh_wreck"));
    EXPECT_TRUE(moho::autolod::IsWreckModel("TMeshNoNormals", "/env/wreckage/props/generic/wreckage01_mesh"));
    // The mesh of a map's prop is named after its file, whose folder is written with a capital.
    EXPECT_TRUE(moho::autolod::IsWreckModel("TMeshNoNormals", "/env/Wreckage/props/Generic/Wreckage01_mesh"));
    EXPECT_FALSE(moho::autolod::IsWreckModel("TMeshNoNormals", "/env/wreck"));
    EXPECT_FALSE(moho::autolod::IsWreckModel("TMeshNoNormals", "_WREC"));
    EXPECT_TRUE(moho::autolod::IsWreckModel("BlackenedNormalMappedAlpha", "/units/ope2001/ope2001_mesh_wreck"));
    EXPECT_FALSE(moho::autolod::IsWreckModel("BlackenedNormalMappedAlpha", "/env/evergreen/props/trees/pine06_mesh"));
    EXPECT_FALSE(moho::autolod::IsWreckModel("Unit", "/units/uel0201/uel0201_mesh"));
    EXPECT_FALSE(moho::autolod::IsWreckModel("NormalMappedAlpha", "/env/evergreen/props/trees/pine06_mesh"));
    EXPECT_FALSE(moho::autolod::IsWreckModel("", ""));
  }

  /**
   * The ray-traced scene leaves out the wrecks past their blueprint's distance, so they may not share a batch with
   * the near ones.
   */
  TEST(
    MeshAutoLod,
    KeepsFarWrecksApartFromNearOnesInABatch
  )
  {
    moho::MeshBatchKey nearKey;
    nearKey.mIsStaticPose = 0U;
    nearKey.mLod = nullptr;
    nearKey.mSortKey = 1.0f;
    nearKey.mAutoLevel = 2U;
    moho::MeshBatchKey farKey = nearKey;
    const moho::MeshBatchKeyLess less;
    EXPECT_FALSE(less(nearKey, farKey));
    EXPECT_FALSE(less(farKey, nearKey));
    farKey.mFarWreck = true;
    EXPECT_TRUE(less(nearKey, farKey));
    EXPECT_FALSE(less(farKey, nearKey));
    farKey.mAutoLevel = 1U;
    EXPECT_TRUE(less(farKey, nearKey));
    EXPECT_FALSE(less(nearKey, farKey));
  }

  TEST(
    MeshDrawLimits,
    OversizedMeshStillGetsOneInstance
  )
  {
    using moho::meshdraw::InstanceBudget;
    EXPECT_EQ(InstanceBudget(65536U, 0), 0);
    EXPECT_EQ(InstanceBudget(0U, 17), 0);
    EXPECT_EQ(InstanceBudget(65536U, -1), 0);
    EXPECT_EQ(InstanceBudget(65536U, 128), 512);
    EXPECT_EQ(InstanceBudget(65536U, 65536), 1);
    EXPECT_EQ(InstanceBudget(65536U, 65537), 1);
    EXPECT_EQ(InstanceBudget(65536U, 76366), 1);
    EXPECT_EQ(InstanceBudget(UINT32_MAX, 1), INT32_MAX);
  }

  TEST(
    MeshDrawLimits,
    EachPassCoversTheSelectedRangeInWholeTriangles
  )
  {
    for (const auto triangles : {1U, 65535U, 65536U, 65537U, 76366U, 131072U, 131073U, 1000000U, 715827882U}) {
      for (const auto first : {0U, 229098U}) {
        for (const auto cap : {65536U, 1048575U, UINT32_MAX}) {
          for (int pass = 0; pass < 2; ++pass) {
            auto cursor = first;
            auto calls = 0U;
            moho::meshdraw::ForEachSlice(first, 3U * triangles, cap, [&](std::uint32_t start, std::uint32_t count) {
              EXPECT_EQ(start, cursor);
              EXPECT_GT(count, 0U);
              EXPECT_EQ(count % 3U, 0U);
              EXPECT_LE(count / 3U, cap);
              cursor += count;
              ++calls;
            });
            EXPECT_EQ(cursor, first + 3U * triangles);
            EXPECT_EQ(calls, 1U + (triangles - 1U) / cap);
          }
        }
      }
    }
  }

  TEST(
    MeshDrawLimits,
    EmptyAndInvalid
  )
  {
    const auto unexpected = [](std::uint32_t, std::uint32_t) {
      ADD_FAILURE();
    };
    moho::meshdraw::ForEachSlice(0U, 0U, 65536U, unexpected);
    moho::meshdraw::ForEachSlice(0U, 2U, 65536U, unexpected);
    moho::meshdraw::ForEachSlice(33U, 3U, 0U, unexpected);
    moho::meshdraw::ForEachSlice(UINT32_MAX - 1U, 3U, 65536U, unexpected);
  }
} // namespace
