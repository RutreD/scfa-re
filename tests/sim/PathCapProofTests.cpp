// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What ends a path search early (sim_PathCapEarly) against a plain flood of the same map: the flood offers every cell
// the search could ever be offered, whatever its order.
#include "moho/path/PathCapProof.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <random>
#include <set>
#include <span>
#include <vector>

namespace
{
  using moho::PackCellKey;
  using moho::PathCapProof;
  using moho::SOCellPos;
  using scfa::Rect2i;
  using scfa::HaStar::Cluster;

  constexpr int kMapCells = 128;
  constexpr int kRow = kMapCells + 16;

  /**
   * Random open and closed cells with a few open fields.
   */
  class RandomSource final : public scfa::HaStar::IOccupationSource
  {
  public:
    RandomSource(
      std::mt19937& random,
      const unsigned closedPercent
    )
      : mOpen(static_cast<std::size_t>(kRow) * kRow)
    {
      for (std::size_t i = 0; i < mOpen.size(); ++i) {
        mOpen[i] = random() % 100u >= closedPercent;
      }
    }

    void Close(
      const Rect2i& rect
    )
    {
      for (int z = std::max(rect.z0, 0); z < std::min(rect.z1, kRow); ++z) {
        for (int x = std::max(rect.x0, 0); x < std::min(rect.x1, kRow); ++x) {
          mOpen[static_cast<std::size_t>(z * kRow + x)] = false;
        }
      }
    }

