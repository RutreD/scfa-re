// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A queue's pass run ahead of its turn (sim_PathAheadAcrossTicks, sim_PathAheadDirtyClusters): the search in flight
// goes on in the queue's own state and can be put back, and clusters to rebuild are built beside the map.
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

#include "scfa/core/algorithms/AStarSearch.h"
#include "scfa/core/algorithms/Cluster.h"

namespace
{
  using scfa::HaStar::Cluster;
  using scfa::HaStar::ClusterMap;

  constexpr int kMapCells = 256;
  constexpr unsigned int kLevels = 3u;

  /**
   * Random open and closed cells that a test can change.
   */
  class ChangingSource final : public scfa::HaStar::IOccupationSource
  {
  public:
    ChangingSource(
      const std::uint32_t seed,
      const unsigned closedPercent
    )
      : mOpen((kMapCells + 16) * (kMapCells + 16))
    {
      std::mt19937 random(seed);
      for (std::size_t i = 0; i < mOpen.size(); ++i) {
        mOpen[i] = random() % 100u >= closedPercent;
      }
    }

    void GetOccupationData(
      const int worldX,
      const int worldY,
      scfa::HaStar::OccupationData& outData
    ) override
    {
      for (int row = 0; row < 9; ++row) {
        unsigned bits = 0;
        for (int x = 0; x < 9; ++x) {
          if (mOpen[static_cast<std::size_t>((worldY + row) * (kMapCells + 16) + worldX + x)]) {
            bits |= 1u << x;
          }
        }
        outData.mRows[row] = static_cast<std::uint16_t>(bits);
      }
    }

    void Flip(
      const scfa::Rect2i& rect
    )
    {
      for (int z = rect.z0; z < rect.z1; ++z) {
        for (int x = rect.x0; x < rect.x1; ++x) {
          mOpen[static_cast<std::size_t>(z * (kMapCells + 16) + x)].flip();
        }
      }
    }

  private:
    std::vector<bool> mOpen;
  };

  struct Cell
  {
    std::int16_t x = 0;
    std::int16_t z = 0;
  };
  [[nodiscard]] std::size_t hash_value(
    const Cell& cell
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(cell);
  }
  struct CellLess
  {
    [[nodiscard]] static bool operator()(
      const Cell& a,
      const Cell& b
    ) noexcept
    {
      return std::bit_cast<std::uint32_t>(a) < std::bit_cast<std::uint32_t>(b);
    }
  };

  /**
   * A* over the cluster graph of one level, on a budget that expansions and cluster rebuilds share, as a path queue's.
   */
  class BudgetSearch : public scfa::AStarSearch<Cell, BudgetSearch, fa::hash_compare<Cell, CellLess>, true>
  {
  public:
    enum class Step
    {
      Continue,
      Budget,
      Goal,
      Cluster, // it stands before an expansion that met a cluster it could not have
    };

    BudgetSearch(
      ClusterMap& map,
      const int level,
      const Cell start,
      const Cell goal
    )
      : mMap(map)
      , mLevel(level)
      , mGoal(goal)
    {
      AddStartNode(start, *this);
    }

    [[nodiscard]] float GetHeuristicCost(
      const Cell& cell
    ) const
    {
      const float dx = std::fabs(static_cast<float>(cell.x - mGoal.x));
      const float dz = std::fabs(static_cast<float>(cell.z - mGoal.z));
      return std::max(dx, dz) + std::min(dx, dz) * 0.41421354f;
    }

    void NoteCandidateCell(
      const Cell&,
      float
    )
    {}

