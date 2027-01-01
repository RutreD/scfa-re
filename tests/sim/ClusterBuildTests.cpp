// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/algorithms/Cluster.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <random>
#include <utility>
#include <vector>

#include "scfa/core/algorithms/AStarSearch.h"

namespace
{
  /**
   * A deterministic occupancy per cluster origin, recording the order the clusters are asked for.
   */
  class RecordingSource final : public scfa::HaStar::IOccupationSource
  {
  public:
    void GetOccupationData(
      const int worldX,
      const int worldY,
      scfa::HaStar::OccupationData& outData
    ) override
    {
      mCalls.emplace_back(worldX, worldY);
      for (int row = 0; row < 9; ++row) {
        // Closes a few cells that move with the origin, so neighbouring clusters differ.
        outData.mRows[row] =
          static_cast<std::uint16_t>(0x1FFu & ~(1u << static_cast<unsigned>((worldX / 8 + worldY / 8 + row) % 9)));
      }
    }

    std::vector<std::pair<int, int>> mCalls;
  };

  constexpr unsigned int kMapCells = 256u;
  constexpr unsigned int kLevels = 3u;

  scfa::HaStar::ClusterCache NewCache()
  {
    scfa::HaStar::ClusterCache cache{};
    scfa::HaStar::InitializeClusterCache(cache);
    return cache;
  }

  std::vector<std::pair<int, int>> PlannedOrigins(
    const std::vector<scfa::HaStar::SPlannedCluster>& planned
  )
  {
    std::vector<std::pair<int, int>> origins;
    for (const scfa::HaStar::SPlannedCluster& cluster : planned) {
      origins.emplace_back(8 * cluster.mX, 8 * cluster.mY);
    }
    return origins;
  }

  /**
   * Open interior, every other cell open along each border: five runs per edge, 20 boundary contacts before
   * duplicates are removed, more than the 16 the node list holds inline.
   */
  scfa::HaStar::OccupationData AlternatingBorderWindow()
  {
    scfa::HaStar::OccupationData data{};
    for (int z = 0; z < 9; ++z) {
      if (z == 0 || z == 8) {
        data.mRows[z] = 0x155u; // x = 0, 2, 4, 6, 8
      } else if (z % 2 == 0) {
        data.mRows[z] = 0x1FFu; // whole row, both border cells open
      } else {
        data.mRows[z] = 0x0FEu; // interior only, both border cells closed
      }
    }
    return data;
  }
} // namespace

// The node list grows past its inline storage while the contacts are collected (a crash in replays before the fix).
TEST(
  ClusterBuild,
  MoreBoundaryContactsThanInlineNodesKeepsTheConnectedOnes
)
{
  const scfa::HaStar::Cluster cluster = scfa::HaStar::ClusterBuild(AlternatingBorderWindow());
  ASSERT_NE(cluster.mData, nullptr);

  std::vector<std::pair<int, int>> nodes;
  for (unsigned int i = 0; i < cluster.mData->mNodeCount; ++i) {
    nodes.emplace_back(cluster.mData->mNodes[i].x, cluster.mData->mNodes[i].z);
  }

  // Sorted by z, then x. The corners are collected too, but their only open neighbour is diagonal past two closed
  // cells, so no path leaves them and they are dropped as unconnected.
  const std::vector<std::pair<int, int>> expected = {
    {2, 0},
    {4, 0},
    {6, 0},
    {0, 2},
    {8, 2},
    {0, 4},
    {8, 4},
    {0, 6},
    {8, 6},
    {2, 8},
    {4, 8},
    {6, 8},
  };
  EXPECT_EQ(nodes, expected);
}

/**
 * Added in our engine implementation (sim_PathBackgroundAhead): the plan names the clusters the background work
 * rebuilds, in its order, and leaves the same budget, beat after beat, also after a dirty rect lands mid-scan.
 */
