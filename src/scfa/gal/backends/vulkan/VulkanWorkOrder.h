// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_VulkanWorkAhead): which copies and compute work go before the frame's
// recording. Vulkan has neither inside a render pass, so in the recording's own order each ends the pass it comes in,
// and a GPU that draws in tiles writes out and reads back the whole picture for it. Work on buffers that nothing in the
// recording has touched yet changes nothing when it goes before all of it instead. Free of Vulkan calls:
// tests/vulkan/WorkOrderTests.cpp holds it to that.

#include <cstdint>

namespace scfa::gal::vulkan
{
  /**
   * What a recording has done with a buffer. Recordings are told apart by their serials, which begin with 1.
   */
  class BufferOrder
  {
  public:
    /**
     * Whether work on the buffer may still go before recording `serial`: nothing in its own order touched it.
     */
    [[nodiscard]] bool MayGoAhead(
      const std::uint64_t serial
    ) const noexcept
    {
      return mInOrder != serial;
    }

    /**
     * A draw, a dispatch or a copy in recording `serial`'s own order works with the buffer.
     */
    void WorkInOrder(
      const std::uint64_t serial
    ) noexcept
    {
      mInOrder = serial;
    }

    /**
     * A copy or a dispatch before recording `serial` works with the buffer. True when an earlier one before that
     * recording does too: this one has to wait for it.
     */
    [[nodiscard]] bool WorkAhead(
      const std::uint64_t serial
    ) noexcept
    {
      const bool again = mAhead == serial;
      mAhead = serial;
      return again;
    }

  private:
    std::uint64_t mInOrder = 0U;
    std::uint64_t mAhead = 0U;
  };
} // namespace scfa::gal::vulkan
