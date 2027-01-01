// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Actual production budget, vertex and container types. No replacement allocator.
#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <random>
#include <thread>
#include <vector>

#include "scfa/core/containers/FastVector.h"
#include "moho/render/CDecalTypes.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/STIMap.h"
#include "moho/terrain/SplatBudget.h"
#include "moho/terrain/splat/CWldSplat.h"

namespace moho
{
  extern int ren_SplatStack; // CWldSplat.cpp
} // namespace moho

namespace
{
  using Vertex = moho::CWldSplat::SplatVertex;

  /**
   * Do not let a failing assertion contaminate another test's render-thread state.
   */
  struct ScopedBackoff
  {
    moho::splat_detail::AllocationBackoff previous = moho::splat_detail::Backoff();
    ScopedBackoff()
    {
      moho::splat_detail::Backoff() = {};
    }
    ~ScopedBackoff()
    {
      moho::splat_detail::Backoff() = previous;
    }
  };

  template <std::size_t N>
  void AppendQuad(
    scfa::core::FastVectorN<Vertex, N>& vertices,
    std::size_t id,
    float uv = 0.25f
  )
  {
    // Value-initialized, so every field not set below is zero.
    Vertex vertex{};
    vertex.mPosition.x = static_cast<float>(id);
    vertex.mPosition.y = vertex.mPosition.z = 0.0f;
    vertex.mTexCoord.x = uv;
    vertex.mTexCoord.y = 0.75f;
    for (std::size_t corner = 0; corner < 4; ++corner) {
      vertex.mAlpha = static_cast<float>(id * 4 + corner);
      vertices.PushBack(vertex);
    }
  }

  template <std::size_t N>
  void CheckPrefix(
    const scfa::core::FastVectorN<Vertex, N>& vertices,
    float uv = 0.25f
  )
  {
    ASSERT_EQ(vertices.Size() % 4, 0u);
    for (std::size_t i = 0; i < vertices.Size(); ++i) {
      EXPECT_FLOAT_EQ(vertices[i].mPosition.x, static_cast<float>(i / 4));
      EXPECT_FLOAT_EQ(vertices[i].mAlpha, static_cast<float>(i));
      EXPECT_FLOAT_EQ(vertices[i].mTexCoord.x, uv);
    }
  }

  template <std::size_t N>
  void CheckBudgets()
  {
    const ScopedBackoff isolate;
    scfa::core::FastVectorN<Vertex, N> vertices;
    const auto* inlineData = vertices.Data();
    constexpr std::size_t inlineQuads = N / 4;
    const std::size_t caps[] = {inlineQuads - 1, N, N * 5 / 2, N * 5};
    ASSERT_EQ(sizeof(Vertex), 28u);
    for (const int tier : {0, 1, 2, 3, -1, 4, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()}) {
      SCOPED_TRACE(::testing::Message() << "inline capacity=" << N << ", tier=" << tier);
      vertices.ResetStorageToInline();
      auto budget = moho::PrepareSplatOutput(vertices, tier);
      const auto cap = caps[tier >= 0 && tier <= 3 ? tier : 0];
      ASSERT_EQ(budget.limit, cap);
      ASSERT_EQ(budget.available, std::min(cap, inlineQuads));
      ASSERT_EQ(vertices.Data(), inlineData);
      ASSERT_EQ(vertices.Capacity(), N);
      ASSERT_TRUE(vertices.Empty());
      for (std::size_t quad = 0; quad < cap; ++quad) {
        if (quad >= budget.available) {
          ASSERT_TRUE(moho::TryGrowSplatOutput(vertices, budget));
          ASSERT_EQ(vertices.Size(), quad * 4);
          CheckPrefix(vertices);
        }
        AppendQuad(vertices, quad);
      }
      ASSERT_EQ(vertices.Size(), cap * 4);
      CheckPrefix(vertices);
      EXPECT_FALSE(moho::TryGrowSplatOutput(vertices, budget));
      EXPECT_LE(vertices.Capacity(), std::max(N, cap * 4));
      if (tier <= 0 || tier > 3) {
        EXPECT_EQ(vertices.Data(), inlineData);
        EXPECT_EQ(vertices.Capacity(), N);
      }
      const auto* allocated = vertices.Data();
      const auto capacity = vertices.Capacity();
      budget = moho::PrepareSplatOutput(vertices, tier);
      EXPECT_TRUE(vertices.Empty());
      EXPECT_EQ(vertices.Data(), allocated);
      EXPECT_EQ(vertices.Capacity(), capacity);
      if (tier == 3) {
        budget = moho::PrepareSplatOutput(vertices, 1);
        EXPECT_EQ(vertices.Data(), inlineData);
        EXPECT_EQ(vertices.Capacity(), N);
        EXPECT_EQ(budget.limit, caps[1]);
        EXPECT_TRUE(moho::TryGrowSplatOutput(vertices, budget));
      }
      budget = moho::PrepareSplatOutput(vertices, 0);
      EXPECT_TRUE(vertices.Empty());
      EXPECT_EQ(vertices.Data(), inlineData);
      EXPECT_EQ(vertices.Capacity(), N);
      EXPECT_EQ(budget.limit, caps[0]);
    }
  }