TEST(
  ClusterBackgroundPlan,
  NamesTheRebuildsInOrderForEveryBudget
)
{
  for (const int beatBudget : {5, 15, 25, 105, 170, 1000}) {
    const scfa::HaStar::ClusterCache cache = NewCache();
    RecordingSource source;
    scfa::HaStar::ClusterMap map(&source, kMapCells, kMapCells, cache, kLevels, scfa::Rect2i{0, 0, 0, 0});
    int beats = 0;
    while (map.mIsDone == 0u && beats < 4000) {
      if (beats == 7) {
        map.DirtyRect(scfa::Rect2i{40, 40, 90, 70}); // behind and ahead of the scan position
      }
      std::vector<scfa::HaStar::SPlannedCluster> planned;
      int planBudget = beatBudget;
      map.PlanBackgroundWork(planBudget, planned);

      source.mCalls.clear();
      int budget = beatBudget;
      map.BackgroundWork(budget);

      ASSERT_EQ(PlannedOrigins(planned), source.mCalls) << "budget " << beatBudget << " beat " << beats;
      ASSERT_EQ(planBudget, budget) << "budget " << beatBudget << " beat " << beats;
      ++beats;
    }
    EXPECT_NE(map.mIsDone, 0u) << "budget " << beatBudget;
  }
}

/**
 * Added in our engine implementation (sim_PathBackgroundAhead): with the plan's answers set, the rebuild takes them
 * instead of asking the source and ends with the same clusters as a rebuild that read them itself.
 */
TEST(
  ClusterBackgroundPlan,
  PlannedAnswersReplaceTheReads
)
{
  const scfa::HaStar::ClusterCache cache = NewCache();
  RecordingSource plainSource;
  RecordingSource plannedSource;
  scfa::HaStar::ClusterMap plain(&plainSource, kMapCells, kMapCells, cache, kLevels, scfa::Rect2i{0, 0, 0, 0});
  scfa::HaStar::ClusterMap ahead(&plannedSource, kMapCells, kMapCells, cache, kLevels, scfa::Rect2i{0, 0, 0, 0});

  for (int beat = 0; beat < 400 && (plain.mIsDone == 0u || ahead.mIsDone == 0u); ++beat) {
    int plainBudget = 1000;
    plain.BackgroundWork(plainBudget);

    std::vector<scfa::HaStar::SPlannedCluster> planned;
    int planBudget = 1000;
    ahead.PlanBackgroundWork(planBudget, planned);
    std::vector<scfa::HaStar::OccupationData> data(planned.size());
    std::vector<scfa::HaStar::SPrebuiltCluster> builds(planned.size());
    for (std::size_t index = 0; index < planned.size(); ++index) {
      ahead.ReadPlannedOccupancy(planned[index], data[index], builds[index]);
    }
    scfa::HaStar::SPlannedOccupancy plan{};
    plan.mClusters = planned.data();
    plan.mData = data.data();
    plan.mBuilds = builds.data();
    plan.mCount = planned.size();
    plan.mCheck = (beat % 2) != 0;
    plannedSource.mCalls.clear();
    scfa::HaStar::tPlannedOccupancy = &plan;
    int budget = 1000;
    ahead.BackgroundWork(budget);
    scfa::HaStar::tPlannedOccupancy = nullptr;

    // Without check mode the source is not asked at all; check mode reads each planned cluster once more.
    EXPECT_EQ(plannedSource.mCalls.size(), plan.mCheck ? planned.size() : 0u);
    EXPECT_EQ(plan.mNext, plan.mCount);
    EXPECT_EQ(plan.mMissed, 0u);
    EXPECT_EQ(plan.mMismatched, 0u);
    EXPECT_EQ(budget, plainBudget);
  }
  ASSERT_NE(plain.mIsDone, 0u);
  ASSERT_NE(ahead.mIsDone, 0u);
  for (unsigned int level = 1u; level <= kLevels; ++level) {
    const int count = plain.mLevels[level].mWidth * plain.mLevels[level].mHeight;
    for (int index = 0; index < count; ++index) {
      ASSERT_EQ(plain.mLevels[level].mArray[index].mData, ahead.mLevels[level].mArray[index].mData)
        << "level " << level << " cluster " << index;
    }
  }
}

/**
 * Added in our engine implementation (sim_PathBackgroundAhead): the nodes and edges computed ahead build the same
 * cluster as ClusterBuild, for an open, a split and an empty window.
 */
