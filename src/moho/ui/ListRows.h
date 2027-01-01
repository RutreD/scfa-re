// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1413): which row of a list is at a place. The list's background under the
// mouse, its click and its text all follow this one answer. No control, font or system header.

#include <cmath>
#include <cstdint>

namespace moho
{
  /**
   * The rows of a list as they are drawn. Each is `spacing` below the one before; its picture is `height` high, and
   * what is left of the spacing is a gap that belongs to no row.
   */
  struct ListRows
  {
    float height = 0.0f;
    float spacing = 0.0f;
    std::int32_t first = 0; ///< the row at the top
    std::int32_t shown = 0; ///< the rows that are drawn
  };

  /**
   * No row.
   */
  inline constexpr std::int32_t kNoRow = -1;

  /**
   * @brief The drawn row at a place, or kNoRow: above the list, in a gap, or behind the last row.
   *
   * @param fromTop The place below the list's top edge, in the unit of the rows' heights. Any number: a place comes
   * from the system and can lie outside the list.
   */
  [[nodiscard]] inline std::int32_t RowAt(
    const ListRows& rows,
    const float fromTop
  ) noexcept
  {
    if (!(fromTop >= 0.0f) || !(rows.spacing > 0.0f)) {
      return kNoRow;
    }
    const float below = std::floor(fromTop / rows.spacing);
    if (!(below < static_cast<float>(rows.shown)) || !(fromTop - below * rows.spacing < rows.height)) {
      return kNoRow;
    }
    return rows.first + static_cast<std::int32_t>(below);
  }

  /**
   * How far a row's top edge is below the list's.
   */
  [[nodiscard]] constexpr float RowTop(
    const ListRows& rows,
    const std::int32_t row
  ) noexcept
  {
    return static_cast<float>(row - rows.first) * rows.spacing;
  }
} // namespace moho
