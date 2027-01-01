// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see RangeField.h.

#include "moho/render/RangeField.h"

#include <algorithm>
#include <cmath>

namespace moho
{
  namespace
  {
    constexpr float kSegmentAngle = 0.13962634f; // 2 pi / 45

    void Order(
      const SRangeExtractionPayload& payload,
      float* const out
    )
    {
      // a band thicker than its ring turns inside out and still covers what lies between its radii
      const float a = std::fabs(payload.innerRadius);
      const float b = std::fabs(payload.outerRadius);
      out[0] = std::min(a, b);
      out[1] = std::max(a, b);
    }

    [[nodiscard]] float Reach(
      const RangeFieldRing& ring
    )
    {
      return std::max({ring.fill[1], ring.edges[1], ring.edges[3]});
    }

    /**
     * Nearer to the centre than this, nothing of the ring is there.
     */
    [[nodiscard]] float Innermost(
      const RangeFieldRing& ring
    )
    {
      float nearest = Reach(ring);
      for (const float* const interval : {ring.fill, ring.edges, ring.edges + 2}) {
        if (interval[1] > interval[0]) {
          nearest = std::min(nearest, interval[0]);
        }
      }
      return nearest;
    }

    /**
     * The point's distance on the scale of the polygon's corner radius: the radius of the 45-gon it lies on.
     */
    [[nodiscard]] float PolygonDistance(
      const float x,
      const float z
    )
    {
      const float angle = std::atan2(z, x);
      const float middle = (std::floor(angle / kSegmentAngle) + 0.5f) * kSegmentAngle;
      return (x * std::cos(middle) + z * std::sin(middle)) / RangeField::kApothem;
    }

    [[nodiscard]] bool Within(
      const float distance,
      const float* const interval
    )
    {
      return distance >= interval[0] && distance < interval[1];
    }
  } // namespace

  void RangeField::Begin()
  {
    mRings.clear();
    mGroups.clear();
    mKept.clear();
    mAcross = 0u;
    mDown = 0u;
  }

  void RangeField::AddGroup(
    const std::span<const SRangeExtractionPayload> fills,
    const std::span<const SRangeExtractionPayload> edges,
    const float color[4],
    const bool keepShape
  )
  {
    Group group{};
    group.first = static_cast<std::uint32_t>(mRings.size());
    std::copy_n(color, 4, group.color);
    mRings.insert(mRings.end(), mKept.begin(), mKept.end());
    mKept.clear();
    for (std::size_t i = 0; i < fills.size(); ++i) {
      RangeFieldRing ring{};
      ring.centerX = fills[i].centerX;
      ring.centerZ = fills[i].centerZ;
      Order(fills[i], ring.fill);
      if (i * 2u + 1u < edges.size()) {
        Order(edges[i * 2u], ring.edges);
        Order(edges[i * 2u + 1u], ring.edges + 2);
      }
      mRings.push_back(ring);
      if (keepShape) {
        RangeFieldRing shape = ring;
        shape.fill[0] = std::min({ring.fill[0], ring.edges[0], ring.edges[2]});
        shape.fill[1] = Reach(ring);
        std::fill(std::begin(shape.edges), std::end(shape.edges), 0.0f);
        mKept.push_back(shape);
      }
    }
    group.count = static_cast<std::uint32_t>(mRings.size()) - group.first;
    mGroups.push_back(group);
  }

  std::size_t RangeField::RingsNear(
    const RangeFieldBounds& bounds
  ) const
  {
    std::size_t count = 0u;
    for (const RangeFieldRing& ring : mRings) {
      const float reach = Reach(ring);
      const bool drawn = ring.edges[1] > ring.edges[0] || ring.edges[3] > ring.edges[2];
      count += drawn && ring.centerX + reach >= bounds.minX && ring.centerX - reach <= bounds.maxX &&
          ring.centerZ + reach >= bounds.minZ && ring.centerZ - reach <= bounds.maxZ
        ? 1u
        : 0u;
    }
    return count;
  }

