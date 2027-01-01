// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "moho/sim/SOCellPos.h"
#include "scfa/core/algorithms/Cluster.h"
#include "scfa/core/containers/FlatGenerationMap.h"

namespace moho
{
  /**
   * A cluster read: its level in the top byte, `x + z * width` below.
   */
  [[nodiscard]] constexpr std::uint32_t PackClusterRead(
    const int level,
    const int index
  ) noexcept
  {
    return (static_cast<std::uint32_t>(level) << 24) | static_cast<std::uint32_t>(index);
  }

  /**
   * Stands among the reads of a search for "no cluster of the map waited for its rebuild"; sorts after every cluster.
   */
  inline constexpr std::uint32_t kWholeMapCleanRead = 0xFF000000u;

  /**
   * What `sim_PathCapEarly` did so far, on all threads.
   */
  struct SPathCapCounts
  {
    std::uint64_t mSearches = 0;   // ended early; in check mode: would have been
    std::uint64_t mExpansions = 0; // their expansions left out
    std::uint64_t mMismatches = 0; // check mode: ended in another way
  };
  [[nodiscard]] SPathCapCounts PATH_CapCounts() noexcept;

  /**
   * Added in our engine implementation (`sim_PathCapEarly`): shows, long before it happens, that a path search to a
   * goal it can't reach will run to its cap and come back with the closest cell it has now.
   *
   * Such a search spends nearly all its expansions on cells that change nothing. Two things settle it: no cell that is
   * closer than the closest one, and no goal cell, can ever be offered to it (`NothingCloser`), and the cells it is
   * sure to open still outnumber the expansions left (`OpensAnother`). Both only hold while no cluster waits for its
   * rebuild (`IsWholeMapClean`), and within one pass, in which neither units nor clusters change.
   *
   * What the answers rest on is kept for the record of the search: the clusters in `Reads`, the cells no unit could
   * enter in `Shut`.
   */
  class PathCapProof
  {
  public:
    [[nodiscard]] static bool IsWholeMapClean(
      const scfa::HaStar::ClusterMap& map
    ) noexcept
    {
      for (std::uint32_t level = map.mNumLevels; level >= 1u; --level) { // the top level has the fewest words
        const scfa::BitArray2D& bits = map.mCheckLevels[level];
        for (int word = 0; word < bits.size; ++word) {
          if (bits.ptr[word] != 0) {
            return false;
          }
        }
      }
      return true;
    }

    /**
     * Forgets the last search.
     */
    void Begin() noexcept
    {
      mReads.clear();
      mShut.clear();
      mWork.clear();
    }

    [[nodiscard]] std::span<const std::uint32_t> Reads() const noexcept
    {
      return mReads;
    }
    [[nodiscard]] std::span<const SOCellPos> Shut() const noexcept
    {
      return mShut;
    }

