// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "moho/math/Simd.h"
#include "scfa/core/algorithms/Cluster.h"
#include "scfa/core/containers/FlatGenerationMap.h"

namespace moho
{
  /**
   * Added in our engine implementation (`sim_PathSkipReached`): what one pass of a path search knows about the nodes of
   * the clusters it walked, so that a walk leaves out the edges that can't change the search.
   *
   * Every node of a cluster has an edge to nearly every other one, and each node the search expands offered them all
   * again. The search ignores an edge to a closed node, and one to an open node that doesn't make it cheaper. Costs of
   * nodes only fall while a query runs and a closed node stays closed, so an edge that costs no less than an offer
   * already made to its node is one the search would ignore, whatever happened since.
   *
   * The values only hold while the clusters, the traveler and the search stay as they are: `Clear` at both ends of a
   * pass, also when an expansion was cut short after it made offers the search then dropped. A cluster that comes back
   * with another number of nodes starts afresh, which only means more offers.
   */
  class PathReachedNodes
  {
  public:
    /**
     * The nodes of one walked cluster, in arrays padded to whole groups of four.
     */
    struct Nodes
    {
      float* mReached; // cost the node was offered at, +inf before that, -inf once no edge to it can matter
      const float* mX;
      const float* mZ;
      std::uint32_t mPadded;
    };

    void Clear() noexcept
    {
      mIndex.Clear();
      mUsed = 0;
    }

    /**
     * The nodes of the cluster `key` names, whose data is `data`; the arrays are valid until the next call.
     */
    [[nodiscard]] Nodes NodesOf(
      const std::uint32_t key,
      const scfa::HaStar::Cluster::Data& data
    )
    {
      const std::uint32_t padded = (static_cast<std::uint32_t>(data.mNodeCount) + 3u) & ~3u;
      Block* const known = mIndex.Find(key);
      std::size_t first;
      if (known != nullptr && known->mNodeCount == data.mNodeCount) {
        first = known->mFirst;
      } else {
        first = mUsed;
        mUsed += 3uz * padded;
        if (mUsed > mValues.size()) {
          mValues.resize(std::max(mUsed, 2 * mValues.size()));
        }
        const Block block{first, data.mNodeCount};
        if (known != nullptr) {
          *known = block;
        } else {
          (void)mIndex.Insert(key, block);
        }
        float* const values = mValues.data() + first;
        for (std::uint32_t node = 0; node < padded; ++node) {
          const bool real = node < data.mNodeCount;
          values[node] = real ? kNotReached : kNeverMatters;
          values[padded + node] = real ? static_cast<float>(data.mNodes[node].x) : 0.0f;
          values[2 * padded + node] = real ? static_cast<float>(data.mNodes[node].z) : 0.0f;
        }
      }
      float* const values = mValues.data() + first;
      return {values, values + padded, values + 2 * padded, padded};
    }

    /**
     * `Cluster::NodeOctileDistance` from a node to the four nodes from `group` on, bit for bit.
     */
    [[nodiscard]] static moho::math::simd::Float4 StraightDistances(
      const Nodes& nodes,
      const std::uint32_t group,
      const moho::math::simd::Float4 fromX,
      const moho::math::simd::Float4 fromZ
    ) noexcept
    {
      namespace simd = moho::math::simd;
      const simd::Float4 dx = simd::Abs(simd::Sub(simd::Load4(nodes.mX + group), fromX));
      const simd::Float4 dz = simd::Abs(simd::Sub(simd::Load4(nodes.mZ + group), fromZ));
      return simd::Add(simd::Mul(simd::Min(dx, dz), simd::Splat(0.41421354f)), simd::Max(dx, dz));
    }

    /**
     * How many values the pass holds, and how many the memory kept from earlier passes has room for.
     */
    [[nodiscard]] std::size_t UsedValues() const noexcept
    {
      return mUsed;
    }
    [[nodiscard]] std::size_t RoomForValues() const noexcept
    {
      return mValues.size();
    }

    /**
     * Offers the edges of node `from`, which the search reached at `cost` and is closing, that may change the search,
     * in node order: `offer(to, edgeCost)`. `wanted(to)` is the traveler's own filter, whose answer holds for the pass.
     */
    template <class TWanted, class TOffer>
    static void WalkEdges(
      const scfa::HaStar::Cluster::Data& data,
      const Nodes& nodes,
      const std::uint32_t from,
      const float cost,
      TWanted&& wanted,
      TOffer&& offer
    )
    {
      namespace simd = moho::math::simd;
      using scfa::HaStar::Cluster;

      nodes.mReached[from] = kNeverMatters;
      const Cluster::Edge* const edges = data.Edges();
      const simd::Float4 fromX = simd::Splat(nodes.mX[from]);
      const simd::Float4 fromZ = simd::Splat(nodes.mZ[from]);
      const simd::Float4 fromCost = simd::Splat(cost);

      for (std::uint32_t group = 0; group < nodes.mPadded; group += 4) {
        // An edge costs its straight distance times a factor of 1 or more, and rounding keeps the order, so no edge to
        // these four is cheaper than this.
        const simd::Float4 least = simd::Add(fromCost, StraightDistances(nodes, group, fromX, fromZ));

        auto open = static_cast<unsigned>(simd::SignBits(simd::CmpLt(least, simd::Load4(nodes.mReached + group))));
        for (; open != 0u; open &= open - 1u) {
          const std::uint32_t to = group + static_cast<std::uint32_t>(std::countr_zero(open));
          const int bucket = edges[Cluster::EdgeIndex(from, to)].cost;
          if (bucket < 0) {
            continue; // no way between the two inside the cluster
          }
          const float edgeCost = Cluster::DequantizeEdgeCost(bucket, Cluster::NodeOctileDistance(data, from, to));
          const float reached = cost + edgeCost;
          if (!(reached < nodes.mReached[to])) {
            continue;
          }
          if (!wanted(to)) {
            nodes.mReached[to] = kNeverMatters;
            continue;
          }
          nodes.mReached[to] = reached;
          offer(to, edgeCost);
        }
      }
    }

  private:
    static constexpr float kNotReached = std::numeric_limits<float>::infinity();
    static constexpr float kNeverMatters = -std::numeric_limits<float>::infinity();

    /**
     * Where a cluster's arrays start in mValues, and for how many nodes they were laid out.
     */
    struct Block
    {
      std::size_t mFirst = 0;
      std::uint32_t mNodeCount = 0;
    };

    scfa::core::FlatGenerationMap<Block> mIndex;
    std::vector<float> mValues;
    std::size_t mUsed = 0;
  };
} // namespace moho