  bool RangeField::AnyEdgeIn(
    const RangeFieldBounds& bounds
  ) const
  {
    return std::ranges::any_of(mRings, [&bounds](const RangeFieldRing& ring) {
      const float beforeX = bounds.minX - ring.centerX;
      const float pastX = bounds.maxX - ring.centerX;
      const float beforeZ = bounds.minZ - ring.centerZ;
      const float pastZ = bounds.maxZ - ring.centerZ;
      const float nearest = std::hypot(std::max({beforeX, -pastX, 0.0f}), std::max({beforeZ, -pastZ, 0.0f}));
      const float farthest = std::hypot(std::max(-beforeX, pastX), std::max(-beforeZ, pastZ));
      for (const float* const edge : {ring.edges, ring.edges + 2}) {
        const bool underFill = edge[0] >= ring.fill[0] && edge[1] <= ring.fill[1];
        if (edge[1] > edge[0] && !underFill && nearest <= edge[1] && farthest >= edge[0] * kApothem) {
          return true;
        }
      }
      return false;
    });
  }

  void RangeField::CoverEdges(
    ScreenCover& cover,
    const float lowest,
    const float highest
  ) const
  {
    for (const RangeFieldRing& ring : mRings) {
      if (cover.IsWholeView()) {
        return;
      }
      if (ring.edges[1] > ring.edges[0] || ring.edges[3] > ring.edges[2]) {
        const float reach = Reach(ring);
        const float low[3] = {ring.centerX - reach, lowest, ring.centerZ - reach};
        const float high[3] = {ring.centerX + reach, highest, ring.centerZ + reach};
        cover.AddBox(low, high);
      }
    }
  }

  bool RangeField::Build(
    const RangeFieldBounds& bounds
  )
  {
    const float width = bounds.maxX - bounds.minX;
    const float depth = bounds.maxZ - bounds.minZ;
    if (
      mRings.empty() || !(width > 0.0f) || !(depth > 0.0f) || !std::isfinite(width) || !std::isfinite(depth) ||
      mRings.size() >= (std::size_t{1} << kRingBits) || mGroups.size() >= kMaxGroups
    ) {
      return false;
    }
    mBounds = bounds;
    // a little over the exact share, so the last cell holds the far edge
    mCellSize = std::max(width, depth) / static_cast<float>(kMaxCellsAcross) * 1.0001f;
    mAcross = std::clamp(static_cast<std::uint32_t>(std::ceil(width / mCellSize)), 1u, kMaxCellsAcross);
    mDown = std::clamp(static_cast<std::uint32_t>(std::ceil(depth / mCellSize)), 1u, kMaxCellsAcross);
    const std::size_t cellCount = static_cast<std::size_t>(mAcross) * mDown;
    mEntries.clear();
    mEdgeStamp.assign(cellCount, 0u);
    mCover.assign((static_cast<std::size_t>(mAcross) + 1u) * mDown, 0);
    for (std::uint32_t group = static_cast<std::uint32_t>(mGroups.size()); group-- > 0u;) {
      BinGroup(group);
    }
    if (mEntries.empty()) {
      return false;
    }
    // counting sort by cell, which keeps the groups' order
    mCells.assign(cellCount + 1u + mEntries.size(), 0u);
    for (const Entry& entry : mEntries) {
      ++mCells[entry.cell + 1u];
    }
    for (std::size_t cell = 1u; cell <= cellCount; ++cell) {
      mCells[cell] += mCells[cell - 1u];
    }
    static std::vector<std::uint32_t> sNext; // the interface draws on one thread
    sNext.assign(mCells.begin(), mCells.begin() + static_cast<std::ptrdiff_t>(cellCount));
    for (const Entry& entry : mEntries) {
      mCells[cellCount + 1u + sNext[entry.cell]++] = entry.value;
    }
    return true;
  }