TEST(
  ClusterBackgroundPlan,
  PartsBuildTheSameCluster
)
{
  scfa::HaStar::OccupationData split{};
  for (int row = 0; row < 9; ++row) {
    split.mRows[row] = static_cast<std::uint16_t>(row == 4 ? 0x000u : 0x1FFu);
  }
  scfa::HaStar::OccupationData open{};
  for (int row = 0; row < 9; ++row) {
    open.mRows[row] = 0x1FFu;
  }
  const scfa::HaStar::OccupationData empty{};
  for (const scfa::HaStar::OccupationData& window : {AlternatingBorderWindow(), split, open, empty}) {
    const scfa::HaStar::Cluster built = scfa::HaStar::ClusterBuild(window);
    scfa::HaStar::SPrebuiltCluster parts{};
    scfa::HaStar::ClusterBuildParts(window, parts);
    ASSERT_TRUE(parts.mReady);
    const scfa::HaStar::Cluster fromParts = scfa::HaStar::ClusterFromParts(
      parts.mNodes.data(), parts.mEdges.data(), static_cast<unsigned int>(parts.mNodes.size())
    );
    ASSERT_NE(built.mData, nullptr);
    ASSERT_NE(fromParts.mData, nullptr);
    EXPECT_EQ(built.cmp(fromParts), 0);
  }
}

namespace
{
  /**
   * Sets `sim_PathFastSearch`'s variable for one scope.
   */
  class FastSearchScope
  {
  public:
    explicit FastSearchScope(
      const bool on
    )
      : mWas(scfa::gAStarFastSearch)
    {
      scfa::gAStarFastSearch = on;
    }
    ~FastSearchScope()
    {
      scfa::gAStarFastSearch = mWas;
    }
    FastSearchScope(const FastSearchScope&) = delete;
    FastSearchScope& operator=(const FastSearchScope&) = delete;

  private:
    bool mWas;
  };

  struct SmallCell
  {
    float mDistance;
    std::uint16_t mKey;
    std::uint8_t mPad[2];
  };

  [[nodiscard]] std::size_t hash_value(
    const SmallCell& cell
  )
  {
    return fa::hash_value(cell.mKey);
  }

  struct SmallCellLess
  {
    [[nodiscard]] static bool operator()(
      const SmallCell& lhs,
      const SmallCell& rhs
    ) noexcept
    {
      return lhs.mKey < rhs.mKey;
    }
  };

  struct SmallCellKey
  {
    [[nodiscard]] static std::uint16_t operator()(
      const SmallCell& cell
    ) noexcept
    {
      return cell.mKey;
    }
  };

  using SmallNode = scfa::AStarNode<SmallCell>;
  /**
   * Four inline nodes, so the test also runs past them and past the inline index.
   */
  using SmallTable =
    scfa::AStarSmallNodeTable<SmallCell, SmallNode, fa::hash_compare<SmallCell, SmallCellLess>, SmallCellKey, 4>;

  struct SmallModelEntry
  {
    SmallNode* mNode;
    float mFirstDistance;
    float mTag;
  };

  /**
   * Random finds, inserts and clears against a std::map; `keys` is how many different keys are drawn.
   */
  void CheckSmallTableAgainstAMap(
    const unsigned keys,
    const unsigned seed
  )
  {
    SmallTable table;
    std::map<std::uint16_t, SmallModelEntry> model;
    std::mt19937 random(seed);
    float nextTag = 1.0f;

    for (int step = 0; step < 30000; ++step) {
      const unsigned what = random() % 1000u;
      SmallCell cell{};
      cell.mKey = static_cast<std::uint16_t>((random() % keys) * 2654435761u >> 16u);
      cell.mDistance = static_cast<float>(step);

      if (what < 3u) {
        table.clear();
        model.clear();
      } else if (what < 300u) {
        SmallNode* const found = table.Find(cell);
        const auto known = model.find(cell.mKey);
        ASSERT_EQ(found != nullptr, known != model.end()) << "step " << step;
        if (found != nullptr) {
          ASSERT_EQ(found, known->second.mNode) << "step " << step;
        }
      } else {
        SmallNode& node = table.FindOrCreate(cell);
        const auto known = model.find(cell.mKey);
        if (known != model.end()) {
          // The node made for the key, where it was, with what was written into it and the cell it was made for.
          ASSERT_EQ(&node, known->second.mNode) << "step " << step;
          ASSERT_EQ(node.mCost, known->second.mTag) << "step " << step;
          ASSERT_EQ(node.mCell.mDistance, known->second.mFirstDistance) << "step " << step;
        } else {
          ASSERT_EQ(node.mState, scfa::AStarNodeState::Unvisited) << "step " << step;
          ASSERT_EQ(node.mParent, nullptr) << "step " << step;
          ASSERT_EQ(node.mCost, 0.0f) << "step " << step;
          ASSERT_EQ(node.mHandle, 0) << "step " << step;
          ASSERT_EQ(node.mCell.mDistance, cell.mDistance) << "step " << step;
          node.mCost = nextTag;
          model.emplace(cell.mKey, SmallModelEntry{&node, cell.mDistance, nextTag});
          nextTag += 1.0f;
        }
        ASSERT_EQ(node.mCell.mKey, cell.mKey) << "step " << step;
      }
    }
  }