    /**
     * Whether a search for `goal` can't be offered a cell with an estimate under `closest`, nor a goal cell. `finder`
     * answers as `CAiPathFinder` does, `bounds` is its `SearchBounds`.
     */
    template <class TFinder, class TBounds>
    [[nodiscard]] bool NothingCloser(
      const scfa::HaStar::ClusterMap& map,
      const TFinder& finder,
      const TBounds& bounds,
      const scfa::Rect2i& goal,
      const float closest
    )
    {
      // An estimate is at least 1.01 times the longer of the two distances to the goal.
      constexpr float kFarthest = 4096.0f;
      if (!(closest >= 0.0f && closest < kFarthest) || goal.x0 >= goal.x1 || goal.z0 >= goal.z1) {
        return false;
      }
      const std::int64_t reach = static_cast<std::int64_t>(closest / 1.01f) + 1;
      const std::int64_t width = goal.x1 - std::int64_t{goal.x0} + 2 * reach;
      const std::int64_t height = goal.z1 - std::int64_t{goal.z0} + 2 * reach;
      if (width > kMostCells || height > kMostCells || width * height > kMostCells) {
        return false;
      }
      const int x0 = goal.x0 - static_cast<int>(reach);
      const int z0 = goal.z0 - static_cast<int>(reach);
      const int x1 = goal.x1 + static_cast<int>(reach);
      const int z1 = goal.z1 + static_cast<int>(reach);
      if (x0 < -kMostCells || z0 < -kMostCells || x1 > INT16_MAX || z1 > INT16_MAX) {
        return false;
      }
      const auto matters = [&](const SOCellPos& cell) {
        return (finder.SearchHeuristic(cell) < closest || finder.SearchIsGoalCell(cell)) && bounds.Admits(cell);
      };

      // Cluster edges lead to the nodes of clusters, whoever stands on them. A cluster's last cells are also the first
      // ones of the next cluster: `reach` is a cell more than needed, so both are looked at.
      for (int level = 1; level <= static_cast<int>(map.mNumLevels); ++level) {
        const scfa::HaStar::Subcluster& clusters = map.mLevels[level];
        const int shift = scfa::HaStar::sClusterSizeLog2[level];
        const int lastX = std::min((x1 - 1) >> shift, clusters.mWidth - 1);
        const int lastZ = std::min((z1 - 1) >> shift, clusters.mHeight - 1);
        for (int clusterZ = std::max(z0 >> shift, 0); clusterZ <= lastZ; ++clusterZ) {
          for (int clusterX = std::max(x0 >> shift, 0); clusterX <= lastX; ++clusterX) {
            const int index = clusterX + clusterZ * clusters.mWidth;
            mReads.push_back(PackClusterRead(level, index));
            const scfa::HaStar::Cluster::Data* const data = clusters.mArray[index].mData;
            const std::uint32_t count = data != nullptr ? data->mNodeCount : 0u;
            for (std::uint32_t node = 0; node < count; ++node) {
              if (matters(NodeCell(*data, node, clusterX << shift, clusterZ << shift))) {
                return false;
              }
            }
          }
        }
      }

      // Steps from cell to cell lead to what the unit can enter where the search goes cell by cell.
      for (int z = z0; z < z1; ++z) {
        for (int x = x0; x < x1; ++x) {
          const SOCellPos cell{static_cast<std::int16_t>(x), static_cast<std::int16_t>(z)};
          if (!matters(cell)) {
            continue;
          }
          if (x < 0 || z < 0 || x >= map.mWidth || z >= map.mHeight) {
            return false; // off the map: not worth asking
          }
          if (!finder.SearchWantsRect(map.ClusterRect(x, z, 1u))) {
            continue;
          }
          if (finder.CanTraverseCell(cell)) {
            return false;
          }
          mShut.push_back(cell);
        }
      }
      return true;
    }

    /**
     * An open cell of the search, for the next `OpensAnother`. False for a goal cell, which the search would end at: it
     * may have been offered before a unit came to stand there.
     */
    template <class TFinder>
    [[nodiscard]] bool StartFrom(
      const TFinder& finder,
      const SOCellPos& cell
    )
    {
      if (finder.SearchIsGoalCell(cell)) {
        return false;
      }
      mWork.push_back(cell);
      return true;
    }

    /**
     * How many cells the search doesn't know (`known(cell)`) and is sure to open when it runs on from the cells given,
     * counted up to `enough`: the ends of cluster edges, without the steps from cell to cell.
     */
    template <class TFinder, class TBounds, class TKnown>
    [[nodiscard]] int OpensAnother(
      const scfa::HaStar::ClusterMap& map,
      const TFinder& finder,
      const TBounds& bounds,
      const int enough,
      TKnown&& known
    )
    {
      mSeen.Clear();
      mWalked.Clear();
      mWalkedNodes.clear();
      const int top = static_cast<int>(map.mNumLevels);
      int found = 0;

      // The last one first: that leaves the part the search knows soonest.
      while (!mWork.empty() && found < enough) {
        const SOCellPos cell = mWork.back();
        mWork.pop_back();
        const int x = static_cast<std::uint16_t>(cell.x);
        const int z = static_cast<std::uint16_t>(cell.z);
        if (finder.SearchWantsRect(map.ClusterRect(x, z, 0u))) {
          continue; // the search goes on cell by cell from here
        }
        for (int level = top; level >= 1; --level) {
          const int inside = scfa::HaStar::sClusterSize[level] - 1;
          if ((x & inside) != 0 && (z & inside) != 0) {
            continue;
          }
          const scfa::Rect2i around = map.ClusterIndexRect(x, z, static_cast<std::uint8_t>(level));
          for (int clusterX = around.x0; clusterX < around.x1; ++clusterX) {
            for (int clusterZ = around.z0; clusterZ < around.z1; ++clusterZ) {
              found += WalkCluster(map, finder, bounds, level, clusterX, clusterZ, x, z, known);
            }
          }
          if (!finder.SearchWantsRect(map.ClusterRect(x, z, static_cast<std::uint8_t>(level)))) {
            break;
          }
        }
      }
      return std::min(found, enough);
    }