  /**
   * The collectors restart an atlas walk by clearing output, not by preparing a new view or releasing its storage.
   * Exercise that storage/budget contract at every growth boundary; this is not a call to UpdateRenderContext itself.
   */
  template <std::size_t N>
  void CheckAtlasRestartStorage()
  {
    const ScopedBackoff isolate;
    constexpr std::size_t inlineQuads = N / 4;
    for (const int tier : {0, 1, 2, 3}) {
      const auto limit = tier == 0 ? inlineQuads - 1 : inlineQuads * (tier == 1 ? 4 : tier == 2 ? 10 : 20);
      for (const std::size_t beforeRestart :
           {std::size_t(1),
            inlineQuads - 1,
            inlineQuads,
            inlineQuads + 1,
            inlineQuads * 2 + 1,
            inlineQuads * 4 + 1,
            inlineQuads * 8 + 1,
            inlineQuads * 16 + 1}) {
        if (beforeRestart > limit) {
          continue;
        }
        SCOPED_TRACE(::testing::Message() << "inline=" << N << ", tier=" << tier << ", prefix=" << beforeRestart);
        scfa::core::FastVectorN<Vertex, N> vertices;
        auto budget = moho::PrepareSplatOutput(vertices, tier);
        for (std::size_t quad = 0; quad < beforeRestart; ++quad) {
          if (quad >= budget.available) {
            ASSERT_TRUE(moho::TryGrowSplatOutput(vertices, budget));
          }
          AppendQuad(vertices, quad);
        }
        const auto* storage = vertices.Data();
        const auto capacity = vertices.Capacity();
        const auto available = budget.available;
        // As on REN_ResetSplatTextureBatcher, all previous UVs become stale.
        vertices.Clear();
        ASSERT_TRUE(vertices.Empty());
        ASSERT_EQ(vertices.Data(), storage);
        ASSERT_EQ(vertices.Capacity(), capacity);
        ASSERT_EQ(budget.available, available);
        ASSERT_EQ(budget.limit, limit);
        ASSERT_LE(budget.available * 4, vertices.Capacity());
        for (std::size_t quad = 0; quad < limit; ++quad) {
          if (quad >= budget.available) {
            ASSERT_TRUE(moho::TryGrowSplatOutput(vertices, budget));
          }
          ASSERT_LT(vertices.Size() + 3, vertices.Capacity());
          AppendQuad(vertices, quad, 0.5f);
        }
        CheckPrefix(vertices, 0.5f);
        ASSERT_EQ(vertices.Size(), limit * 4);
        EXPECT_FALSE(moho::TryGrowSplatOutput(vertices, budget));
      }
    }
  }

