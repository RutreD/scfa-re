// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace moho::water
{
  /**
   * Added in our engine implementation: the ground's heights as the water reads them to tell a unit from the bed
   * (ren_WaterUnitShapes). A large map keeps one height for several samples, the highest around it, so a slope never
   * stands over the kept heights. Ground that changes in a game is found a few rows a frame.
   */
  class BedHeights
  {
  public:
    static constexpr std::int32_t kMaxAcross = 1025;
    static constexpr std::int32_t kRowsAFrame = 32;

    [[nodiscard]] std::int32_t Across() const noexcept
    {
      return mAcross;
    }

    [[nodiscard]] std::int32_t Down() const noexcept
    {
      return mDown;
    }

    /**
     * Samples of the ground from one kept height to the next.
     */
    [[nodiscard]] std::int32_t Stride() const noexcept
    {
      return mStride;
    }

    /**
     * The kept heights row by row, in 1/128 units as the ground has them.
     */
    [[nodiscard]] const std::vector<std::uint16_t>& Kept() const noexcept
    {
      return mKept;
    }

    /**
     * Takes all of `ground`, `width` x `height` samples.
     */
    void Take(
      const std::uint16_t* const ground,
      const std::int32_t width,
      const std::int32_t height
    )
    {
      mWidth = width;
      mHeight = height;
      mStride = std::max(1, (std::max(width, height) + kMaxAcross - 1) / kMaxAcross);
      mAcross = (width + mStride - 1) / mStride;
      mDown = (height + mStride - 1) / mStride;
      mKept.assign(static_cast<std::size_t>(mAcross) * static_cast<std::size_t>(mDown), 0U);
      for (std::int32_t row = 0; row < mDown; ++row) {
        (void)TakeRow(ground, row);
      }
      mNextRow = mDown;
      mAgain = false;
      mChanged = false;
    }

    /**
     * Whether so much of `ground` differs that it is another map, which is taken at once.
     */
    [[nodiscard]] bool IsAnotherMap(
      const std::uint16_t* const ground,
      const std::int32_t width,
      const std::int32_t height
    ) const
    {
      if (mKept.empty() || width != mWidth || height != mHeight) {
        return true;
      }
      constexpr int kOneUnit = 128;
      int moved = 0;
      for (std::int32_t i = 0; i < 256; ++i) {
        const std::int32_t column = (mAcross - 1) * (i % 16) / 15;
        const std::int32_t row = (mDown - 1) * (i / 16) / 15;
        const int now = ground[At(column * mStride, row * mStride, width)];
        // the highest around the place is never under the place itself, so only ground that rose is sure to be new
        const int kept = mKept[At(column, row, mAcross)];
        moved += (mStride == 1 ? std::abs(now - kept) : now - kept) > kOneUnit ? 1 : 0;
      }
      return moved > 32;
    }

    /**
     * The ground changed somewhere: Look goes over all of it, once more if it is on its way already.
     */
    void GroundChanged() noexcept
    {
      if (mNextRow < mDown) {
        mAgain = true;
      } else {
        mNextRow = 0;
      }
    }

    /**
     * Goes on over the next `rows` rows. True when it is through and a kept height changed.
     */
    [[nodiscard]] bool Look(
      const std::uint16_t* const ground,
      const std::int32_t rows = kRowsAFrame
    )
    {
      if (mNextRow >= mDown) {
        return false;
      }
      for (std::int32_t i = 0; i < rows && mNextRow < mDown; ++i, ++mNextRow) {
        mChanged = TakeRow(ground, mNextRow) || mChanged;
      }
      if (mNextRow < mDown) {
        return false;
      }
      if (mAgain) {
        mAgain = false;
        mNextRow = 0;
      }
      const bool changed = mChanged;
      mChanged = false;
      return changed;
    }

  private:
    [[nodiscard]] static std::size_t At(
      const std::int32_t x,
      const std::int32_t z,
      const std::int32_t across
    ) noexcept
    {
      return static_cast<std::size_t>(z) * static_cast<std::size_t>(across) + static_cast<std::size_t>(x);
    }

    /**
     * Keeps one row anew. True when a height of it changed.
     */
    [[nodiscard]] bool TakeRow(
      const std::uint16_t* const ground,
      const std::int32_t row
    )
    {
      const std::uint16_t* highest = ground + At(0, row * mStride, mWidth);
      const std::int32_t reach = mStride - 1; // up to the next kept height, so what lies between two is under both
      if (reach > 0) {
        mLine.assign(static_cast<std::size_t>(mWidth), 0U);
        const std::int32_t last = std::min(row * mStride + reach, mHeight - 1);
        for (std::int32_t z = std::max(row * mStride - reach, 0); z <= last; ++z) {
          const std::uint16_t* const line = ground + At(0, z, mWidth);
          for (std::int32_t x = 0; x < mWidth; ++x) {
            mLine[static_cast<std::size_t>(x)] = std::max(mLine[static_cast<std::size_t>(x)], line[x]);
          }
        }
        highest = mLine.data();
      }
      bool changed = false;
      std::uint16_t* const kept = mKept.data() + At(0, row, mAcross);
      for (std::int32_t x = 0; x < mAcross; ++x) {
        const std::int32_t first = std::max(x * mStride - reach, 0);
        const std::int32_t last = std::min(x * mStride + reach, mWidth - 1);
        const std::uint16_t now = *std::max_element(highest + first, highest + last + 1);
        changed = changed || kept[x] != now;
        kept[x] = now;
      }
      return changed;
    }

    std::vector<std::uint16_t> mKept;
    std::vector<std::uint16_t> mLine;
    std::int32_t mWidth = 0;
    std::int32_t mHeight = 0;
    std::int32_t mStride = 1;
    std::int32_t mAcross = 0;
    std::int32_t mDown = 0;
    std::int32_t mNextRow = 0; // the row to look at next; mDown when there is nothing to look for
    bool mAgain = false;
    bool mChanged = false;
  };
} // namespace moho::water