  private:
    static constexpr int kMostCells = 4096;

    [[nodiscard]] static SOCellPos NodeCell(
      const scfa::HaStar::Cluster::Data& data,
      const std::uint32_t node,
      const int originX,
      const int originZ
    ) noexcept
    {
      return {
        static_cast<std::int16_t>(originX + data.mNodes[node].x),
        static_cast<std::int16_t>(originZ + data.mNodes[node].z)
      };
    }

    /**
     * The edges of one cluster from the node at `(x, z)`, if it has one there: how many new cells they lead to.
     */
    template <class TFinder, class TBounds, class TKnown>
    [[nodiscard]] int WalkCluster(
      const scfa::HaStar::ClusterMap& map,
      const TFinder& finder,
      const TBounds& bounds,
      const int level,
      const int clusterX,
      const int clusterZ,
      const int x,
      const int z,
      TKnown&& known
    )
    {
      using scfa::HaStar::Cluster;
      const scfa::HaStar::Subcluster& clusters = map.mLevels[level];
      const int index = clusterX + clusterZ * clusters.mWidth;
      const Cluster::Data* const data = clusters.mArray[index].mData;
      const std::uint32_t count = data != nullptr ? data->mNodeCount : 0u;
      const int originX = clusterX << scfa::HaStar::sClusterSizeLog2[level];
      const int originZ = clusterZ << scfa::HaStar::sClusterSizeLog2[level];

      const std::uint32_t read = PackClusterRead(level, index);
      std::size_t walked; // where this cluster's nodes stand in mWalkedNodes
      if (const std::uint32_t* const at = mWalked.Find(read); at != nullptr) {
        walked = *at;
      } else {
        mReads.push_back(read);
        walked = mWalkedNodes.size();
        (void)mWalked.Insert(read, static_cast<std::uint32_t>(walked));
        mWalkedNodes.resize(walked + count, 0u);
      }

      std::uint32_t from = 0;
      while (from < count &&
             (data->mNodes[from].x != static_cast<std::uint8_t>(x - originX) ||
              data->mNodes[from].z != static_cast<std::uint8_t>(z - originZ))) {
        ++from;
      }
      if (from == count || mWalkedNodes[walked + from] != 0u) {
        return 0;
      }
      mWalkedNodes[walked + from] = 1u;

      int found = 0;
      const Cluster::Edge* const edges = data->Edges();
      for (std::uint32_t to = 0; to < count; ++to) {
        if (to == from || edges[Cluster::EdgeIndex(from, to)].cost < 0) {
          continue;
        }
        // Its own walk in here would only find what this one does, or less: left out.
        mWalkedNodes[walked + to] = 1u;
        const SOCellPos cell = NodeCell(*data, to, originX, originZ);
        const std::uint32_t key = PackCellKey(cell);
        if (mSeen.Find(key) != nullptr) {
          continue;
        }
        if (
          level != static_cast<int>(map.mNumLevels) &&
          !finder.SearchWantsRect(map.ClusterRect(
            static_cast<std::uint16_t>(cell.x), static_cast<std::uint16_t>(cell.z), static_cast<std::uint8_t>(level + 1)
          ))
        ) {
          continue; // the edge of a higher level may still lead there
        }
        if (!bounds.Admits(cell)) {
          continue;
        }
        (void)mSeen.Insert(key, true);
        if (!known(cell)) {
          ++found;
          mWork.push_back(cell);
        }
      }
      return found;
    }

    std::vector<std::uint32_t> mReads;
    std::vector<SOCellPos> mShut;
    std::vector<SOCellPos> mWork;
    scfa::core::FlatGenerationMap<bool> mSeen;            // cells an edge led to
    scfa::core::FlatGenerationMap<std::uint32_t> mWalked; // a cluster read: where its nodes start in the list below
    std::vector<std::uint8_t> mWalkedNodes;               // 1 once a node's edges need no look
  };
} // namespace moho