  template <std::size_t N>
  void CheckBackoffAfterRestart()
  {
    const ScopedBackoff isolate;
    scfa::core::FastVectorN<Vertex, N> vertices;
    auto budget = moho::PrepareSplatOutput(vertices, 3);
    ASSERT_TRUE(moho::TryGrowSplatOutput(vertices, budget));
    const auto retainedQuads = budget.available;
    const auto* retainedStorage = vertices.Data();
    for (std::size_t quad = 0; quad < retainedQuads; ++quad) {
      AppendQuad(vertices, quad);
    }
    // Seed the same state recorded by TryGrowSplatOutput's bad_alloc handler.
    // No process allocator is replaced or forced to fail in this native test.
    auto& backoff = moho::splat_detail::Backoff();
    const auto failedBytes = retainedQuads * 2 * 4 * sizeof(Vertex);
    backoff.Failed(failedBytes);
    vertices.Clear();
    for (std::size_t quad = 0; quad < retainedQuads; ++quad) {
      AppendQuad(vertices, quad, 0.5f);
    }
    for (unsigned retry = 0; retry < 32; ++retry) {
      ASSERT_FALSE(moho::TryGrowSplatOutput(vertices, budget));
      ASSERT_EQ(vertices.Data(), retainedStorage);
      ASSERT_EQ(vertices.Size(), retainedQuads * 4);
      ASSERT_EQ(budget.available, retainedQuads);
      ASSERT_EQ(backoff.skippedCalls, 31u - retry);
    }
    CheckPrefix(vertices, 0.5f);
    ASSERT_TRUE(moho::TryGrowSplatOutput(vertices, budget));
    EXPECT_EQ(budget.available, retainedQuads * 2);
    EXPECT_EQ(backoff.failedBytes, 0u);
    CheckPrefix(vertices, 0.5f);
  }

  template <std::size_t N>
  void CheckSparseOutputGrowth()
  {
    const ScopedBackoff isolate;
    scfa::core::FastVectorN<Vertex, N> vertices;
    auto budget = moho::PrepareSplatOutput(vertices, 1);
    // Atlas skips count toward the collectors' candidate cap without appending
    // vertices. At the first candidate growth boundary output can be sparse.
    AppendQuad(vertices, 0);
    ASSERT_TRUE(moho::TryGrowSplatOutput(vertices, budget));
    ASSERT_EQ(vertices.Size(), 4u);
    EXPECT_EQ(budget.available, N / 2);
    CheckPrefix(vertices);
    vertices.Clear();
    EXPECT_TRUE(vertices.Empty());
    EXPECT_EQ(budget.available, N / 2);
    EXPECT_EQ(vertices.Capacity(), N * 2);
  }
} // namespace

TEST(
  SplatBudget,
  HighAndMediumFidelityStorage
)
{
  CheckBudgets<10000>();
}
TEST(
  SplatBudget,
  LowFidelityStorage
)
{
  CheckBudgets<1000>();
}
TEST(
  SplatBudget,
  HighAndMediumAtlasRestartStorage
)
{
  CheckAtlasRestartStorage<10000>();
}
TEST(
  SplatBudget,
  LowAtlasRestartStorage
)
{
  CheckAtlasRestartStorage<1000>();
}
TEST(
  SplatBudget,
  HighAndMediumBackoffAfterRestart
)
{
  CheckBackoffAfterRestart<10000>();
}
TEST(
  SplatBudget,
  LowBackoffAfterRestart
)
{
  CheckBackoffAfterRestart<1000>();
}
TEST(
  SplatBudget,
  HighAndMediumSparseOutputGrowth
)
{
  CheckSparseOutputGrowth<10000>();
}
TEST(
  SplatBudget,
  LowSparseOutputGrowth
)
{
  CheckSparseOutputGrowth<1000>();
}

TEST(
  SplatBudget,
  AllocationBackoff
)
{
  moho::splat_detail::AllocationBackoff state;
  EXPECT_TRUE(state.Allow(100));
  state.Failed(100);
  EXPECT_TRUE(state.Allow(50));
  state.Succeeded(50);
  EXPECT_EQ(state.failedBytes, 100u);
  EXPECT_EQ(state.skippedCalls, 32u);
  for (unsigned i = 0; i < 32; ++i) {
    EXPECT_FALSE(state.Allow(i % 2 ? 100 : 200));
  }
  EXPECT_TRUE(state.Allow(100));
  state.Succeeded(100);
  EXPECT_EQ(state.failedBytes, 0u);
  EXPECT_EQ(state.skippedCalls, 0u);
  state.Failed(100);
  EXPECT_TRUE(state.Allow(50));
  state.Failed(50);
  EXPECT_FALSE(state.Allow(50));
  EXPECT_FALSE(state.Allow(100));
}

