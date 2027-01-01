// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <bitset>
#include <cstdint>

namespace scfa::gal
{
  struct DisplayFrameSample
  {
    std::uint32_t presents = 0U;
    std::uint32_t refreshes = 0U;

    [[nodiscard]] constexpr bool Valid() const noexcept
    {
      return presents != 0U && refreshes != 0U;
    }
  };

  struct DisplayFrameStep
  {
    DisplayFrameSample baseline;
    std::uint32_t count = 0U;
  };

  /**
   * The frames that reached the screen between two readings of IDXGISwapChain::GetFrameStatistics. `presents` moves by
   * every frame that was made, the dropped ones too, and `refreshes` by every picture that the display drew, the
   * repeated ones too, so the true number is at most the smaller step. Read once a frame it is that number: a frame is
   * dropped only when frames come faster than the display's pictures, and then `refreshes` moves by one at most.
   */
  [[nodiscard]] constexpr DisplayFrameStep DisplayedFramesBetween(
    const DisplayFrameSample before,
    const DisplayFrameSample now
  ) noexcept
  {
    if (!now.Valid()) {
      return {};
    }
    if (!before.Valid()) {
      return {now, 0U};
    }
    if (now.presents < before.presents || now.refreshes < before.refreshes) {
      return {};
    }
    return {now, std::min(now.presents - before.presents, now.refreshes - before.refreshes)};
  }

  /**
   * Orders nearby Vulkan present IDs even when the 32-bit counter wraps.
   */
  [[nodiscard]] constexpr bool PresentIdAfter(
    const std::uint32_t id,
    const std::uint32_t before
  ) noexcept
  {
    const std::uint32_t distance = id - before;
    return distance != 0U && distance < 0x80000000U;
  }

  /**
   * Counts each present ID once, although a driver may tell of it again, late or in another order.
   */
  class DisplayedPresentIds
  {
  public:
    /**
     * Presents up to `before` were made before anybody counted.
     */
    explicit DisplayedPresentIds(
      const std::uint32_t before
    ) noexcept
      : mNewest(before)
    {
      mSeen.set();
    }

    [[nodiscard]] bool Note(
      const std::uint32_t id
    ) noexcept
    {
      if (id == 0U) {
        return false; // MoltenVK can report presents for which we gave no ID.
      }
      if (PresentIdAfter(id, mNewest)) {
        mSeen <<= id - mNewest;
        mNewest = id;
      }
      const std::uint32_t age = mNewest - id;
      if (age >= mSeen.size() || mSeen[age]) {
        return false; // told already, or later than any driver keeps it
      }
      mSeen.set(age);
      return true;
    }

  private:
    std::uint32_t mNewest;
    std::bitset<256> mSeen; ///< of mNewest and the IDs before it, the newest first
  };
} // namespace scfa::gal
