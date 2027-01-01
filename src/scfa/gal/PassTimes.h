// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace scfa::gal
{
  /**
   * Added in our engine implementation: what one render pass took of the card in the last frames, for the middle
   * frame. Another program's turn on the card falls into a few frames of a pass: it moves the mean, not the middle.
   */
  class PassTimes
  {
  public:
    static constexpr std::uint32_t kKept = 128U;

    /**
     * Adds one part of the pass; parts with the same `frame` count as one time.
     */
    void Add(
      const std::uint32_t frame,
      const double milliseconds
    ) noexcept
    {
      if (mCount == 0U || frame != mFrame) {
        mFrame = frame;
        mTimes[mCount++ % kKept] = 0.0f;
      }
      mTimes[(mCount - 1U) % kKept] += static_cast<float>(milliseconds);
    }

    /**
     * The middle frame's time, 0 without any; the kept times lose their order.
     */
    [[nodiscard]] double Middle() noexcept
    {
      const std::uint32_t kept = std::min(mCount, kKept);
      if (kept == 0U) {
        return 0.0;
      }
      const auto middle = mTimes.begin() + static_cast<std::ptrdiff_t>(kept / 2U);
      std::nth_element(mTimes.begin(), middle, mTimes.begin() + static_cast<std::ptrdiff_t>(kept));
      return static_cast<double>(*middle);
    }

    void Clear() noexcept
    {
      mCount = 0U;
    }

  private:
    std::array<float, kKept> mTimes{};
    std::uint32_t mCount = 0U;
    std::uint32_t mFrame = 0U;
  };
} // namespace scfa::gal