TEST(
  SplatBudget,
  DefaultAndInvalidViewsLeaveBackoffUntouched
)
{
  const ScopedBackoff isolate;
  auto& state = moho::splat_detail::Backoff();
  state.Failed(123456);
  for (const int tier : {0, -1, 4, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()}) {
    scfa::core::FastVectorN<Vertex, 1000> vertices;
    const auto* inlineStorage = vertices.Data();
    auto budget = moho::PrepareSplatOutput(vertices, tier);
    EXPECT_FALSE(moho::TryGrowSplatOutput(vertices, budget));
    EXPECT_EQ(vertices.Data(), inlineStorage);
    EXPECT_EQ(state.failedBytes, 123456u);
    EXPECT_EQ(state.skippedCalls, 32u);
  }
}

TEST(
  SplatBudget,
  BudgetSnapshotSurvivesPreferenceChange
)
{
  const ScopedBackoff isolate;
  scfa::core::FastVectorN<Vertex, 1000> vertices;
  int preference = 1;
  auto budget = moho::PrepareSplatOutput(vertices, preference);
  preference = 0;
  vertices.Clear();
  ASSERT_TRUE(moho::TryGrowSplatOutput(vertices, budget));
  EXPECT_EQ(budget.limit, 1000u);
  EXPECT_EQ(budget.available, 500u);
  const auto next = moho::PrepareSplatOutput(vertices, preference);
  EXPECT_EQ(next.limit, 249u);
  EXPECT_EQ(vertices.Capacity(), 1000u);
}

TEST(
  SplatBudget,
  SmallerFidelitySuccessPreservesLargerFailure
)
{
  const ScopedBackoff isolate;
  scfa::core::FastVectorN<Vertex, 10000> high;
  scfa::core::FastVectorN<Vertex, 1000> low;
  auto highBudget = moho::PrepareSplatOutput(high, 1);
  auto lowBudget = moho::PrepareSplatOutput(low, 1);
  auto& state = moho::splat_detail::Backoff();
  const auto failedBytes = 20000 * sizeof(Vertex);
  state.Failed(failedBytes);
  ASSERT_TRUE(moho::TryGrowSplatOutput(low, lowBudget));
  EXPECT_EQ(state.failedBytes, failedBytes);
  EXPECT_EQ(state.skippedCalls, 32u);
  EXPECT_FALSE(moho::TryGrowSplatOutput(high, highBudget));
  EXPECT_EQ(state.skippedCalls, 31u);
  EXPECT_EQ(high.Capacity(), 10000u);
}

TEST(
  SplatBudget,
  BackoffIsRenderThreadLocal
)
{
  const ScopedBackoff isolate;
  auto& state = moho::splat_detail::Backoff();
  state.Failed(56000);
  std::size_t initialFailedBytes = 1;
  unsigned initialSkippedCalls = 1;
  std::thread other([&] {
    auto& otherState = moho::splat_detail::Backoff();
    initialFailedBytes = otherState.failedBytes;
    initialSkippedCalls = otherState.skippedCalls;
    otherState.Failed(1);
  });
  other.join();
  EXPECT_EQ(initialFailedBytes, 0u);
  EXPECT_EQ(initialSkippedCalls, 0u);
  EXPECT_EQ(state.failedBytes, 56000u);
  EXPECT_EQ(state.skippedCalls, 32u);
}

namespace
{
  /**
   * A square footprint of side 2 * half round (x, z) that starts to fade at `removeTick`.
   */
  moho::SplatFootprint Square(
    const float x,
    const float z,
    const float half,
    const std::int32_t removeTick,
    const bool counts = true
  )
  {
    return {x - half, z - half, x + half, z + half, removeTick, counts};
  }