  void RangeField::BinGroup(
    const std::uint32_t groupIndex
  )
  {
    const Group& group = mGroups[groupIndex];
    mCandidates.clear();
    std::int32_t coverRowFrom = static_cast<std::int32_t>(mDown); // the rows of mCover this group wrote
    std::int32_t coverRowTo = -1;
    const std::uint32_t stamp = groupIndex + 1u;
    const auto across = static_cast<std::int32_t>(mAcross);
    const auto down = static_cast<std::int32_t>(mDown);
    const float cell = mCellSize;
    // Rounding must not call a cell covered that isn't, nor miss one a band touches.
    const float slack = cell * 1.0e-3f + 1.0e-3f;
    bool anyEdge = false;

    for (std::uint32_t index = group.first; index < group.first + group.count; ++index) {
      const RangeFieldRing& ring = mRings[index];
      const float reach = Reach(ring) + slack;
      const float x = ring.centerX - mBounds.minX;
      const float z = ring.centerZ - mBounds.minZ;
      const std::int32_t firstRow = std::max(static_cast<std::int32_t>(std::floor((z - reach) / cell)), 0);
      const std::int32_t lastRow = std::min(static_cast<std::int32_t>(std::floor((z + reach) / cell)), down - 1);
      const float hole = Innermost(ring) * kApothem - slack;
      const float coverOuter = ring.fill[1] * kApothem - slack; // the circle inside the fill's polygon
      const float coverInner = ring.fill[0] + slack;            // the circle around its hole's
      for (std::int32_t row = firstRow; row <= lastRow; ++row) {
        const float top = static_cast<float>(row) * cell - z;
        const float bottom = top + cell;
        const float nearZ = (top > 0.0f) ? top : ((bottom < 0.0f) ? -bottom : 0.0f);
        const float farZ = std::max(std::fabs(top), std::fabs(bottom));
        if (nearZ >= reach) {
          continue;
        }
        const auto column = [&](const float at) {
          return static_cast<std::int32_t>(std::floor((x + at) / cell));
        };
        const float half = std::sqrt(reach * reach - nearZ * nearZ);
        const std::int32_t from = std::max(column(-half), 0);
        const std::int32_t to = std::min(column(half), across - 1);
        // columns whose whole cell is within `radius`: [begin, end)
        const auto inside = [&](const float radius, std::int32_t& begin, std::int32_t& end) {
          begin = end = 0;
          if (radius > farZ) {
            const float span = std::sqrt(radius * radius - farZ * farZ);
            begin = static_cast<std::int32_t>(std::ceil((x - span) / cell));
            end = static_cast<std::int32_t>(std::floor((x + span) / cell));
            begin = std::clamp(begin, 0, across);
            end = std::clamp(end, begin, across);
          }
        };
        std::int32_t coverFrom = 0;
        std::int32_t coverTo = 0;
        inside(coverOuter, coverFrom, coverTo);
        std::int32_t gapFrom = coverTo; // the part of it the fill's hole touches
        std::int32_t gapTo = coverTo;
        if (coverTo > coverFrom && ring.fill[0] > 0.0f && coverInner > nearZ) {
          const float span = std::sqrt(coverInner * coverInner - nearZ * nearZ);
          gapFrom = std::clamp(column(-span), coverFrom, coverTo);
          gapTo = std::clamp(column(span) + 1, gapFrom, coverTo);
        }
        std::int32_t* const cover = mCover.data() + static_cast<std::size_t>(row) * (mAcross + 1u);
        if (coverTo > coverFrom) {
          coverRowFrom = std::min(coverRowFrom, row);
          coverRowTo = std::max(coverRowTo, row);
        }
        if (gapFrom > coverFrom) {
          ++cover[coverFrom];
          --cover[gapFrom];
        }
        if (coverTo > gapTo) {
          ++cover[gapTo];
          --cover[coverTo];
        }
        std::int32_t holeFrom = 0;
        std::int32_t holeTo = 0;
        inside(hole, holeFrom, holeTo);

        for (std::int32_t at = from; at <= to; ++at) {
          if (at >= coverFrom && at < gapFrom) {
            at = gapFrom - 1;
            continue;
          }
          if (at >= gapTo && at < coverTo) {
            at = coverTo - 1;
            continue;
          }
          if (at >= holeFrom && at < holeTo) {
            at = holeTo - 1;
            continue;
          }
          const float left = static_cast<float>(at) * cell - x;
          const float right = left + cell;
          const float nearX = (left > 0.0f) ? left : ((right < 0.0f) ? -right : 0.0f);
          const float farX = std::max(std::fabs(left), std::fabs(right));
          const float nearest = std::sqrt(nearX * nearX + nearZ * nearZ) - slack;
          const float farthest = std::sqrt(farX * farX + farZ * farZ) / kApothem + slack;
          const auto touches = [&](const float* const interval) {
            return interval[1] > interval[0] && nearest < interval[1] && farthest >= interval[0];
          };
          const bool edge = touches(ring.edges) || touches(ring.edges + 2);
          if (!edge && !touches(ring.fill)) {
            continue;
          }
          const auto cellIndex = static_cast<std::uint32_t>(row) * mAcross + static_cast<std::uint32_t>(at);
          if (edge) {
            mEdgeStamp[cellIndex] = stamp;
            anyEdge = true;
          }
          mCandidates.push_back(Entry{cellIndex, (groupIndex << kRingBits) | index});
        }
      }
    }
    for (std::int32_t row = coverRowFrom; anyEdge && row <= coverRowTo; ++row) {
      std::int32_t* const cover = mCover.data() + static_cast<std::size_t>(row) * (mAcross + 1u);
      std::int32_t depth = 0;
      for (std::uint32_t at = 0u; at < mAcross; ++at) {
        depth += cover[at];
        cover[at] = depth;
      }
    }
    if (anyEdge) {
      for (const Entry& entry : mCandidates) {
        const std::uint32_t row = entry.cell / mAcross;
        if (mEdgeStamp[entry.cell] == stamp && mCover[entry.cell + row] == 0) {
          mEntries.push_back(entry);
        }
      }
    }
    // empty again for the next group
    if (coverRowTo >= coverRowFrom) {
      const auto width = static_cast<std::ptrdiff_t>(mAcross) + 1;
      std::fill(mCover.begin() + coverRowFrom * width, mCover.begin() + (coverRowTo + 1) * width, 0);
    }
  }