    [[nodiscard]] Step ExpandNode(
      const Cell& cell,
      neighbour_list& out
    )
    {
      if (mBudget <= 0) {
        return Step::Budget;
      }
      if (cell.x == mGoal.x && cell.z == mGoal.z) {
        return Step::Goal;
      }
      scfa::HaStar::SPrivateClusters* const own = scfa::HaStar::tPrivateClusters;
      if (own != nullptr) {
        mBefore = {mBudget, own->mCount, own->mAsked.size()};
      }
      --mBudget;
      ++mExpansions;
      const int shift = scfa::HaStar::sClusterSizeLog2[mLevel];
      const scfa::Rect2i clusters = mMap.ClusterIndexRect(cell.x, cell.z, static_cast<std::uint8_t>(mLevel));
      for (int cx = clusters.x0; cx < clusters.x1; ++cx) {
        for (int cz = clusters.z0; cz < clusters.z1; ++cz) {
          if (!mMap.WorkOnCluster(cx, cz, mLevel, mBudget)) {
            --mExpansions;
            return own != nullptr ? Step::Cluster : Step::Budget;
          }
          const scfa::HaStar::SPrivateCluster* const built = own != nullptr ? own->Find(mLevel, cx, cz) : nullptr;
          const scfa::HaStar::Subcluster& level = mMap.mLevels[mLevel];
          const Cluster::Data* const data =
            built != nullptr ? built->Data() : level.mArray[cx + cz * level.mWidth].mData;
          for (std::uint32_t from = 0; data != nullptr && from < data->mNodeCount; ++from) {
            if ((cx << shift) + data->mNodes[from].x != cell.x || (cz << shift) + data->mNodes[from].z != cell.z) {
              continue;
            }
            for (std::uint32_t to = 0; to < data->mNodeCount; ++to) {
              const int bucket = to != from ? data->Edges()[Cluster::EdgeIndex(from, to)].cost : -1;
              if (bucket >= 0) {
                const Cell next{
                  static_cast<std::int16_t>((cx << shift) + data->mNodes[to].x),
                  static_cast<std::int16_t>((cz << shift) + data->mNodes[to].z)
                };
                out.emplace_back(
                  next, Cluster::DequantizeEdgeCost(bucket, Cluster::NodeOctileDistance(*data, from, to))
                );
              }
            }
            break;
          }
        }
      }
      return Step::Continue;
    }

    Step Run(
      const int budget
    )
    {
      mBudget = budget;
      return WorkOnce(*this);
    }

    /**
     * As a sim worker runs it: the map is only read, and clusters to rebuild go to `own`.
     */
    Step RunAhead(
      const int budget,
      scfa::HaStar::SPrivateClusters& own,
      std::vector<std::uint32_t>& reads
    )
    {
      own.Begin(mMap, reads);
      scfa::HaStar::tPrivateClusters = &own;
      scfa::HaStar::tClusterAhead = true;
      const Step step = Run(budget);
      scfa::HaStar::tClusterAhead = false;
      scfa::HaStar::tClusterAheadStopped = false;
      scfa::HaStar::tPrivateClusters = nullptr;
      if (step == Step::Cluster) {
        mBudget = mBefore.mBudget;
        own.mCount = mBefore.mBuilt;
        own.mAsked.resize(mBefore.mAsked);
      }
      return step;
    }

    int mBudget = 0;
    int mExpansions = 0;

  private:
    struct SBefore
    {
      int mBudget = 0;
      std::size_t mBuilt = 0;
      std::size_t mAsked = 0;
    };

    ClusterMap& mMap;
    int mLevel;
    Cell mGoal;
    SBefore mBefore;
  };

  Cell PickNode(
    ClusterMap& map,
    const int level,
    std::mt19937& random
  )
  {
    const scfa::HaStar::Subcluster& clusters = map.mLevels[level];
    for (int tries = 0; tries < 10000; ++tries) {
      const int cx = static_cast<int>(random() % static_cast<unsigned>(clusters.mWidth));
      const int cz = static_cast<int>(random() % static_cast<unsigned>(clusters.mHeight));
      int budget = std::numeric_limits<int>::max() / 2;
      (void)map.WorkOnCluster(cx, cz, level, budget);
      const Cluster::Data* const data = clusters.mArray[cx + cz * clusters.mWidth].mData;
      if (data == nullptr || data->mNodeCount == 0) {
        continue;
      }
      const Cluster::Node node = data->mNodes[random() % data->mNodeCount];
      const int size = scfa::HaStar::sClusterSize[level];
      return {static_cast<std::int16_t>(cx * size + node.x), static_cast<std::int16_t>(cz * size + node.z)};
    }
    ADD_FAILURE() << "no cluster has a node";
    return {};
  }