    [[nodiscard]] bool IsOpen(
      const int x,
      const int z
    ) const
    {
      return x >= 0 && z >= 0 && x < kRow && z < kRow && mOpen[static_cast<std::size_t>(z * kRow + x)];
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
          bits |= IsOpen(worldX + x, worldY + row) ? 1u << x : 0u;
        }
        outData.mRows[row] = static_cast<std::uint16_t>(bits);
      }
    }

  private:
    std::vector<bool> mOpen;
  };

  /**
   * Answers as a unit's path finder does.
   */
  struct Finder
  {
    struct Bounds
    {
      Rect2i mRect;

      [[nodiscard]] bool Admits(
        const SOCellPos& cell
      ) const
      {
        return cell.x >= mRect.x0 && cell.x < mRect.x1 && cell.z >= mRect.z0 && cell.z < mRect.z1;
      }
    };

    [[nodiscard]] float SearchHeuristic(
      const SOCellPos& cell
    ) const
    {
      const auto dx = static_cast<float>(std::max({0, mGoal.x0 - cell.x, cell.x - mGoal.x1 + 1}));
      const auto dz = static_cast<float>(std::max({0, mGoal.z0 - cell.z, cell.z - mGoal.z1 + 1}));
      return (std::max(dx, dz) + std::min(dx, dz) * 0.41421354f) * 1.01f;
    }

    [[nodiscard]] bool SearchIsGoalCell(
      const SOCellPos& cell
    ) const
    {
      const auto inside = [&cell](const Rect2i& rect) {
        return cell.x >= rect.x0 && cell.x < rect.x1 && cell.z >= rect.z0 && cell.z < rect.z1;
      };
      return inside(mGoal) && !inside(mInner);
    }

    [[nodiscard]] bool SearchWantsRect(
      const Rect2i& rect
    ) const
    {
      const auto touches = [&rect](const Rect2i& other) {
        return rect.x0 < other.x1 && other.x0 < rect.x1 && rect.z0 < other.z1 && other.z0 < rect.z1;
      };
      return touches(mGoal) || touches(mStart);
    }

    [[nodiscard]] bool CanTraverseCell(
      const SOCellPos& cell
    ) const
    {
      if (mOnlyShut != nullptr) {
        return mOnlyShut->count(PackCellKey(cell)) == 0u;
      }
      return mSource->IsOpen(cell.x, cell.z);
    }

    const RandomSource* mSource = nullptr;
    const std::set<std::uint32_t>* mOnlyShut = nullptr; // every other cell can be entered
    Rect2i mGoal{};
    Rect2i mInner{};
    Rect2i mStart{};
    Bounds mBounds{};
  };

  /**
   * The cells a search knows, and those it is offered when it runs on.
   */
  class Flood
  {
  public:
    Flood(
      const scfa::HaStar::ClusterMap& map,
      const Finder& finder
    )
      : mMap(map)
      , mFinder(finder)
    {}

    void Offer(
      const SOCellPos& cell
    )
    {
      if (mKnown.insert(PackCellKey(cell)).second) {
        mOpen.push_back(cell);
        mOffered.push_back(cell);
      }
    }

    void Expand()
    {
      const SOCellPos cell = mOpen.front();
      mOpen.pop_front();
      if (mFinder.SearchWantsRect(mMap.ClusterRect(cell.x, cell.z, 0u))) {
        Steps(cell);
        return;
      }
      for (int level = static_cast<int>(mMap.mNumLevels); level >= 0; --level) {
        const int inside = scfa::HaStar::sClusterSize[level] - 1;
        if ((cell.x & inside) != 0 && (cell.z & inside) != 0) {
          continue;
        }
        if (level == 0) {
          Steps(cell);
          return;
        }
        Edges(cell, level);
        if (!mFinder.SearchWantsRect(mMap.ClusterRect(cell.x, cell.z, static_cast<std::uint8_t>(level)))) {
          return;
        }
      }
    }

    std::deque<SOCellPos> mOpen;
    std::vector<SOCellPos> mOffered;
    std::set<std::uint32_t> mKnown;

  private:
    void Steps(
      const SOCellPos& cell
    )
    {
      for (int dz = -1; dz <= 1; ++dz) {
        for (int dx = -1; dx <= 1; ++dx) {
          // Corners between two closed cells count as open here: that only offers more.
          const SOCellPos to{static_cast<std::int16_t>(cell.x + dx), static_cast<std::int16_t>(cell.z + dz)};
          if (
            (dx != 0 || dz != 0) && mFinder.SearchWantsRect(mMap.ClusterRect(to.x, to.z, 1u)) &&
            mFinder.mBounds.Admits(to) && mFinder.CanTraverseCell(to)
          ) {
            Offer(to);
          }
        }
      }
    }

    void Edges(
      const SOCellPos& cell,
      const int level
    )
    {
      const int size = scfa::HaStar::sClusterSize[level];
      const scfa::HaStar::Subcluster& clusters = mMap.mLevels[level];
      for (int cz = 0; cz < clusters.mHeight; ++cz) {
        for (int cx = 0; cx < clusters.mWidth; ++cx) {
          const Cluster::Data& data = *clusters.mArray[cx + cz * clusters.mWidth].mData;
          for (std::uint32_t from = 0; from < data.mNodeCount; ++from) {
            if (cx * size + data.mNodes[from].x != cell.x || cz * size + data.mNodes[from].z != cell.z) {
              continue;
            }
            for (std::uint32_t to = 0; to < data.mNodeCount; ++to) {
              if (to == from || data.Edges()[Cluster::EdgeIndex(from, to)].cost < 0) {
                continue;
              }
              const SOCellPos end{
                static_cast<std::int16_t>(cx * size + data.mNodes[to].x),
                static_cast<std::int16_t>(cz * size + data.mNodes[to].z)
              };
              const bool wanted = level == static_cast<int>(mMap.mNumLevels) ||
                mFinder.SearchWantsRect(mMap.ClusterRect(end.x, end.z, static_cast<std::uint8_t>(level + 1)));
              if (wanted && mFinder.mBounds.Admits(end)) {
                Offer(end);
              }
            }
          }
        }
      }
    }

    const scfa::HaStar::ClusterMap& mMap;
    const Finder& mFinder;
  };

  /**
   * While it stands, the clusters not among `reads` are empty.
   */
  class OthersEmptied
  {
  public:
    OthersEmptied(
      scfa::HaStar::ClusterMap& map,
      const std::span<const std::uint32_t> reads
    )
    {
      const std::set<std::uint32_t> kept(reads.begin(), reads.end());
      for (int level = 1; level <= static_cast<int>(map.mNumLevels); ++level) {
        scfa::HaStar::Subcluster& clusters = map.mLevels[level];
        for (int index = 0; index < clusters.mWidth * clusters.mHeight; ++index) {
          if (kept.count(moho::PackClusterRead(level, index)) == 0u) {
            mSlots.push_back({&clusters.mArray[index].mData, clusters.mArray[index].mData});
            clusters.mArray[index].mData = &Cluster::sDefaultConstructData;
          }
        }
      }
    }

    ~OthersEmptied()
    {
      for (const Slot& slot : mSlots) {
        *slot.mAt = slot.mData;
      }
    }

    OthersEmptied(const OthersEmptied&) = delete;
    OthersEmptied& operator=(const OthersEmptied&) = delete;

  private:
    struct Slot
    {
      Cluster::Data** mAt;
      Cluster::Data* mData;
    };
    std::vector<Slot> mSlots;
  };
} // namespace

