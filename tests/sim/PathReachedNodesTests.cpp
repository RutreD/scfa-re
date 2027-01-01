// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/path/PathReachedNodes.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <random>
#include <string>
#include <tuple>
#include <vector>

#include "scfa/core/algorithms/AStarSearch.h"

namespace
{
  using scfa::HaStar::Cluster;

  constexpr int kMapCells = 256;
  constexpr unsigned int kLevels = 3u;

  /**
   * Random open and closed cells, the same for the same seed and place.
   */
  class RandomSource final : public scfa::HaStar::IOccupationSource
  {
  public:
    RandomSource(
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
   * One A* search over the cluster graph of one level, offering every edge or only those `PathReachedNodes` leaves.
   */
  class GraphSearch : public scfa::AStarSearch<Cell, GraphSearch, fa::hash_compare<Cell, CellLess>, true>
  {
  public:
    GraphSearch(
      scfa::HaStar::ClusterMap& map,
      const int level,
      const Cell goal,
      const bool skipReached
    )
      : mMap(map)
      , mLevel(level)
      , mGoal(goal)
      , mSkipReached(skipReached)
    {}

    [[nodiscard]] float GetHeuristicCost(
      const Cell& cell
    ) const
    {
      const float dx = std::fabs(static_cast<float>(cell.x - mGoal.x));
      const float dz = std::fabs(static_cast<float>(cell.z - mGoal.z));
      return (std::max(dx, dz) + std::min(dx, dz) * 0.41421354f) * 1.01f;
    }

    void NoteCandidateCell(
      const Cell& cell,
      const float estimate
    )
    {
      if (mClosest > estimate) {
        mClosest = estimate;
        mClosestCell = cell;
      }
    }

    [[nodiscard]] int ExpandNode(
      const Cell& cell,
      neighbour_list& out
    )
    {
      if (mStepsLeft-- == 0) {
        return 1;
      }
      mExpanded.push_back(std::bit_cast<std::uint32_t>(cell));
      if (cell.x == mGoal.x && cell.z == mGoal.z) {
        return 2;
      }
      const float cost = mOpen.top()->mCost;
      const int shift = scfa::HaStar::sClusterSizeLog2[mLevel];
      const scfa::Rect2i clusters = mMap.ClusterIndexRect(cell.x, cell.z, static_cast<std::uint8_t>(mLevel));
      int walked = 0;
      for (int cx = clusters.x0; cx < clusters.x1; ++cx) {
        for (int cz = clusters.z0; cz < clusters.z1; ++cz) {
          if (mCutAfter >= 0 && walked++ == mCutAfter) {
            mCutAfter = -1;
            return 3; // as a cluster rebuild that runs out of budget: this expansion's offers are dropped
          }
          int budget = std::numeric_limits<int>::max() / 2;
          EXPECT_TRUE(mMap.WorkOnCluster(cx, cz, mLevel, budget));
          const scfa::HaStar::Subcluster& level = mMap.mLevels[mLevel];
          const int index = cx + cz * level.mWidth;
          const Cluster::Data* const data = level.mArray[index].mData;
          if (data == nullptr) {
            continue;
          }
          std::uint32_t from = 0;
          while (from < data->mNodeCount &&
                 !((cx << shift) + data->mNodes[from].x == cell.x && (cz << shift) + data->mNodes[from].z == cell.z)) {
            ++from;
          }
          if (from == data->mNodeCount) {
            continue;
          }
          const auto offer = [&](const std::uint32_t to, const float edgeCost) {
            ++mOffers;
            out.emplace_back(CellOf(*data, cx << shift, cz << shift, to), edgeCost);
          };
          const auto wanted = [&](const std::uint32_t to) {
            return CellOf(*data, cx << shift, cz << shift, to).x % 16 != 5; // stands for the traveler's filters
          };
          if (mSkipReached) {
            if (mClearAfter >= 0 && mClearAfter-- == 0) {
              mReached.Clear(); // as a search nested in this one leaves it, in the middle of an expansion
              mClearAfter = 5;
            }
            const auto nodes = mReached.NodesOf(static_cast<std::uint32_t>(index), *data);
            moho::PathReachedNodes::WalkEdges(*data, nodes, from, cost, wanted, offer);
            continue;
          }
          for (std::uint32_t to = 0; to < data->mNodeCount; ++to) {
            if (to == from) {
              continue;
            }
            const int bucket = data->Edges()[Cluster::EdgeIndex(from, to)].cost;
            if (bucket >= 0 && wanted(to)) {
              offer(to, Cluster::DequantizeEdgeCost(bucket, Cluster::NodeOctileDistance(*data, from, to)));
            }
          }
        }
      }
      return 0;
    }

    /**
     * Runs to the end in passes of `stepsPerPass` expansions.
     */
    int Run(
      const Cell start,
      const int stepsPerPass,
      const int cutAfter
    )
    {
      mClosest = std::numeric_limits<float>::max();
      AddStartNode(start, *this);
      mCutAfter = cutAfter;
      int step = 1;
      while (step == 1 || step == 3) {
        mReached.Clear();
        mStepsLeft = stepsPerPass;
        step = WorkOnce(*this);
      }
      return step;
    }

    using NodeRecord = std::tuple<std::uint32_t, int, std::uint32_t, std::uint32_t, std::uint32_t, std::int32_t>;

    /**
     * Every node in the order it was made, then the open list slot by slot.
     */
    [[nodiscard]] std::vector<NodeRecord> State()
    {
      std::vector<NodeRecord> out;
      Nodes().ForEach([&out](const node_type& node) {
        out.emplace_back(
          std::bit_cast<std::uint32_t>(node.mCell),
          static_cast<int>(node.mState),
          node.mParent != nullptr ? std::bit_cast<std::uint32_t>(node.mParent->mCell) : ~0u,
          std::bit_cast<std::uint32_t>(node.mCost),
          std::bit_cast<std::uint32_t>(node.mEstimate),
          node.mHandle
        );
      });
      for (const auto& entry : OpenSet().Entries()) {
        out.emplace_back(
          std::bit_cast<std::uint32_t>(entry.mNode->mCell),
          -1,
          0u,
          std::bit_cast<std::uint32_t>(entry.mPriority),
          0u,
          entry.mHandle
        );
      }
      return out;
    }

    std::vector<std::uint32_t> mExpanded;
    std::uint64_t mOffers = 0;
    int mClearAfter = -1;
    Cell mClosestCell{};
    float mClosest = 0.0f;

  private:
    [[nodiscard]] static Cell CellOf(
      const Cluster::Data& data,
      const int originX,
      const int originZ,
      const std::uint32_t node
    )
    {
      return {
        static_cast<std::int16_t>(originX + data.mNodes[node].x),
        static_cast<std::int16_t>(originZ + data.mNodes[node].z)
      };
    }

    scfa::HaStar::ClusterMap& mMap;
    int mLevel;
    Cell mGoal;
    bool mSkipReached;
    int mStepsLeft = 0;
    int mCutAfter = -1;
    moho::PathReachedNodes mReached;
  };

  /**
   * A node of some cluster of `level`, so that a search has somewhere to start from and to go to.
   */
  Cell PickNode(
    scfa::HaStar::ClusterMap& map,
    const int level,
    std::mt19937& random
  )
  {
    const scfa::HaStar::Subcluster& clusters = map.mLevels[level];
    for (int tries = 0; tries < 10000; ++tries) {
      const int cx = static_cast<int>(random() % static_cast<unsigned>(clusters.mWidth));
      const int cz = static_cast<int>(random() % static_cast<unsigned>(clusters.mHeight));
      int budget = std::numeric_limits<int>::max() / 2;
      if (!map.WorkOnCluster(cx, cz, level, budget)) {
        continue;
      }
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
} // namespace

// Leaving out the edges to nodes already reached as cheaply gives the same search: the same cells expanded in the same
// order, and every node, parent, cost, open list slot and handle the same at its end.
TEST(
  PathReachedNodes,
  TheSearchIsTheSameWithoutTheEdgesLeftOut
)
{
  std::uint64_t allOffers = 0;
  std::uint64_t keptOffers = 0;
  for (std::uint32_t seed = 1; seed <= 24; ++seed) {
    RandomSource source(seed, 5u + seed % 4u * 10u);
    scfa::HaStar::ClusterCache cache{};
    scfa::HaStar::InitializeClusterCache(cache);
    scfa::HaStar::ClusterMap map(
      &source, kMapCells, kMapCells, cache, kLevels, scfa::Rect2i{0, 0, kMapCells, kMapCells}
    );
    std::mt19937 random(seed * 977u);
    for (int level = 1; level <= static_cast<int>(kLevels); ++level) {
      for (int query = 0; query < 6; ++query) {
        const Cell start = PickNode(map, level, random);
        const Cell goal = PickNode(map, level, random);
        // One pass, many short ones, and one cut in the middle of an expansion; then each with the memory emptied
        // every few clusters.
        const int stepsPerPass = query % 3 == 1 ? 7 : 1 << 20;
        const int cutAfter = query % 3 == 2 ? static_cast<int>(random() % 40u) : -1;
        SCOPED_TRACE(testing::Message() << "seed " << seed << " level " << level << " query " << query);

        GraphSearch plain(map, level, goal, false);
        GraphSearch skipping(map, level, goal, true);
        const bool emptiedOnTheWay = query >= 3;
        skipping.mClearAfter = emptiedOnTheWay ? 3 : -1;
        const int plainEnd = plain.Run(start, stepsPerPass, cutAfter);
        const int skippingEnd = skipping.Run(start, stepsPerPass, cutAfter);

        EXPECT_EQ(plainEnd, skippingEnd);
        ASSERT_EQ(plain.mExpanded, skipping.mExpanded);
        ASSERT_EQ(plain.State(), skipping.State());
        EXPECT_EQ(
          std::bit_cast<std::uint32_t>(plain.mClosestCell), std::bit_cast<std::uint32_t>(skipping.mClosestCell)
        );
        EXPECT_LE(skipping.mOffers, plain.mOffers);
        if (!emptiedOnTheWay) {
          allOffers += plain.mOffers;
          keptOffers += skipping.mOffers;
        }
      }
    }
  }
  // It is worth doing: most offers of the plain walk are ones the search ignores.
  EXPECT_LT(keptOffers * 2, allOffers) << keptOffers << " of " << allOffers;
  RecordProperty("offers", std::to_string(allOffers));
  RecordProperty("kept", std::to_string(keptOffers));
}

/**
 * The bound that leaves an edge out without reading its cost, for every offset two nodes of a cluster can have and
 * every cost bucket: the four-lane distance is the scalar one bit for bit, and no edge is cheaper than it.
 */
TEST(
  PathReachedNodes,
  NoEdgeCostsLessThanTheFourLaneBound
)
{
  namespace simd = moho::math::simd;
  std::mt19937 random(7);
  std::vector<float> costs = {0.0f, 1.0f, 1.414f, 16777216.0f};
  for (int i = 0; i < 12; ++i) {
    costs.push_back(static_cast<float>(random() % 4000000u) / 977.0f);
  }

  // Two nodes in one block, as a cluster holds them.
  alignas(Cluster::Data) std::byte storage[sizeof(Cluster::Data) + 2 * sizeof(Cluster::Node)]{};
  auto* const data = ::new (storage) Cluster::Data{};
  data->mNodeCount = 2;

  std::uint64_t wrong = 0;
  for (int corner = 0; corner < 4; ++corner) {
    const int fromX = (corner & 1) != 0 ? 255 : 0;
    const int fromZ = (corner & 2) != 0 ? 255 : 0;
    for (int x = 0; x < 256; ++x) {
      for (int z = 0; z < 256; z += 4) {
        float xs[4];
        float zs[4];
        for (int lane = 0; lane < 4; ++lane) {
          xs[lane] = static_cast<float>(x);
          zs[lane] = static_cast<float>(z + lane);
        }
        const moho::PathReachedNodes::Nodes nodes{nullptr, xs, zs, 4};
        float distances[4];
        simd::Store4(
          distances,
          moho::PathReachedNodes::StraightDistances(
            nodes, 0, simd::Splat(static_cast<float>(fromX)), simd::Splat(static_cast<float>(fromZ))
          )
        );
        for (int lane = 0; lane < 4; ++lane) {
          data->mNodes[0] = {static_cast<std::uint8_t>(fromX), static_cast<std::uint8_t>(fromZ)};
          data->mNodes[1] = {static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(z + lane)};
          const float scalar = Cluster::NodeOctileDistance(*data, 0, 1);
          wrong += std::bit_cast<std::uint32_t>(scalar) != std::bit_cast<std::uint32_t>(distances[lane]) ? 1u : 0u;
          for (int bucket = 0; bucket < 32; ++bucket) {
            const float edgeCost = Cluster::DequantizeEdgeCost(bucket, scalar);
            for (const float cost : costs) {
              const float reached = cost + edgeCost;
              const float least = cost + distances[lane];
              wrong += least > reached ? 1u : 0u;
            }
          }
        }
      }
    }
  }
  EXPECT_EQ(wrong, 0u);
}

/**
 * A cluster that comes back in the same pass with another number of nodes has nothing reached and its own positions;
 * one with the same number keeps what was reached.
 */
TEST(
  PathReachedNodes,
  AnotherNodeCountStartsTheClusterAfresh
)
{
  const auto fill = [](std::byte* const storage, const int count, const int step) {
    auto* const data = ::new (storage) Cluster::Data{};
    data->mNodeCount = static_cast<std::uint8_t>(count);
    for (int node = 0; node < count; ++node) {
      data->mNodes[node] = {static_cast<std::uint8_t>(node * step), static_cast<std::uint8_t>(node)};
    }
    return data;
  };
  constexpr std::size_t kBytes = sizeof(Cluster::Data) + 16 * sizeof(Cluster::Node);
  alignas(Cluster::Data) std::byte before[kBytes]{};
  alignas(Cluster::Data) std::byte after[kBytes]{};
  alignas(Cluster::Data) std::byte other[kBytes]{};
  const Cluster::Data* const five = fill(before, 5, 3);
  const Cluster::Data* const other5 = fill(other, 5, 2);

  // Six nodes fill as many groups of four as five do, nine fill more, two fewer.
  for (const int count : {6, 9, 2}) {
    SCOPED_TRACE(count);
    const Cluster::Data* const changed = fill(after, count, 7);
    moho::PathReachedNodes reached;
    reached.NodesOf(1, *five).mReached[1] = 4.0f;
    reached.NodesOf(2, *other5).mReached[2] = 6.0f;
    EXPECT_EQ(reached.NodesOf(1, *five).mReached[1], 4.0f);

    for (int again = 0; again < 2; ++again) {
      const auto nodes = reached.NodesOf(1, *changed);
      ASSERT_EQ(nodes.mPadded, (static_cast<std::uint32_t>(count) + 3u) & ~3u);
      for (std::uint32_t node = 0; node < nodes.mPadded; ++node) {
        const bool real = node < static_cast<std::uint32_t>(count);
        const float infinity = std::numeric_limits<float>::infinity();
        EXPECT_EQ(nodes.mReached[node], real ? infinity : -infinity) << node;
        EXPECT_EQ(nodes.mX[node], real ? static_cast<float>(node * 7u) : 0.0f) << node;
        EXPECT_EQ(nodes.mZ[node], real ? static_cast<float>(node) : 0.0f) << node;
      }
    }
    EXPECT_EQ(reached.NodesOf(2, *other5).mReached[2], 6.0f);
  }
}

/**
 * Emptying the memory keeps its room, so passes after the largest one allocate nothing.
 */
TEST(
  PathReachedNodes,
  ClearKeepsTheRoom
)
{
  RandomSource source(3, 25u);
  scfa::HaStar::ClusterCache cache{};
  scfa::HaStar::InitializeClusterCache(cache);
  scfa::HaStar::ClusterMap map(&source, kMapCells, kMapCells, cache, kLevels, scfa::Rect2i{0, 0, kMapCells, kMapCells});
  moho::PathReachedNodes reached;
  const auto touchAll = [&]() {
    const scfa::HaStar::Subcluster& clusters = map.mLevels[1];
    for (int index = 0; index < clusters.mWidth * clusters.mHeight; ++index) {
      int budget = std::numeric_limits<int>::max() / 2;
      ASSERT_TRUE(map.WorkOnCluster(index % clusters.mWidth, index / clusters.mWidth, 1, budget));
      (void)reached.NodesOf(static_cast<std::uint32_t>(index), *clusters.mArray[index].mData);
    }
  };
  touchAll();
  const std::size_t used = reached.UsedValues();
  const std::size_t room = reached.RoomForValues();
  EXPECT_GT(used, 0u);
  EXPECT_LE(room, 2 * used);
  for (int pass = 0; pass < 3; ++pass) {
    reached.Clear();
    EXPECT_EQ(reached.UsedValues(), 0u);
    EXPECT_EQ(reached.RoomForValues(), room);
    touchAll();
    EXPECT_EQ(reached.UsedValues(), used);
    EXPECT_EQ(reached.RoomForValues(), room);
  }
}
