// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: intel grid writes held back on worker threads (`sim_ParallelIntel`) and made
// later, grouped by grid, leave the same cells, bits and change flags as the same writes made at once.
#include "moho/sim/CIntelGrid.h"
#include "moho/sim/STIMap.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <thread>
#include <vector>

namespace
{
  using moho::CIntelGrid;
  using moho::STIMap;
  using Write = CIntelGrid::SDeferredWrite;

  constexpr std::uint32_t kMapSize = 257u;
  constexpr std::uint32_t kGridSize = 2u;
  constexpr std::size_t kGridCount = 3u;

  struct SOp
  {
    std::size_t mGrid;
    std::uint8_t mKind; // 0 subtract, 1 add, 2 move
    moho::math::Vector3f mFrom;
    moho::math::Vector3f mTo;
    std::uint32_t mRadius;
  };

  /**
   * Adds, subtracts and moves over several grids, some circles past the map's edges.
   */
  std::vector<SOp> MakeOps(
    const std::uint32_t seed,
    const std::size_t count
  )
  {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> pos(-20.0f, static_cast<float>(kMapSize) + 20.0f);
    std::uniform_int_distribution<std::uint32_t> radius(0u, 48u);
    std::uniform_int_distribution<std::size_t> grid(0u, kGridCount - 1u);
    std::uniform_int_distribution<int> kind(0, 2);
    std::vector<SOp> ops;
    ops.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
      SOp op{};
      op.mGrid = grid(rng);
      op.mKind = static_cast<std::uint8_t>(kind(rng));
      op.mFrom = moho::math::Vector3f{pos(rng), 10.0f, pos(rng)};
      op.mTo = moho::math::Vector3f{pos(rng), 10.0f, pos(rng)};
      op.mRadius = radius(rng);
      ops.push_back(op);
    }
    return ops;
  }

  void ApplyOp(
    const SOp& op,
    std::vector<std::unique_ptr<CIntelGrid>>& grids
  )
  {
    CIntelGrid& grid = *grids[op.mGrid];
    switch (op.mKind) {
    case 0u:
      grid.SubtractCircle(op.mFrom, op.mRadius);
      break;
    case 1u:
      grid.AddCircle(op.mFrom, op.mRadius);
      break;
    default:
      grid.MoveCircle(op.mFrom, op.mTo, op.mRadius);
      break;
    }
  }

  std::vector<std::unique_ptr<CIntelGrid>> MakeGrids(
    const STIMap& map
  )
  {
    std::vector<std::unique_ptr<CIntelGrid>> grids;
    for (std::size_t index = 0; index < kGridCount; ++index) {
      grids.push_back(std::make_unique<CIntelGrid>(&map, kGridSize));
      CIntelGrid& grid = *grids.back();
      // The change flags start set; clear them so the test sees which ones the writes set.
      std::memset(grid.ChangedChunks(), 0, grid.ChangeChunkCount());
    }
    return grids;
  }

  void ExpectSame(
    const CIntelGrid& direct,
    const CIntelGrid& deferred
  )
  {
    ASSERT_EQ(direct.mWidth, deferred.mWidth);
    ASSERT_EQ(direct.mHeight, deferred.mHeight);
    const std::size_t cells = static_cast<std::size_t>(direct.mWidth) * direct.mHeight + direct.ChangeChunkCount();
    EXPECT_EQ(0, std::memcmp(direct.mGrid.get(), deferred.mGrid.get(), cells));
#if SCFA_ARCH_64BIT
    const std::size_t words = static_cast<std::size_t>(direct.mBitWords) * direct.mHeight;
    EXPECT_EQ(0, std::memcmp(direct.mBits.get(), deferred.mBits.get(), words * sizeof(std::uint64_t)));
#endif
  }

  /**
   * The merge in the coordinate pass: every list in order, a stable sort by grid, then each grid's group.
   */
  void ApplyGrouped(
    const std::vector<std::vector<Write>>& lists,
    const bool groupsBackwards
  )
  {
    std::vector<Write> writes;
    for (const std::vector<Write>& list : lists) {
      writes.insert(writes.end(), list.begin(), list.end());
    }
    std::stable_sort(writes.begin(), writes.end(), [](const Write& a, const Write& b) {
      return std::less<const CIntelGrid*>{}(a.mGrid, b.mGrid);
    });
    std::vector<std::size_t> starts;
    for (std::size_t index = 0; index < writes.size(); ++index) {
      if (index == 0u || writes[index].mGrid != writes[index - 1u].mGrid) {
        starts.push_back(index);
      }
    }
    starts.push_back(writes.size());
    const std::size_t groups = starts.size() - 1u;
    for (std::size_t step = 0; step < groups; ++step) {
      const std::size_t group = groupsBackwards ? groups - 1u - step : step;
      for (std::size_t index = starts[group]; index < starts[group + 1u]; ++index) {
        CIntelGrid::ApplyDeferred(writes[index]);
      }
    }
  }

  TEST(
    IntelGridDeferred,
    HeldWritesOnOneThreadMatchDirectWrites
  )
  {
    const STIMap map(kMapSize, kMapSize);
    const std::vector<SOp> ops = MakeOps(1234u, 4000u);
    std::vector<std::unique_ptr<CIntelGrid>> direct = MakeGrids(map);
    std::vector<std::unique_ptr<CIntelGrid>> deferred = MakeGrids(map);
    for (const SOp& op : ops) {
      ApplyOp(op, direct);
    }

    std::vector<std::vector<Write>> lists(1u);
    CIntelGrid::DeferWrites(&lists[0]);
    for (const SOp& op : ops) {
      ApplyOp(op, deferred);
    }
    CIntelGrid::DeferWrites(nullptr);
    ASSERT_EQ(lists[0].size(), ops.size());

    // Nothing reached the cells while the writes were held.
    for (const std::unique_ptr<CIntelGrid>& grid : deferred) {
      const std::size_t cells = static_cast<std::size_t>(grid->mWidth) * grid->mHeight;
      EXPECT_TRUE(std::all_of(grid->mGrid.get(), grid->mGrid.get() + cells, [](std::int8_t v) {
        return v == 0;
      }));
    }

    ApplyGrouped(lists, true);
    for (std::size_t index = 0; index < kGridCount; ++index) {
      ExpectSame(*direct[index], *deferred[index]);
    }
  }

  TEST(
    IntelGridDeferred,
    HeldWritesFromWorkerThreadsMatchDirectWrites
  )
  {
    constexpr std::size_t kThreads = 4u;
    const STIMap map(kMapSize, kMapSize);
    const std::vector<SOp> ops = MakeOps(99u, 6000u);
    std::vector<std::unique_ptr<CIntelGrid>> direct = MakeGrids(map);
    std::vector<std::unique_ptr<CIntelGrid>> deferred = MakeGrids(map);
    for (const SOp& op : ops) {
      ApplyOp(op, direct);
    }

    // Each thread holds its own chunk's writes; this thread's writes are not held meanwhile.
    std::vector<std::vector<Write>> lists(kThreads);
    std::vector<std::thread> threads;
    const std::size_t chunk = (ops.size() + kThreads - 1u) / kThreads;
    for (std::size_t thread = 0; thread < kThreads; ++thread) {
      threads.emplace_back([&, thread] {
        CIntelGrid::DeferWrites(&lists[thread]);
        const std::size_t end = std::min(ops.size(), (thread + 1u) * chunk);
        for (std::size_t index = thread * chunk; index < end; ++index) {
          ApplyOp(ops[index], deferred);
        }
        CIntelGrid::DeferWrites(nullptr);
      });
    }
    for (std::thread& thread : threads) {
      thread.join();
    }
    std::size_t held = 0;
    for (const std::vector<Write>& list : lists) {
      held += list.size();
    }
    ASSERT_EQ(held, ops.size());

    // The groups touch different grids, so they can be made on different threads at once.
    std::vector<std::vector<Write>> perGrid(kGridCount);
    for (const std::vector<Write>& list : lists) {
      for (const Write& write : list) {
        for (std::size_t index = 0; index < kGridCount; ++index) {
          if (write.mGrid == deferred[index].get()) {
            perGrid[index].push_back(write);
          }
        }
      }
    }
    std::vector<std::thread> appliers;
    for (std::size_t index = 0; index < kGridCount; ++index) {
      appliers.emplace_back([&perGrid, index] {
        for (const Write& write : perGrid[index]) {
          CIntelGrid::ApplyDeferred(write);
        }
      });
    }
    for (std::thread& applier : appliers) {
      applier.join();
    }
    for (std::size_t index = 0; index < kGridCount; ++index) {
      ExpectSame(*direct[index], *deferred[index]);
    }
  }

  TEST(
    IntelGridDeferred,
    ReleasedThreadWritesAtOnce
  )
  {
    const STIMap map(kMapSize, kMapSize);
    std::vector<std::unique_ptr<CIntelGrid>> grids = MakeGrids(map);
    std::vector<Write> held;
    CIntelGrid::DeferWrites(&held);
    CIntelGrid::DeferWrites(nullptr);
    grids[0]->AddCircle(moho::math::Vector3f{100.0f, 0.0f, 100.0f}, 10u);
    EXPECT_TRUE(held.empty());
    EXPECT_TRUE(grids[0]->IsVisible(moho::math::Vector3f{100.0f, 0.0f, 100.0f}));
  }