TEST(
  PathCapProof,
  AgreesWithAFloodOfTheMap
)
{
  int nothingCloser = 0;
  int somethingCloser = 0;
  int opensMore = 0;
  std::mt19937 random;
  const auto pick = [&random](const int from, const int to) {
    return from + static_cast<int>(random() % static_cast<unsigned>(to - from));
  };
  // Round 617 is the one that notices a proof that looks on where the search itself steps.
  for (int round = 0; round < 620; ++round) {
    SCOPED_TRACE(testing::Message() << "round " << round);
    random.seed(static_cast<unsigned>(round));
    RandomSource source(random, static_cast<unsigned>(pick(2, 30)));
    // The goal: a cell or a few, now and then a ring, in or beside something closed, at times on a cluster's border.
    Finder finder;
    finder.mSource = &source;
    const int goalX = pick(2, kMapCells - 8);
    const int goalZ = pick(2, kMapCells - 8);
    const int goalSize = pick(1, 6);
    finder.mGoal = {goalX, goalZ, goalX + goalSize, goalZ + goalSize};
    if (goalSize > 2 && pick(0, 2) == 0) {
      finder.mInner = {goalX + 1, goalZ + 1, goalX + goalSize - 1, goalZ + goalSize - 1};
    }
    const int around = pick(0, 7);
    source.Close({goalX - around, goalZ - around, goalX + goalSize + around, goalZ + goalSize + around});
    for (int walls = pick(0, 4); walls > 0; --walls) { // through the whole map: no edge leads across
      const int at = pick(10, kMapCells - 10);
      source.Close(pick(0, 2) == 0 ? Rect2i{at, 0, at + 1, kRow} : Rect2i{0, at, kRow, at + 1});
    }
    finder.mBounds.mRect = pick(0, 2) == 0 ? Rect2i{0, 0, kMapCells, kMapCells}
                                           : Rect2i{pick(0, 30), pick(0, 30), pick(90, kMapCells), pick(90, kMapCells)};
    SOCellPos start{static_cast<std::int16_t>(pick(30, 90)), static_cast<std::int16_t>(pick(30, 90))};

    scfa::HaStar::ClusterCache cache{};
    scfa::HaStar::InitializeClusterCache(cache);
    scfa::HaStar::ClusterMap map(&source, kMapCells, kMapCells, cache, 2u, Rect2i{-1, -1, 2, 2});
    EXPECT_FALSE(PathCapProof::IsWholeMapClean(map));
    int budget = std::numeric_limits<int>::max() / 2;
    map.BackgroundWork(budget);
    ASSERT_TRUE(PathCapProof::IsWholeMapClean(map));

    // Now and then it starts on a node at the edge of its bounds, where the edges lead around and its steps don't.
    const bool atTheEdge = pick(0, 3) == 0;
    if (atTheEdge) {
      const int clusterX = pick(4, 12);
      const int clusterZ = pick(4, 12);
      const Cluster::Data& data = *map.mLevels[1].mArray[clusterX + clusterZ * map.mLevels[1].mWidth].mData;
      if (data.mNodeCount != 0u) {
        const auto& node = data.mNodes[static_cast<std::size_t>(pick(0, static_cast<int>(data.mNodeCount)))];
        start = {static_cast<std::int16_t>(clusterX * 8 + node.x), static_cast<std::int16_t>(clusterZ * 8 + node.z)};
        finder.mBounds.mRect.x0 = start.x;
      }
    }
    finder.mStart = {start.x, start.z, start.x + 1, start.z + 1};

    Flood flood(map, finder);
    flood.Offer(start);
    for (int step = pick(0, atTheEdge ? 2 : 8) == 0 ? 0 : pick(1, 250); step > 0 && !flood.mOpen.empty(); --step) {
      flood.Expand();
    }
    float closest = std::numeric_limits<float>::max();
    for (const SOCellPos& cell : flood.mOffered) {
      closest = std::min(closest, finder.SearchHeuristic(cell));
    }
    const std::vector<SOCellPos> open(flood.mOpen.begin(), flood.mOpen.end());
    const std::set<std::uint32_t> known = flood.mKnown;
    flood.mOffered.clear();
    while (!flood.mOpen.empty()) {
      flood.Expand();
    }
    const auto better = [&](const SOCellPos& cell) {
      return finder.SearchHeuristic(cell) < closest || finder.SearchIsGoalCell(cell);
    };
    const bool closerComes = std::any_of(flood.mOffered.begin(), flood.mOffered.end(), better);
    const int opened = static_cast<int>(flood.mOffered.size());

    PathCapProof proof;
    const auto nothing = [&](const Finder& asked) {
      proof.Begin();
      return proof.NothingCloser(map, asked, asked.mBounds, asked.mGoal, closest);
    };
    if (nothing(finder)) {
      ++nothingCloser;
      EXPECT_FALSE(closerComes);
      // It rests on what it names and on nothing else.
      const std::vector<std::uint32_t> reads(proof.Reads().begin(), proof.Reads().end());
      const std::set<std::uint32_t> named(reads.begin(), reads.end());
      for (int level = 1; level <= static_cast<int>(map.mNumLevels); ++level) {
        const int size = scfa::HaStar::sClusterSize[level];
        const int width = map.mLevels[level].mWidth;
        for (int index = 0; index < width * map.mLevels[level].mHeight; ++index) {
          bool matters = false; // a rebuilt cluster could have a node there
          for (int i = 0; i < (size + 1) * (size + 1); ++i) {
            const SOCellPos cell{
              static_cast<std::int16_t>(index % width * size + i % (size + 1)),
              static_cast<std::int16_t>(index / width * size + i / (size + 1))
            };
            matters = matters || (better(cell) && finder.mBounds.Admits(cell));
          }
          EXPECT_TRUE(!matters || named.count(moho::PackClusterRead(level, index)) != 0u);
        }
      }
      std::set<std::uint32_t> shut;
      for (const SOCellPos& cell : proof.Shut()) {
        EXPECT_FALSE(finder.CanTraverseCell(cell));
        shut.insert(PackCellKey(cell));
      }
      Finder others = finder;
      others.mOnlyShut = &shut;
      EXPECT_TRUE(nothing(others));
      const OthersEmptied emptied(map, reads);
      EXPECT_TRUE(nothing(finder));
    } else {
      ++somethingCloser;
    }

    Finder anyCell = finder; // the walk is compared also where the search would end at a goal cell
    anyCell.mInner = anyCell.mGoal;
    const auto opens = [&](const int enough) {
      proof.Begin();
      for (const SOCellPos& cell : open) {
        if (!proof.StartFrom(anyCell, cell)) {
          ADD_FAILURE() << "no cell is a goal cell of this finder";
        }
      }
      return proof.OpensAnother(map, finder, finder.mBounds, enough, [&known](const SOCellPos& cell) {
        return known.count(PackCellKey(cell)) != 0u;
      });
    };
    const int all = opens(std::numeric_limits<int>::max());
    EXPECT_LE(all, opened);
    if (all > 0) {
      ++opensMore;
      const int part = pick(1, all + 1);
      EXPECT_EQ(opens(part), part);
      const std::vector<std::uint32_t> reads(proof.Reads().begin(), proof.Reads().end());
      const OthersEmptied emptied(map, reads);
      EXPECT_EQ(opens(part), part);
    }
  }
  EXPECT_GT(nothingCloser, 60); // or it tested nothing
  EXPECT_GT(somethingCloser, 60);
  EXPECT_GT(opensMore, 200);
}

