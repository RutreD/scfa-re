// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace moho
{
  /**
   * Grid-walk line state shared by the occupancy grid, the terrain influence
   * map and the path navigator.
   */
  struct GridTraversalLine
  {
    float x0;
    float z0;
    float x1;
    float z1;
    float dx;
    float dz;
    std::int32_t step;
    std::int32_t xEdge;
    std::int32_t zEdge;
    std::int32_t xMask;
    std::int32_t zMask;
  };

  /**
   * Initializes grid-walker line state from segment endpoints and step size. Each axis whose end lies before its start
   * is negated so the walk always runs in the increasing direction, and the flip is recorded in that axis' mask.
   */
  void InitGridTraversalLine(
    GridTraversalLine& line,
    std::int32_t step,
    float xEnd,
    float xStart,
    float zStart,
    float zEnd
  ) noexcept;

  /**
   * Steps the walker one cell along whichever axis the segment crosses first,
   * by comparing the two cross-multiplied edge metrics.
   */
  void AdvanceGridTraversalEdge(GridTraversalLine& line) noexcept;

  /**
   * Decodes the current signed cell coordinates from the masked edge state,
   * undoing the per-axis negation `InitGridTraversalLine` recorded.
   */
  void GetGridTraversalCell(const GridTraversalLine& line, std::int32_t& outX, std::int32_t& outZ) noexcept;

  /**
   * True once the walk has stepped past the segment end on either axis.
   */
  [[nodiscard]] bool IsGridTraversalBeyondEnd(const GridTraversalLine& line) noexcept;

  /**
   * Added in our engine implementation: whether an edge can get past the end `x1` or `z1` of a line. None gets past one
   * this far out, or past NaN: a walk that steps toward it only would never end.
   */
  [[nodiscard]] constexpr bool GridTraversalReaches(
    const float end
  ) noexcept
  {
    return end < 2147483648.0f;
  }
} // namespace moho
