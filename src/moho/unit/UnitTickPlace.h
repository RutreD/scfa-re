// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "legacy/math/X87Math.h"

namespace moho
{
  /**
   * Added in our engine implementation (sim_UnitTicksAhead): which ground changed, one bit for every four by four
   * units. A box takes every cell it touches, borders included, so two boxes that touch always share a cell. Boxes
   * that only come close may share one too, which costs an ordinary tick and nothing else.
   */
  class CPlaceStamps
  {
  public:
    /**
     * The cells of one box, first and last included. They count on beyond the table, which repeats in both
     * directions: ground off the map needs no case of its own.
     */
    struct SCells
    {
      std::int32_t mX0;
      std::int32_t mX1;
      std::int32_t mZ0;
      std::int32_t mZ1;
    };

    /**
     * The cells of a box; of one that is not finite, all.
     */
    [[nodiscard]] static SCells CellsOf(
      const float minX,
      const float maxX,
      const float minZ,
      const float maxZ
    ) noexcept
    {
      SCells cells;
      Side(minX, maxX, cells.mX0, cells.mX1);
      Side(minZ, maxZ, cells.mZ0, cells.mZ1);
      return cells;
    }

    void Clear() noexcept
    {
      std::memset(mWords, 0, sizeof(mWords));
    }

    void Stamp(
      const SCells& cells
    ) noexcept
    {
      for (std::int32_t z = cells.mZ0; z <= cells.mZ1; ++z) {
        for (std::int32_t x = cells.mX0; x <= cells.mX1; x = (x | 63) + 1) {
          mWords[WordOf(x, z)] |= BitsFrom(x, cells.mX1);
        }
      }
    }

    [[nodiscard]] bool IsStamped(
      const SCells& cells
    ) const noexcept
    {
      std::uint64_t found = 0u;
      for (std::int32_t z = cells.mZ0; z <= cells.mZ1; ++z) {
        for (std::int32_t x = cells.mX0; x <= cells.mX1; x = (x | 63) + 1) {
          found |= mWords[WordOf(x, z)] & BitsFrom(x, cells.mX1);
        }
      }
      return found != 0u;
    }

  private:
    static constexpr float kCell = 4.0f;
    static constexpr std::int32_t kSide = 256;
    static constexpr std::int32_t kRowWords = kSide / 64;

    static void Side(
      const float from,
      const float to,
      std::int32_t& first,
      std::int32_t& last
    ) noexcept
    {
      constexpr float kFar = 1.0e6f;
      first = 0;
      last = kSide - 1;
      if (std::abs(from) < kFar && std::abs(to) < kFar) { // false for a NaN
        const auto low = fa::TruncateToInt(std::floor(std::min(from, to) / kCell));
        const auto high = fa::TruncateToInt(std::floor(std::max(from, to) / kCell));
        if (high - low < kSide) {
          first = low;
          last = high;
        }
      }
    }

    [[nodiscard]] static std::size_t WordOf(
      const std::int32_t x,
      const std::int32_t z
    ) noexcept
    {
      return static_cast<std::size_t>((z & (kSide - 1)) * kRowWords + ((x >> 6) & (kRowWords - 1)));
    }

    /**
     * The bits of `x` to `last` in the word that holds `x`.
     */
    [[nodiscard]] static std::uint64_t BitsFrom(
      const std::int32_t x,
      const std::int32_t last
    ) noexcept
    {
      const std::int32_t end = std::min(x | 63, last);
      return (~std::uint64_t{0} >> (63 - (end - x))) << (x & 63);
    }

    alignas(64) std::uint64_t mWords[kSide * kRowWords]{};
  };
} // namespace moho