  int RangeField::GroupAt(
    const float x,
    const float z
  ) const
  {
    if (mAcross == 0u) {
      return -1;
    }
    const float across = (x - mBounds.minX) / mCellSize;
    const float down = (z - mBounds.minZ) / mCellSize;
    if (across < 0.0f || down < 0.0f || across >= static_cast<float>(mAcross) || down >= static_cast<float>(mDown)) {
      return -1;
    }
    const std::uint32_t cell = static_cast<std::uint32_t>(down) * mAcross + static_cast<std::uint32_t>(across);
    const std::uint32_t base = mAcross * mDown + 1u;
    std::uint32_t group = ~0u;
    bool edge = false;
    bool fill = false;
    for (std::uint32_t at = mCells[cell]; at < mCells[cell + 1u]; ++at) {
      const std::uint32_t entry = mCells[base + at];
      if ((entry >> kRingBits) != group) {
        if (edge && !fill) {
          break;
        }
        group = entry >> kRingBits;
        edge = fill = false;
      }
      const RangeFieldRing& ring = mRings[entry & ((1u << kRingBits) - 1u)];
      const float distance = PolygonDistance(x - ring.centerX, z - ring.centerZ);
      fill = fill || Within(distance, ring.fill);
      edge = edge || Within(distance, ring.edges) || Within(distance, ring.edges + 2);
    }
    return edge && !fill ? static_cast<int>(group) : -1;
  }

  int RangeField::GroupAtDirect(
    const float x,
    const float z
  ) const
  {
    for (std::size_t group = mGroups.size(); group-- > 0u;) {
      bool edge = false;
      bool fill = false;
      for (std::uint32_t index = mGroups[group].first; index < mGroups[group].first + mGroups[group].count; ++index) {
        const RangeFieldRing& ring = mRings[index];
        const float distance = PolygonDistance(x - ring.centerX, z - ring.centerZ);
        fill = fill || Within(distance, ring.fill);
        edge = edge || Within(distance, ring.edges) || Within(distance, ring.edges + 2);
      }
      if (edge && !fill) {
        return static_cast<int>(group);
      }
    }
    return -1;
  }
} // namespace moho
