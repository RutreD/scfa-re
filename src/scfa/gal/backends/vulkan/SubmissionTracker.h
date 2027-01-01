// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1355).
//
// Which submissions the GPU is done with. Each gets a serial, 1 for the first, and what a submission used is kept until
// its serial is complete.
//
// One timeline semaphore counts them, and reading its counter costs nothing. Not so with Turnip, Mesa's driver for the
// Adreno GPUs of phones: its releases up to 26.2 read the counter by waiting for no time at all, which the phone's
// kernel driver takes as waiting without end. Each look, several in a frame, then lasts until the GPU has nothing left
// to do, so the processor and the GPU take turns. There a fence tells of each submission, and nothing ever looks: what
// is complete is what the frame had to wait for anyway.

#include <cstdint>
#include <vector>

#include <vulkan/vulkan_core.h>

namespace scfa::gal::vulkan
{
  /**
   * Whether submissions are told of by fences, for a value of `ren_VulkanFences` and the device's driver.
   */
  [[nodiscard]] constexpr bool TracksWithFences(
    const int setting,
    const VkDriverId driver
  ) noexcept
  {
    return setting < 0 ? driver == VK_DRIVER_ID_MESA_TURNIP : setting != 0;
  }

  /**
   * Not thread-safe: the device's lock is held around every call.
   */
  class SubmissionTracker
  {
  public:
    /**
     * @brief Starts at serial 0, with nothing submitted.
     */
    [[nodiscard]] VkResult Create(VkDevice device, bool withFences);

    /**
     * @brief Frees the semaphore or the fences; the GPU must be done with every submission.
     */
    void Destroy() noexcept;

    [[nodiscard]] bool WithFences() const noexcept
    {
      return mWithFences;
    }

    /**
     * @brief The serial of the last submission, 0 before the first.
     */
    [[nodiscard]] std::uint64_t Submitted() const noexcept
    {
      return mSubmitted;
    }

    /**
     * @brief Submits `submit`, whose own signals are `signals`, under the next serial.
     *
     * A submission that fails takes no serial.
     */
    [[nodiscard]] VkResult Submit(VkQueue queue, VkSubmitInfo2 submit, std::vector<VkSemaphoreSubmitInfo> signals);

    /**
     * @brief Returns once the GPU is done with `serial` and all before it.
     */
    [[nodiscard]] VkResult Wait(std::uint64_t serial);

    /**
     * @brief The last serial known to be complete, without waiting.
     *
     * With fences that is the last one waited for, so it can lie behind what the GPU has done.
     */
    [[nodiscard]] std::uint64_t Completed() const noexcept;

    /**
     * @brief Waits for the whole device; everything submitted is complete then.
     */
    VkResult WaitIdle();

  private:
    struct Pending
    {
      std::uint64_t serial = 0U;
      VkFence fence = VK_NULL_HANDLE;
    };

    [[nodiscard]] VkResult TakeFence(VkFence& fence);

    VkDevice mDevice = VK_NULL_HANDLE;
    bool mWithFences = false;
    std::uint64_t mSubmitted = 0U;
    VkSemaphore mTimeline = VK_NULL_HANDLE;
    std::uint64_t mWaitedFor = 0U; ///< with fences: Completed()
    std::vector<Pending> mPending; ///< oldest first
    std::vector<VkFence> mFree;    ///< unsignalled
  };
} // namespace scfa::gal::vulkan
