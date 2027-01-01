// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_RangeOnePass`): the range rings of a frame sorted into a grid over the
// ground in view, for a shader that asks each pixel's ground point which ring it lies on (RangeFieldRenderer.h).
//
// A ring group is one RenderRingBatch: one colour, and rings whose shapes merge. A point has the group's colour where
// it is on some ring's edge band and inside no ring's fill. So a cell inside one ring's fill needs nothing of that
// group, a cell no edge band touches needs nothing either, and only cells along the merged outline list rings. A
// ring is the original's 45-sided polygon, corners on the circle.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "moho/misc/RangeExtractor.h"
#include "moho/render/ScreenCover.h"

namespace moho
{
  /**
   * One ring as the shader reads it (RangeFieldShader.h `Ring`): intervals of distance, each low to high.
   */
  struct RangeFieldRing
  {
    float centerX = 0.0f;
    float centerZ = 0.0f;
    float fill[2] = {};  ///< inside this the group's edges don't show
    float edges[4] = {}; ///< the inner and the outer edge band; empty when low equals high
  };
  static_assert(sizeof(RangeFieldRing) == 32, "RangeFieldRing is read as Ring");

  /**
   * The rectangle of ground the grid covers.
   */
  struct RangeFieldBounds
  {
    float minX = 0.0f;
    float minZ = 0.0f;
    float maxX = 0.0f;
    float maxZ = 0.0f;
  };

  class RangeField
  {
  public:
    static constexpr std::uint32_t kMaxCellsAcross = 128u;
    /**
     * cos(pi / 45): how far a side's middle is from the centre, for corners at 1.
     */
    static constexpr float kApothem = 0.99756405f;
    /**
     * An entry of the cell lists: the ring's index below, the group's above.
     */
    static constexpr std::uint32_t kRingBits = 20u;
    static constexpr std::uint32_t kMaxGroups = 1u << (32u - kRingBits);

    void Begin();

    /**
     * Adds a group: `fills` one per ring and `edges` two per ring, as BuildRingPayloadBuffers makes them. `keepShape`:
     * the next group's rings show only outside this one's (the original kept its shape in the stencil).
     */
    void AddGroup(
      std::span<const SRangeExtractionPayload> fills,
      std::span<const SRangeExtractionPayload> edges,
      const float color[4],
      bool keepShape
    );

    /**
     * The next group doesn't come: forget the kept shape.
     */
    void DropKeptShape() noexcept
    {
      mKept.clear();
    }

    /**
     * How many of the rings added reach into `bounds`; those of a kept shape count once.
     */
    [[nodiscard]] std::size_t RingsNear(const RangeFieldBounds& bounds) const;

    /**
     * Whether the edge band of any ring added may show in `bounds`: false off to the side and deep inside every ring.
     */
    [[nodiscard]] bool AnyEdgeIn(const RangeFieldBounds& bounds) const;

    /**
     * Adds to `cover` every ring that has an edge band, as a volume from `lowest` to `highest`.
     */
    void CoverEdges(ScreenCover& cover, float lowest, float highest) const;

    /**
     * Sorts what was added into cells over `bounds`. False when there is nothing to draw there or too much to index.
     */
    [[nodiscard]] bool Build(const RangeFieldBounds& bounds);

    /**
     * The color of the ring at a ground point, as the shader finds it; -1 for none, else the group's index.
     */
    [[nodiscard]] int GroupAt(float x, float z) const;

    /**
     * The original's rule over every ring, without the grid (the check of GroupAt).
     */
    [[nodiscard]] int GroupAtDirect(float x, float z) const;

    [[nodiscard]] const std::vector<RangeFieldRing>& Rings() const noexcept
    {
      return mRings;
    }
    /**
     * Cells + 1 offsets into the entries behind them, then the entries; within a cell the last group comes first.
     */
    [[nodiscard]] const std::vector<std::uint32_t>& Cells() const noexcept
    {
      return mCells;
    }
    [[nodiscard]] std::uint32_t CellsAcross() const noexcept
    {
      return mAcross;
    }
    [[nodiscard]] std::uint32_t CellsDown() const noexcept
    {
      return mDown;
    }
    [[nodiscard]] float CellSize() const noexcept
    {
      return mCellSize;
    }
    [[nodiscard]] const RangeFieldBounds& Bounds() const noexcept
    {
      return mBounds;
    }
    [[nodiscard]] std::size_t GroupCount() const noexcept
    {
      return mGroups.size();
    }
    [[nodiscard]] const float* GroupColor(
      const std::size_t group
    ) const noexcept
    {
      return mGroups[group].color;
    }

  private:
    struct Group
    {
      std::uint32_t first = 0u;
      std::uint32_t count = 0u;
      float color[4] = {};
    };
    struct Entry
    {
      std::uint32_t cell;
      std::uint32_t value;
    };

    void BinGroup(std::uint32_t group);

    std::vector<RangeFieldRing> mRings;
    std::vector<Group> mGroups;
    std::vector<RangeFieldRing> mKept; // the last group's shapes, as fills
    std::vector<std::uint32_t> mCells;
    std::vector<Entry> mEntries;
    std::vector<Entry> mCandidates;   // one group's
    std::vector<std::int32_t> mCover; // one group's fills, as run starts and ends along each row; zero between groups
    std::vector<std::uint32_t> mEdgeStamp; // the last group (+ 1) with an edge band in the cell
    RangeFieldBounds mBounds;
    std::uint32_t mAcross = 0u;
    std::uint32_t mDown = 0u;
    float mCellSize = 1.0f;
  };
} // namespace moho