#if SCFA_ARCH_64BIT
  /**
   * sim_IntelGridBits: a rectangle's test reads the bits and gives the answer of the cells, also where subtracted
   * circles left a cell below zero, which is no visibility although its bit is set.
   */
  TEST(
    IntelGridRect,
    TheBitsAnswerAsTheCells
  )
  {
    const STIMap map(kMapSize, kMapSize);
    std::vector<std::unique_ptr<CIntelGrid>> grids = MakeGrids(map);
    for (const SOp& op : MakeOps(77u, 25u)) {
      ApplyOp(op, grids);
    }
    std::mt19937 rng(5u);
    std::uniform_int_distribution<int> corner(-30, static_cast<int>(kMapSize) + 30);
    std::uniform_int_distribution<int> narrow(0, 9);
    std::uniform_int_distribution<int> broad(0, 290);
    int visible = 0;
    int belowZero = 0;
    for (const std::unique_ptr<CIntelGrid>& grid : grids) {
      for (int query = 0; query < 20000; ++query) {
        const bool wide = query % 8 == 0;
        const int x0 = corner(rng);
        const int z0 = corner(rng);
        const scfa::Rect2<int> rect{x0, z0, x0 + (wide ? broad(rng) : narrow(rng)), z0 + narrow(rng)};
        moho::sim_IntelGridBits = false;
        const bool cells = grid->IsVisible(rect);
        moho::sim_IntelGridBits = true;
        ASSERT_EQ(grid->IsVisible(rect), cells) << rect.x0 << ' ' << rect.z0 << ' ' << rect.x1 << ' ' << rect.z1;
        visible += cells ? 1 : 0;
      }
      const std::size_t count = static_cast<std::size_t>(grid->mWidth) * grid->mHeight;
      belowZero += static_cast<int>(std::count_if(grid->mGrid.get(), grid->mGrid.get() + count, [](std::int8_t v) {
        return v < 0;
      }));
    }
    // Enough of both answers. The limits are wide because each standard library draws other rectangles from one seed.
    EXPECT_GT(visible, 2000);
    EXPECT_LT(visible, 58000);
    EXPECT_GT(belowZero, 100);
  }
#endif
} // namespace