  /**
   * The index FindSplatStackKeeper picks for a new splat of side 2 * half round (x, z).
   */
  std::ptrdiff_t Keeper(
    const std::vector<moho::SplatFootprint>& footprints,
    const float x,
    const float z,
    const int limit,
    const float half = 1.0f
  )
  {
    const moho::SplatFootprint added = Square(x, z, half, 500);
    return moho::FindSplatStackKeeper(added, footprints.size(), limit, [&](const std::size_t i) {
      return footprints[i];
    });
  }
} // namespace

TEST(
  SplatStack,
  ScorchesAtOneSpotStopAtTheLimit
)
{
  // Shots striking a unit that stands still: one scorch after another at nearly the same place.
  const std::vector<moho::SplatFootprint> two{Square(10.0f, 10.0f, 1.0f, 100), Square(10.1f, 9.9f, 1.2f, 130)};
  EXPECT_EQ(Keeper(two, 10.0f, 10.0f, 3), -1);
  std::vector<moho::SplatFootprint> three = two;
  three.push_back(Square(9.9f, 10.1f, 0.8f, 110));
  EXPECT_EQ(Keeper(three, 10.0f, 10.0f, 3), 1); // the one lasting longest takes over
  EXPECT_EQ(Keeper(three, 10.0f, 10.0f, 4), -1);
}

TEST(
  SplatStack,
  TreadPiecesAlongTheWayAreKept
)
{
  // Tread pieces 2 long laid every 0.4 along x: only the last one holds the next piece's middle in its inner half.
  std::vector<moho::SplatFootprint> treads;
  for (int i = 0; i < 8; ++i) {
    treads.push_back({i * 0.4f - 1.0f, -0.5f, i * 0.4f + 1.0f, 0.5f, 100 + i, true});
  }
  EXPECT_EQ(Keeper(treads, 8 * 0.4f, 0.0f, 3, 0.7f), -1);
}

TEST(
  SplatStack,
  ASlowTurnedTrailStaysWhole
)
{
  // A tank crawling along a diagonal: tread pieces 2 long and 1 wide every 0.2, each box widened by the turn. Some
  // pieces are dropped, but the kept ones still overlap end to end and the trail's head lags by under half a piece.
  const float halfBox = (1.0f + 0.5f) * 0.7071f;
  std::vector<moho::SplatFootprint> kept;
  std::vector<float> keptAlong;
  int dropped = 0;
  for (int i = 0; i < 60; ++i) {
    const float along = i * 0.2f;
    const float x = along * 0.7071f;
    const moho::SplatFootprint piece{x - halfBox, x - halfBox, x + halfBox, x + halfBox, 100 + i, true};
    const std::ptrdiff_t keeper = moho::FindSplatStackKeeper(piece, kept.size(), 3, [&](const std::size_t k) {
      return kept[k];
    });
    if (keeper >= 0) {
      ++dropped;
      continue;
    }
    kept.push_back(piece);
    keptAlong.push_back(along);
  }
  EXPECT_GT(dropped, 0);
  for (std::size_t k = 1; k < keptAlong.size(); ++k) {
    EXPECT_LT(keptAlong[k] - keptAlong[k - 1], 1.0f);
  }
  EXPECT_LT(59 * 0.2f - keptAlong.back(), 1.0f);
}

TEST(
  SplatStack,
  NumberedScorchesAreOneMarkAndTreadsAnother
)
{
  // FAF picks each impact scorch from ten numbered textures; they stack as one kind of mark.
  EXPECT_TRUE(moho::SameSplatMark("/env/splats/scorch_001_albedo.dds", "/env/splats/scorch_010_albedo.dds"));
  EXPECT_TRUE(moho::SameSplatMark("/env/splats/Scorch_003_Albedo.dds", "/env/splats/scorch_007_albedo.dds"));
  EXPECT_FALSE(moho::SameSplatMark("/env/splats/scorch_001_albedo.dds", "/env/splats/tank_treads_albedo.dds"));
  EXPECT_FALSE(moho::SameSplatMark("/env/splats/scorch_001_albedo.dds", "/env/splats/scorch_001_normals.dds"));
  EXPECT_FALSE(moho::SameSplatMark("/env/splats/scorch_001_albedo.dds", ""));
  EXPECT_TRUE(moho::SameSplatMark("", ""));
}