  /**
   * Every cluster of a map: whether it is clean, then its nodes and edges when it is.
   */
  [[nodiscard]] std::vector<std::uint8_t> MapState(
    const ClusterMap& map
  )
  {
    std::vector<std::uint8_t> out;
    for (int level = 1; level <= static_cast<int>(kLevels); ++level) {
      const scfa::HaStar::Subcluster& clusters = map.mLevels[level];
      for (int cz = 0; cz < clusters.mHeight; ++cz) {
        for (int cx = 0; cx < clusters.mWidth; ++cx) {
          const bool clean = scfa::HaStar::ClusterIsClean(map, level, cx, cz);
          out.push_back(clean ? 1 : 0);
          const Cluster::Data* const data = clusters.mArray[cx + cz * clusters.mWidth].mData;
          if (!clean || data == nullptr) {
            continue;
          }
          out.push_back(data->mNodeCount);
          const auto* const bytes = reinterpret_cast<const std::uint8_t*>(data->mNodes);
          const std::size_t size = data->mNodeCount * sizeof(Cluster::Node) +
            Cluster::TriangularSize(data->mNodeCount) * sizeof(Cluster::Edge);
          out.insert(out.end(), bytes, bytes + size);
        }
      }
    }
    return out;
  }

  /**
   * Two maps of the same ground: one for the search on its turn, one for the search run ahead.
   */
  struct TwoMaps
  {
    TwoMaps(
      const std::uint32_t seed,
      const unsigned closedPercent
    )
      : mSource(seed, closedPercent)
      , mSerial(&mSource, kMapCells, kMapCells, NewCache(mSerialCache), kLevels, {0, 0, kMapCells, kMapCells})
      , mAhead(&mSource, kMapCells, kMapCells, NewCache(mAheadCache), kLevels, {0, 0, kMapCells, kMapCells})
    {}

    /**
     * Changes the ground at some places; both maps have to rebuild there.
     */
    void Change(
      std::mt19937& random,
      const int places
    )
    {
      for (int i = 0; i < places; ++i) {
        const int x = static_cast<int>(random() % (kMapCells - 8));
        const int z = static_cast<int>(random() % (kMapCells - 8));
        const scfa::Rect2i rect{x, z, x + 5, z + 5};
        mSource.Flip(rect);
        mSerial.DirtyRect(rect);
        mAhead.DirtyRect(rect);
      }
    }

    ChangingSource mSource;
    scfa::HaStar::ClusterCache mSerialCache{};
    scfa::HaStar::ClusterCache mAheadCache{};
    ClusterMap mSerial;
    ClusterMap mAhead;

  private:
    static const scfa::HaStar::ClusterCache& NewCache(
      scfa::HaStar::ClusterCache& cache
    )
    {
      scfa::HaStar::InitializeClusterCache(cache);
      return cache;
    }
  };
} // namespace

#if SCFA_ARCH_64BIT // sim_PathAheadDirtyClusters: the undo list
/**
 * A search that ran ahead and is not taken stands where it stood: every node, parent, cost, open list slot and handle,
 * also when the pass built clusters for itself on the way, and the map was not touched. It then ends as one that never
 * ran ahead.
 */