// A search that stands inside a ring of goal cells is at distance 0, and each of them is still worth going to.
TEST(
  PathCapProof,
  SeesAGoalCellAtNoDistance
)
{
  std::mt19937 random(1u);
  for (const bool shut : {false, true}) {
    RandomSource source(random, 0u);
    if (shut) {
      source.Close({0, 0, kRow, kRow});
    }
    scfa::HaStar::ClusterCache cache{};
    scfa::HaStar::InitializeClusterCache(cache);
    scfa::HaStar::ClusterMap map(&source, kMapCells, kMapCells, cache, 2u, Rect2i{-1, -1, 2, 2});
    int budget = std::numeric_limits<int>::max() / 2;
    map.BackgroundWork(budget);

    Finder finder;
    finder.mSource = &source;
    finder.mBounds.mRect = {0, 0, kMapCells, kMapCells};
    finder.mGoal = {42, 42, 47, 47}; // inside one cluster, so no node is a goal cell
    finder.mInner = {43, 43, 46, 46};
    PathCapProof proof;
    EXPECT_EQ(proof.NothingCloser(map, finder, finder.mBounds, finder.mGoal, 0.0f), shut);
    EXPECT_EQ(proof.Shut().size(), shut ? 16u : 0u);
  }
}

namespace
{
  /**
   * Every cell is as far from the goal as the closest one, and one cell is the goal.
   */
  struct OneGoalCell
  {
    [[nodiscard]] float SearchHeuristic(
      const SOCellPos&
    ) const
    {
      return 5.0f;
    }