TEST(
  SplatStack,
  PermanentAndFadedSplatsDoNotCount
)
{
  const std::vector<moho::SplatFootprint> mixed{
    Square(5.0f, 5.0f, 1.0f, 0, false),
    Square(5.0f, 5.0f, 1.0f, 150),
    Square(5.0f, 5.0f, 1.0f, 900, false),
    Square(5.0f, 5.0f, 1.0f, 200)
  };
  EXPECT_EQ(Keeper(mixed, 5.0f, 5.0f, 2), 3);
  EXPECT_EQ(Keeper(mixed, 5.0f, 5.0f, 3), -1);
}

TEST(
  SplatStack,
  ZeroLimitKeepsEverySplat
)
{
  const std::vector<moho::SplatFootprint> many(10, Square(0.0f, 0.0f, 1.0f, 100));
  EXPECT_EQ(Keeper(many, 0.0f, 0.0f, 0), -1);
  EXPECT_EQ(Keeper(many, 0.0f, 0.0f, -1), -1);
  // A point outside every inner half is never stacked.
  EXPECT_EQ(Keeper(many, 0.6f, 0.0f, 1), -1);
}

TEST(
  SplatStack,
  ALargeScorchIsNotDroppedForSmallMarks
)
{
  // Three small marks under the middle of a scorch four times as wide: they do not count against it.
  const std::vector<moho::SplatFootprint> small{
    Square(0.0f, 0.0f, 0.5f, 100), Square(0.1f, 0.0f, 0.5f, 110), Square(0.0f, 0.1f, 0.5f, 120)
  };
  EXPECT_EQ(Keeper(small, 0.0f, 0.0f, 3, 2.0f), -1);
  // The same three under a scorch of their own size do.
  EXPECT_EQ(Keeper(small, 0.0f, 0.0f, 3, 0.5f), 2);
}

namespace
{
  /**
   * A splat's corners take their heights from the map, so the manager needs a terrain to add one.
   */
  std::unique_ptr<moho::IWldTerrainRes> SplatTerrain()
  {
    std::unique_ptr<moho::IWldTerrainRes> terrain(moho::WLD_CreateHeadlessTerrainRes());
    terrain->mMap = new moho::STIMap(64u, 64u);
    return terrain;
  }

  /**
   * Adds one splat without a texture, with the removal id `object` and the end tick `endTick` (0: none).
   */
  void AddSplat(
    moho::CDecalManager& manager,
    const std::uint32_t object,
    const std::uint32_t endTick
  )
  {
    moho::SDecalInfo info;
    info.mPos = moho::math::Vector3f(32.0f, 0.0f, 32.0f);
    info.mSize = moho::math::Vector3f(2.0f, 1.0f, 2.0f);
    info.mIsSplat = 1u;
    info.mStartTick = endTick;
    info.mObj = object;
    fa::vector<moho::SDecalInfo> added;
    added.push_back(info);
    manager.AddDecals(added);
  }

  void Remove(
    moho::CDecalManager& manager,
    const std::uint32_t object
  )
  {
    fa::vector<std::uint32_t> removed;
    removed.push_back(object);
    manager.RemoveDecals(removed);
  }

  void RunTicks(
    moho::CDecalManager& manager,
    const std::int32_t first,
    const std::int32_t last
  )
  {
    for (std::int32_t tick = first; tick <= last; ++tick) {
      manager.ProcessRemovals(tick);
    }
  }
} // namespace