  /**
   * A square of cells, each closed with the chance `closedPerMille`, cut into the 9x9 windows of level 1.
   */
  class RandomGround
  {
  public:
    RandomGround(
      const int cells,
      const unsigned closedPerMille,
      const unsigned seed
    )
      : mSide(cells + 1)
      , mOpen(static_cast<std::size_t>(mSide) * static_cast<std::size_t>(mSide))
    {
      std::mt19937 random(seed);
      for (std::size_t index = 0; index < mOpen.size(); ++index) {
        mOpen[index] = (random() % 1000u) >= closedPerMille;
      }
    }

    [[nodiscard]] scfa::HaStar::OccupationData Window(
      const int clusterX,
      const int clusterZ
    ) const
    {
      scfa::HaStar::OccupationData data{};
      for (int z = 0; z < 9; ++z) {
        std::uint16_t row = 0u;
        for (int x = 0; x < 9; ++x) {
          if (mOpen[static_cast<std::size_t>((8 * clusterZ + z) * mSide + 8 * clusterX + x)]) {
            row = static_cast<std::uint16_t>(row | (1u << static_cast<unsigned>(x)));
          }
        }
        data.mRows[z] = row;
      }
      return data;
    }

  private:
    int mSide;
    std::vector<bool> mOpen;
  };

  /**
   * The clusters one level up: each from its 4x4 children, `side` children along an edge.
   */
  [[nodiscard]] std::vector<scfa::HaStar::Cluster> BuildParents(
    const std::vector<scfa::HaStar::Cluster>& children,
    const int side,
    const int childLevel
  )
  {
    std::vector<scfa::HaStar::Cluster> parents;
    for (int parentZ = 0; parentZ < side / 4; ++parentZ) {
      for (int parentX = 0; parentX < side / 4; ++parentX) {
        scfa::HaStar::SubclusterData data{};
        data.mLevel = childLevel;
        int writeIndex = 0;
        for (int childZ = 4 * parentZ; childZ < 4 * parentZ + 4; ++childZ) {
          for (int childX = 4 * parentX; childX < 4 * parentX + 4; ++childX) {
            data.mClusters[writeIndex] = children[static_cast<std::size_t>(childX + childZ * side)];
            ++writeIndex;
          }
        }
        parents.push_back(scfa::HaStar::ClusterBuild(data));
      }
    }
    return parents;
  }
} // namespace

// Added in our engine implementation (sim_PathFastSearch): the subcluster search's own node table finds and makes
// the nodes a map would, and a node stays where it is, with few keys and with more than fit inline.
TEST(
  AStarSmallNodeTable,
  AnswersAsAMapDoesUnderRandomOperations
)
{
  for (const bool fast : {true, false}) {
    const FastSearchScope scope(fast);
    CheckSmallTableAgainstAMap(3u, 1u);
    CheckSmallTableAgainstAMap(40u, 2u);
    CheckSmallTableAgainstAMap(700u, 3u);
    CheckSmallTableAgainstAMap(60000u, 4u);
  }
}

/**
 * Added in our engine implementation (sim_PathFastSearch): a key that differs from a stored one in a single bit is
 * another cell, also where the search for it walks past the stored one.
 */
TEST(
  AStarSmallNodeTable,
  TellsKeysApartByEachBit
)
{
  const FastSearchScope scope(true);
  std::mt19937 random(5u);
  for (int round = 0; round < 4000; ++round) {
    SmallTable table; // four keys in its eight slots: the chains are as long as they get
    std::uint16_t keys[4];
    for (std::uint16_t& key : keys) {
      key = static_cast<std::uint16_t>(random());
      SmallCell cell{};
      cell.mKey = key;
      (void)table.FindOrCreate(cell);
    }
    for (const std::uint16_t key : keys) {
      for (unsigned bit = 0u; bit < 16u; ++bit) {
        SmallCell neighbour{};
        neighbour.mKey = static_cast<std::uint16_t>(key ^ (1u << bit));
        const bool stored = std::find(std::begin(keys), std::end(keys), neighbour.mKey) != std::end(keys);
        ASSERT_EQ(table.Find(neighbour) != nullptr, stored) << "key " << key << " bit " << bit;
      }
    }
  }
}