    [[nodiscard]] bool SearchIsGoalCell(
      const SOCellPos& cell
    ) const
    {
      return PackCellKey(cell) == PackCellKey(mGoal);
    }

    [[nodiscard]] bool SearchWantsRect(
      const Rect2i&
    ) const
    {
      return true;
    }

    [[nodiscard]] bool CanTraverseCell(
      const SOCellPos& cell
    ) const
    {
      return !mShut || !SearchIsGoalCell(cell);
    }

    [[nodiscard]] bool Admits(
      const SOCellPos& cell
    ) const
    {
      return mAdmits || !SearchIsGoalCell(cell);
    }

    SOCellPos mGoal{};
    bool mShut = false;
    bool mAdmits = true;
  };
} // namespace

// A goal cell counts however far it is: when the unit can enter it, when a cluster has a node on it, whoever stands
// there, and when the search has it open already.
TEST(
  PathCapProof,
  SeesAGoalCellThatIsNoCloser
)
{
  std::mt19937 random(1u);
  RandomSource source(random, 0u);
  scfa::HaStar::ClusterCache cache{};
  scfa::HaStar::InitializeClusterCache(cache);
  scfa::HaStar::ClusterMap map(&source, kMapCells, kMapCells, cache, 2u, Rect2i{-1, -1, 2, 2});
  int budget = std::numeric_limits<int>::max() / 2;
  map.BackgroundWork(budget);
  const auto nothingCloser = [&map](PathCapProof& proof, const OneGoalCell& finder) {
    proof.Begin();
    const Rect2i goal{finder.mGoal.x, finder.mGoal.z, finder.mGoal.x + 1, finder.mGoal.z + 1};
    return proof.NothingCloser(map, finder, finder, goal, 5.0f);
  };

  PathCapProof proof;
  const SOCellPos inside{44, 44};
  EXPECT_FALSE(nothingCloser(proof, {.mGoal = inside}));
  EXPECT_TRUE(nothingCloser(proof, {.mGoal = inside, .mAdmits = false}));
  ASSERT_TRUE(nothingCloser(proof, {.mGoal = inside, .mShut = true}));
  ASSERT_EQ(proof.Shut().size(), 1u);
  EXPECT_EQ(PackCellKey(proof.Shut().front()), PackCellKey(inside));

  const Cluster::Data& data = *map.mLevels[1].mArray[5 + 5 * map.mLevels[1].mWidth].mData;
  ASSERT_GT(data.mNodeCount, 0u);
  const SOCellPos node{
    static_cast<std::int16_t>(40 + data.mNodes[0].x), static_cast<std::int16_t>(40 + data.mNodes[0].z)
  };
  EXPECT_FALSE(nothingCloser(proof, {.mGoal = node, .mShut = true}));
  EXPECT_TRUE(nothingCloser(proof, {.mGoal = node, .mShut = true, .mAdmits = false}));

  proof.Begin();
  EXPECT_FALSE(proof.StartFrom(OneGoalCell{.mGoal = inside, .mShut = true}, inside));
  EXPECT_TRUE(proof.StartFrom(OneGoalCell{.mGoal = inside, .mShut = true}, node));
}