TEST(
  SplatRemoval,
  ARemovalEndsASplatWithoutAnEndTick
)
{
  const auto terrain = SplatTerrain();
  moho::CDecalManager manager(terrain.get());
  AddSplat(manager, 7u, 0u);
  AddSplat(manager, 8u, 0u);
  RunTicks(manager, 1, 200);
  ASSERT_EQ(manager.GetSplatCount(), 2);

  Remove(manager, 7u);
  manager.ProcessRemovals(201);
  ASSERT_EQ(manager.GetSplatCount(), 2); // it fades before it goes
  EXPECT_LT(manager.GetSplat(0)->mCurrentAlpha, 1.0f);
  RunTicks(manager, 202, 300);
  ASSERT_EQ(manager.GetSplatCount(), 1);
  EXPECT_EQ(manager.GetSplat(0)->mDecalHandle, 8);
  EXPECT_EQ(manager.GetSplat(0)->mCurrentAlpha, 1.0f);

  Remove(manager, 8u);
  RunTicks(manager, 301, 400);
  EXPECT_EQ(manager.GetSplatCount(), 0);
}

TEST(
  SplatRemoval,
  ARemovalDoesNotEndASplatBeforeItsOwnEndTick
)
{
  const auto terrain = SplatTerrain();
  moho::CDecalManager manager(terrain.get());
  AddSplat(manager, 7u, 100u);

  Remove(manager, 7u);
  RunTicks(manager, 1, 100);
  ASSERT_EQ(manager.GetSplatCount(), 1);
  EXPECT_EQ(manager.GetSplat(0)->mRemoveTick, 100);
  EXPECT_EQ(manager.GetSplat(0)->mCurrentAlpha, 1.0f);
  RunTicks(manager, 101, 200);
  EXPECT_EQ(manager.GetSplatCount(), 0);
}

TEST(
  SplatRemoval,
  AnUnknownIdChangesNothing
)
{
  const auto terrain = SplatTerrain();
  moho::CDecalManager manager(terrain.get());
  AddSplat(manager, 7u, 0u);

  Remove(manager, 9u);
  RunTicks(manager, 1, 200);
  ASSERT_EQ(manager.GetSplatCount(), 1);
  EXPECT_EQ(manager.GetSplat(0)->mRemoveTick, 0);
  EXPECT_EQ(manager.GetSplat(0)->mCurrentAlpha, 1.0f);
}

TEST(
  SplatRemoval,
  MarksThatGoLeaveTheOthersInTheirOrder
)
{
  const auto terrain = SplatTerrain();
  moho::CDecalManager manager(terrain.get());
  // Every third stays, the others end at two different times.
  for (std::uint32_t object = 1; object <= 300; ++object) {
    AddSplat(manager, object, object % 3 == 0 ? 0u : 100u * (object % 3));
  }
  RunTicks(manager, 1, 150);
  ASSERT_EQ(manager.GetSplatCount(), 200);
  RunTicks(manager, 151, 250);
  ASSERT_EQ(manager.GetSplatCount(), 100);
  for (std::int32_t at = 0; at < 100; ++at) {
    EXPECT_EQ(manager.GetSplat(at)->mDecalHandle, 3 * (at + 1));
  }
}

namespace
{
  /**
   * Sets the limit for piled-up marks for one test.
   */
  struct StackLimit
  {
    explicit StackLimit(
      const int limit
    )
    {
      moho::ren_SplatStack = limit;
    }
    ~StackLimit()
    {
      moho::ren_SplatStack = 0;
    }
  };

  /**
   * What CDecalManager has to hold, by a look at every mark for each new one.
   */
  struct MarksByHand
  {
    struct Mark
    {
      std::int32_t object;
      moho::SplatFootprint box;
      std::int32_t army;
      float alpha;
    };
    std::vector<Mark> marks;

    void Add(
      const Mark& mark,
      const int limit
    )
    {
      const std::ptrdiff_t keeper = mark.box.removeTick <= 0
        ? -1
        : moho::FindSplatStackKeeper(mark.box, marks.size(), limit, [&](const std::size_t at) {
        moho::SplatFootprint box = marks[at].box;
        box.counts = box.removeTick > 0 && marks[at].alpha >= 0.5f && marks[at].army == mark.army;
        return box;
      });
      if (keeper < 0) {
        marks.push_back(mark);
        return;
      }
      Mark& longest = marks[static_cast<std::size_t>(keeper)];
      longest.box.removeTick = std::max(longest.box.removeTick, mark.box.removeTick);
      longest.alpha = 1.0f;
    }