/**
 * Added in our engine implementation (sim_PathFastSearch): the clusters of levels 2 and 3 are the same bytes
 * whichever node table their search used, on open, broken and mostly closed ground.
 */
TEST(
  ClusterBuild,
  SubclustersAreTheSameWithEitherNodeTable
)
{
  unsigned seed = 100u;
  std::size_t compared = 0;
  std::size_t withNodes = 0;
  for (const unsigned closedPerMille : {0u, 20u, 80u, 200u, 350u, 500u, 800u}) {
    for (int round = 0; round < 3; ++round) {
      const RandomGround ground(128, closedPerMille, ++seed);
      std::vector<scfa::HaStar::Cluster> level1;
      for (int z = 0; z < 16; ++z) {
        for (int x = 0; x < 16; ++x) {
          level1.push_back(scfa::HaStar::ClusterBuild(ground.Window(x, z)));
        }
      }

      std::vector<scfa::HaStar::Cluster> level2[2];
      std::vector<scfa::HaStar::Cluster> level3[2];
      for (const int fast : {0, 1}) {
        const FastSearchScope scope(fast != 0);
        level2[fast] = BuildParents(level1, 16, 1);
        level3[fast] = BuildParents(level2[fast], 4, 2);
      }

      for (const auto* const levels : {level2, level3}) {
        ASSERT_EQ(levels[0].size(), levels[1].size());
        for (std::size_t index = 0; index < levels[0].size(); ++index) {
          ASSERT_NE(levels[0][index].mData, nullptr);
          ASSERT_NE(levels[1][index].mData, nullptr);
          ASSERT_EQ(levels[0][index].cmp(levels[1][index]), 0)
            << "closed " << closedPerMille << " round " << round << " cluster " << index;
          ++compared;
          withNodes += (levels[0][index].mData->mNodeCount != 0u) ? 1u : 0u;
        }
      }
    }
  }
  EXPECT_EQ(compared, 7u * 3u * 17u);
  EXPECT_GT(withNodes, compared / 2u);
}

/**
 * Added in our engine implementation (sim_PathMergeByIndex): the clusters of levels 2 and 3 are the same bytes from
 * the numbered nodes as from a search with a node table, on open, broken and mostly closed ground.
 */
TEST(
  ClusterBuild,
  SubclustersAreTheSameByIndex
)
{
  unsigned seed = 500u;
  std::size_t compared = 0;
  std::size_t withEdges = 0;
  for (const unsigned closedPerMille : {0u, 10u, 50u, 120u, 200u, 300u, 400u, 500u, 700u}) {
    for (int round = 0; round < 6; ++round) {
      const RandomGround ground(128, closedPerMille, ++seed);
      std::vector<scfa::HaStar::Cluster> level1;
      for (int z = 0; z < 16; ++z) {
        for (int x = 0; x < 16; ++x) {
          level1.push_back(scfa::HaStar::ClusterBuild(ground.Window(x, z)));
        }
      }

      std::vector<scfa::HaStar::Cluster> built[2];
      for (const bool byIndex : {false, true}) {
        scfa::HaStar::gMergeByIndex = byIndex;
        std::vector<scfa::HaStar::Cluster>& into = built[byIndex ? 1 : 0];
        into = BuildParents(level1, 16, 1);
        const std::vector<scfa::HaStar::Cluster> above = BuildParents(into, 4, 2);
        into.insert(into.end(), above.begin(), above.end());
      }
      scfa::HaStar::gMergeByIndex = true;

      for (std::size_t index = 0; index < built[0].size(); ++index) {
        ASSERT_EQ(built[0][index].cmp(built[1][index]), 0)
          << "closed " << closedPerMille << " round " << round << " cluster " << index;
        ++compared;
        withEdges += built[0][index].mData->mNodeCount > 1u ? 1u : 0u;
      }
    }
  }
  EXPECT_EQ(compared, 9u * 6u * 17u);
  EXPECT_GT(withEdges, compared / 2u);
}