TEST(
  PathPassAhead,
  ASearchThatIsNotTakenStandsWhereItStood
)
{
  if (!scfa::AStarFlatNodeTableEnabled()) {
    GTEST_SKIP() << "a pass runs ahead only with the flat node table";
  }
  std::size_t builtAhead = 0;
  std::size_t changedNodes = 0;
  for (std::uint32_t seed = 1; seed <= 8; ++seed) {
    TwoMaps maps(seed, 5u + seed % 4u * 10u);
    std::mt19937 random(seed * 977u);
    for (int level = 1; level <= static_cast<int>(kLevels); ++level) {
      SCOPED_TRACE(testing::Message() << "seed " << seed << " level " << level);
      std::mt19937 again = random;
      const Cell start = PickNode(maps.mSerial, level, random);
      const Cell goal = PickNode(maps.mSerial, level, random);
      (void)PickNode(maps.mAhead, level, again); // the same clusters rebuilt in both
      (void)PickNode(maps.mAhead, level, again);
      BudgetSearch serial(maps.mSerial, level, start, goal);
      BudgetSearch queue(maps.mAhead, level, start, goal);
      scfa::HaStar::SPrivateClusters own;
      for (int pass = 0; pass < 12; ++pass) {
        // The queue's search runs ahead, with ground to rebuild in its way, and is put back.
        const std::vector<std::uint8_t> mapBefore = MapState(maps.mAhead);
        const int budgetBefore = queue.mBudget;
        const int expansionsBefore = queue.mExpansions;
        std::vector<std::uint32_t> reads;
        BudgetSearch::SUndo undo;
        queue.NoteUndo(undo);
        (void)queue.RunAhead(20 + static_cast<int>(random() % 400u), own, reads);
        queue.EndUndo();
        builtAhead += own.mCount;
        changedNodes += undo.mChanged.size();
        own.mMap = nullptr; // the next pass starts with none
        queue.Undo(undo);
        queue.mBudget = budgetBefore;
        queue.mExpansions = expansionsBefore;
        ASSERT_TRUE(queue.SameSearchAs(serial)) << "pass " << pass;
        ASSERT_EQ(MapState(maps.mAhead), mapBefore) << "pass " << pass;

        // Its turn: both run the same budget, each on its own map.
        const int budget = 15 + static_cast<int>(random() % 40u);
        const BudgetSearch::Step serialStep = serial.Run(budget);
        ASSERT_EQ(queue.Run(budget), serialStep);
        ASSERT_EQ(queue.mBudget, serial.mBudget);
        ASSERT_TRUE(queue.SameSearchAs(serial)) << "after the turn of pass " << pass;
        if (serialStep != BudgetSearch::Step::Budget) {
          break;
        }
        maps.Change(random, 2);
      }
    }
  }
  EXPECT_GT(builtAhead, 500u); // or it tested nothing
  EXPECT_GT(changedNodes, 500u);
}
#endif

/**
 * A pass run ahead over ground to rebuild ends where the search on its turn ends, and the map then rebuilds the same
 * clusters for the same charge from what the pass computed.
 */