    void Tick(
      const std::int32_t tick
    )
    {
      std::erase_if(marks, [tick](Mark& mark) {
        if (mark.box.removeTick > 0 && tick > mark.box.removeTick) {
          mark.alpha = std::max(0.0f, mark.alpha - 0.03f);
        }
        return mark.alpha == 0.0f;
      });
    }
  };
} // namespace

TEST(
  SplatStack,
  TheManagerKeepsTheMarksThatALookAtEachOneWould
)
{
  const auto terrain = SplatTerrain();
  moho::CDecalManager manager(terrain.get());
  MarksByHand byHand;
  moho::SpatialDB<moho::CWldTerrainDecal> elsewhere; // for the marks that only say how large they are
  std::mt19937 random(7);
  const auto between = [&random](const float least, const float most) {
    return std::uniform_real_distribution<float>(least, most)(random);
  };
  std::int32_t object = 0;
  int dropped = 0;
  constexpr int kMarks = 12; // a round
  for (int round = 1; round <= 1200; ++round) {
    // As many ticks a round as marks, so that no two marks end at the same one: of two that last equally long,
    // either may stay.
    const std::int32_t tick = round * kMarks;
    // Off and on again in the middle, as the player may: the marks laid meanwhile count from then on.
    const StackLimit limit(round > 500 && round <= 600 ? 0 : 3);
    fa::vector<moho::SDecalInfo> added;
    for (int mark = 0; mark < kMarks; ++mark) {
      ++object;
      moho::SDecalInfo info;
      const float size = object % 97 == 0 ? 40.0f : between(0.5f, 6.0f);
      info.mPos = moho::math::Vector3f(between(-2.0f, 30.0f), 0.0f, between(20.0f, 40.0f));
      info.mSize = moho::math::Vector3f(size, 1.0f, size * between(0.5f, 1.0f));
      info.mIsSplat = 1u;
      info.mStartTick = object % 50 == 0 ? 0u : static_cast<std::uint32_t>(tick + 20 * kMarks + mark);
      info.mObj = static_cast<std::uint32_t>(object);
      info.mArmy = static_cast<std::uint32_t>(object % 2);
      added.push_back(info);
    }
    for (const moho::SDecalInfo& info : added) {
      moho::CWldSplat box(&elsewhere, terrain.get());
      box.mScale = info.mSize;
      box.mPosition = info.mPos;
      box.mOrientation = info.mRot;
      box.Update();
      const std::size_t before = byHand.marks.size();
      byHand.Add(
        {.object = static_cast<std::int32_t>(info.mObj),
         .box =
           {box.mBoundsMinX,
            box.mBoundsMinZ,
            box.mBoundsMaxX,
            box.mBoundsMaxZ,
            static_cast<std::int32_t>(info.mStartTick),
            true},
         .army = static_cast<std::int32_t>(info.mArmy),
         .alpha = 1.0f},
        moho::ren_SplatStack
      );
      dropped += byHand.marks.size() == before ? 1 : 0;
    }
    manager.AddDecals(added);
    manager.ProcessRemovals(tick);
    byHand.Tick(tick);

    ASSERT_EQ(manager.GetSplatCount(), static_cast<std::int32_t>(byHand.marks.size())) << "tick " << tick;
    for (std::size_t at = 0; at < byHand.marks.size(); ++at) {
      const moho::CWldSplat* const splat = manager.GetSplat(static_cast<std::int32_t>(at));
      ASSERT_EQ(splat->mDecalHandle, byHand.marks[at].object) << "tick " << tick;
      ASSERT_EQ(splat->mRemoveTick, byHand.marks[at].box.removeTick) << "tick " << tick;
    }
  }
  EXPECT_GT(dropped, 500) << "the scene has to pile marks up";

  // A sim that replaces the last one takes all of them, and the next marks begin anew.
  const StackLimit limit(3);
  manager.RemoveAllDecals();
  for (std::uint32_t mark = 1; mark <= 5; ++mark) {
    AddSplat(manager, mark, 5000u + mark);
  }
  EXPECT_EQ(manager.GetSplatCount(), 3);
}