// One node on the border of two clusters just inside the reach of the goal, and nothing else: it counts.
TEST(
  PathCapProof,
  SeesANodeOnTheBorderOfTheReach
)
{
  std::mt19937 random(1u);
  RandomSource source(random, 0u);
  source.Close({0, 0, 58, kRow}); // the clusters on the left end in closed ground
  scfa::HaStar::ClusterCache cache{};
  scfa::HaStar::InitializeClusterCache(cache);
  scfa::HaStar::ClusterMap map(&source, kMapCells, kMapCells, cache, 2u, Rect2i{-1, -1, 2, 2});
  int budget = std::numeric_limits<int>::max() / 2;
  map.BackgroundWork(budget);

  Finder finder;
  finder.mSource = &source;
  finder.mBounds.mRect = {0, 0, kMapCells, kMapCells};
  int seen = 0;
  for (int goalX = 40; goalX < 58; ++goalX) {
    for (int goalZ = 40; goalZ < 57; ++goalZ) {
      finder.mGoal = {goalX, goalZ, goalX + 1, goalZ + 1};
      float nearest = std::numeric_limits<float>::max();
      for (int level = 1; level <= 2; ++level) {
        const scfa::HaStar::Subcluster& clusters = map.mLevels[level];
        const int size = scfa::HaStar::sClusterSize[level];
        for (int index = 0; index < clusters.mWidth * clusters.mHeight; ++index) {
          const Cluster::Data& data = *clusters.mArray[index].mData;
          for (std::uint32_t node = 0; node < data.mNodeCount; ++node) {
            nearest = std::min(
              nearest,
              finder.SearchHeuristic(
                {static_cast<std::int16_t>(index % clusters.mWidth * size + data.mNodes[node].x),
                 static_cast<std::int16_t>(index / clusters.mWidth * size + data.mNodes[node].z)}
              )
            );
          }
        }
      }
      // Cell by cell steps end at the goal's own cluster, in closed ground.
      const std::set<std::uint32_t> none;
      PathCapProof proof;
      ASSERT_LT(nearest, 60.0f);
      EXPECT_FALSE(proof.NothingCloser(map, finder, finder.mBounds, finder.mGoal, std::nextafter(nearest, 1000.0f)));
      proof.Begin();
      seen += proof.NothingCloser(map, finder, finder.mBounds, finder.mGoal, nearest) ? 1 : 0;
    }
  }
  EXPECT_GT(seen, 100);
}