TEST(
  PathPassAhead,
  ClustersBuiltAheadAreTheOnesTheMapBuilds
)
{
  if (!scfa::AStarFlatNodeTableEnabled()) {
    GTEST_SKIP() << "a pass runs ahead only with the flat node table";
  }
  std::size_t installed = 0;
  for (std::uint32_t seed = 1; seed <= 4; ++seed) {
    TwoMaps maps(seed, 5u + seed % 4u * 10u);
    std::mt19937 random(seed * 131u);
    for (int level = 1; level <= static_cast<int>(kLevels); ++level) {
      for (int query = 0; query < 4; ++query) {
        SCOPED_TRACE(testing::Message() << "seed " << seed << " level " << level << " query " << query);
        std::mt19937 again = random;
        const Cell start = PickNode(maps.mSerial, level, random);
        const Cell goal = PickNode(maps.mSerial, level, random);
        (void)PickNode(maps.mAhead, level, again); // the same clusters rebuilt in both
        (void)PickNode(maps.mAhead, level, again);
        maps.Change(random, 6);
        ASSERT_EQ(MapState(maps.mAhead), MapState(maps.mSerial));

        BudgetSearch serial(maps.mSerial, level, start, goal);
        BudgetSearch ahead(maps.mAhead, level, start, goal);
        scfa::HaStar::SPrivateClusters own;
        std::vector<std::uint32_t> reads;
        const int budget = 40 + static_cast<int>(random() % 2000u);
        const BudgetSearch::Step step = ahead.RunAhead(budget, own, reads);
        ASSERT_TRUE(own.Holds(0, own.mCount));
        const int charge = own.Install(0, own.mAsked.size(), 0, own.mCount, true);
        EXPECT_EQ(charge, scfa::HaStar::kClusterCharge * static_cast<int>(own.mCount));
        installed += own.mCount;
        if (step == BudgetSearch::Step::Cluster) {
          // The turn goes on from the expansion the pass could not make.
          (void)ahead.Run(ahead.mBudget);
        }
        const BudgetSearch::Step serialStep = serial.Run(budget);
        EXPECT_EQ(step == BudgetSearch::Step::Goal, serialStep == BudgetSearch::Step::Goal);
        EXPECT_EQ(ahead.mBudget, serial.mBudget);
        EXPECT_EQ(ahead.mExpansions, serial.mExpansions);
        ASSERT_TRUE(ahead.SameSearchAs(serial));
        ASSERT_EQ(MapState(maps.mAhead), MapState(maps.mSerial));
      }
    }
  }
  EXPECT_GT(installed, 500u);
}

/**
 * Ground that changes between the pass and its turn is noticed, whether the map rebuilt the cluster since or not.
 */
TEST(
  PathPassAhead,
  ChangedGroundRefusesTheClustersBuiltAhead
)
{
  if (!scfa::AStarFlatNodeTableEnabled()) {
    GTEST_SKIP() << "a pass runs ahead only with the flat node table";
  }
  int refused = 0;
  for (std::uint32_t seed = 1; seed <= 40; ++seed) {
    TwoMaps maps(seed, 5u);
    std::mt19937 random(seed);
    scfa::HaStar::SPrivateClusters own;
    std::vector<std::uint32_t> reads;
    own.Begin(maps.mAhead, reads);
    int budget = 1000;
    ASSERT_TRUE(own.Work(3, 4, 1, budget));
    ASSERT_EQ(budget, 1000 - scfa::HaStar::kClusterCharge);
    ASSERT_TRUE(own.Holds(0, own.mCount));
    int spent = 1000;
    if (seed % 2u == 0u) {
      ASSERT_TRUE(maps.mAhead.WorkOnCluster(3, 4, 1, spent));
      ASSERT_TRUE(own.Holds(0, own.mCount)) << "the map built the same";
    }
    const scfa::Rect2i rect{26, 34, 29, 37}; // in the cluster at (24, 32)
    maps.mSource.Flip(rect);
    maps.mAhead.DirtyRect(rect);
    if (seed % 4u < 2u) {
      ASSERT_TRUE(maps.mAhead.WorkOnCluster(3, 4, 1, spent));
      // Another ground can make the same nodes and edges: then what was built still holds.
      const Cluster::Data& now = *maps.mAhead.mLevels[1].mArray[3 + 4 * maps.mAhead.mLevels[1].mWidth].mData;
      const Cluster::Data& then = *own.mBuilt[0].Data();
      const bool same = now.mNodeCount == then.mNodeCount &&
        std::memcmp(
          now.mNodes,
          then.mNodes,
          now.mNodeCount * sizeof(Cluster::Node) + Cluster::TriangularSize(now.mNodeCount) * sizeof(Cluster::Edge)
        ) == 0;
      EXPECT_EQ(own.Holds(0, own.mCount), same);
      refused += same ? 0 : 1;
    } else {
      EXPECT_FALSE(own.Holds(0, own.mCount));
      ++refused;
    }
  }
  EXPECT_GT(refused, 20);
}
