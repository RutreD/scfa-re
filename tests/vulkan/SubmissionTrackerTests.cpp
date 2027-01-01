// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// How the Vulkan backend learns which submissions the GPU is done with (SubmissionTracker.h): the actual compilation
// unit over a table of functions that play a driver. No driver and no GPU.
#include <gtest/gtest.h>

#include "scfa/gal/backends/vulkan/SubmissionTracker.h"
#include "scfa/gal/backends/vulkan/VulkanLoader.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace
{
  using scfa::gal::vulkan::SubmissionTracker;
  using scfa::gal::vulkan::TracksWithFences;

  template <class Handle>
  Handle Numbered(
    const std::uintptr_t number
  )
  {
    return (Handle)number; // a pointer on x64, an integer on x86
  }

  enum class FenceState
  {
    Free,    // unsignalled, as a submission needs it
    Pending, // with a submission
    Signalled
  };

  /**
   * What the driver holds and what it was asked.
   */
  struct Driver
  {
    std::uintptr_t made = 0U;
    std::map<VkFence, FenceState> fences;
    std::vector<VkFence> submitted; // of each submission
    std::vector<std::vector<std::pair<VkSemaphore, std::uint64_t>>> signals;
    std::uint64_t counter = 0U; // the timeline's value
    std::vector<std::uint64_t> semaphoreWaits;
    int counterReads = 0;
    int fenceWaits = 0;
    int semaphoresMade = 0;
    int semaphoresGone = 0;
    VkResult submitResult = VK_SUCCESS;
    VkResult resetResult = VK_SUCCESS;
    VkResult idleResult = VK_SUCCESS;
  };
  Driver gDriver;
  scfa::gal::vulkan::Functions gTable;

  const VkDevice kDevice = Numbered<VkDevice>(1U);
  const VkQueue kQueue = Numbered<VkQueue>(2U);
  const VkSemaphore kPresent = Numbered<VkSemaphore>(3U);

  class SubmissionTrackerTest : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      gDriver = {};
      gDriver.made = 100U;
      gTable = {};
      gTable.vkCreateSemaphore =
        [](VkDevice, const VkSemaphoreCreateInfo*, const VkAllocationCallbacks*, VkSemaphore* const out) -> VkResult {
        ++gDriver.semaphoresMade;
        *out = Numbered<VkSemaphore>(++gDriver.made);
        return VK_SUCCESS;
      };
      gTable.vkDestroySemaphore = [](VkDevice, VkSemaphore, const VkAllocationCallbacks*) {
        ++gDriver.semaphoresGone;
      };
      gTable.vkCreateFence =
        [](
          VkDevice, const VkFenceCreateInfo* const info, const VkAllocationCallbacks*, VkFence* const out
        ) -> VkResult {
        EXPECT_EQ(info->flags, 0U);
        *out = Numbered<VkFence>(++gDriver.made);
        gDriver.fences[*out] = FenceState::Free;
        return VK_SUCCESS;
      };
      gTable.vkDestroyFence = [](VkDevice, VkFence fence, const VkAllocationCallbacks*) {
        EXPECT_EQ(gDriver.fences.erase(fence), 1U);
      };
      gTable.vkQueueSubmit2 =
        [](VkQueue, std::uint32_t, const VkSubmitInfo2* const submit, const VkFence fence) -> VkResult {
        if (gDriver.submitResult != VK_SUCCESS) {
          return gDriver.submitResult;
        }
        if (fence != VK_NULL_HANDLE) {
          EXPECT_EQ(gDriver.fences.at(fence), FenceState::Free);
          gDriver.fences[fence] = FenceState::Pending;
        }
        gDriver.submitted.push_back(fence);
        auto& signals = gDriver.signals.emplace_back();
        for (const auto& signal : std::span(submit->pSignalSemaphoreInfos, submit->signalSemaphoreInfoCount)) {
          signals.emplace_back(signal.semaphore, signal.value);
        }
        return VK_SUCCESS;
      };
      gTable.vkWaitForFences = [](
                                 VkDevice,
                                 const std::uint32_t count,
                                 const VkFence* const fences,
                                 const VkBool32 all,
                                 const std::uint64_t timeout
                               ) -> VkResult {
        ++gDriver.fenceWaits;
        EXPECT_EQ(all, VK_TRUE);
        EXPECT_EQ(timeout, ~0ULL); // never a look that waits for no time
        for (const VkFence fence : std::span(fences, count)) {
          EXPECT_NE(gDriver.fences.at(fence), FenceState::Free); // it would never end
          gDriver.fences[fence] = FenceState::Signalled;
        }
        return VK_SUCCESS;
      };
      gTable.vkResetFences = [](VkDevice, const std::uint32_t count, const VkFence* const fences) -> VkResult {
        for (const VkFence fence : std::span(fences, count)) {
          EXPECT_EQ(gDriver.fences.at(fence), FenceState::Signalled);
          if (gDriver.resetResult == VK_SUCCESS) {
            gDriver.fences[fence] = FenceState::Free;
          }
        }
        return gDriver.resetResult;
      };
      gTable.vkWaitSemaphores = [](VkDevice, const VkSemaphoreWaitInfo* const info, std::uint64_t) -> VkResult {
        gDriver.semaphoreWaits.push_back(info->pValues[0]);
        gDriver.counter = std::max(gDriver.counter, info->pValues[0]);
        return VK_SUCCESS;
      };
      gTable.vkGetSemaphoreCounterValue = [](VkDevice, VkSemaphore, std::uint64_t* const value) -> VkResult {
        ++gDriver.counterReads;
        *value = gDriver.counter;
        return VK_SUCCESS;
      };
      gTable.vkDeviceWaitIdle = [](VkDevice) -> VkResult {
        return gDriver.idleResult;
      };
    }

    void Start(
      const bool withFences
    )
    {
      ASSERT_EQ(tracker.Create(kDevice, withFences), VK_SUCCESS);
    }

    /**
     * One more submission, which signals kPresent.
     */
    VkResult Submit()
    {
      VkSemaphoreSubmitInfo present{};
      present.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
      present.semaphore = kPresent;
      return tracker.Submit(kQueue, VkSubmitInfo2{}, {present});
    }

    SubmissionTracker tracker;
  };
} // namespace

namespace scfa::gal::vulkan
{
  Functions& Vk()
  {
    return gTable;
  }
} // namespace scfa::gal::vulkan

TEST(
  SubmissionTracking,
  FencesAreForTurnipUnlessTheSwitchSaysOtherwise
)
{
  EXPECT_TRUE(TracksWithFences(-1, VK_DRIVER_ID_MESA_TURNIP));
  EXPECT_FALSE(TracksWithFences(-1, VK_DRIVER_ID_QUALCOMM_PROPRIETARY));
  EXPECT_FALSE(TracksWithFences(-1, VK_DRIVER_ID_NVIDIA_PROPRIETARY));
  EXPECT_FALSE(TracksWithFences(-1, VkDriverId{})); // an old driver that doesn't say
  EXPECT_FALSE(TracksWithFences(0, VK_DRIVER_ID_MESA_TURNIP));
  EXPECT_TRUE(TracksWithFences(1, VK_DRIVER_ID_NVIDIA_PROPRIETARY));
}

TEST_F(
  SubmissionTrackerTest,
  TheTimelineCountsTheSubmissions
)
{
  Start(false);
  ASSERT_EQ(Submit(), VK_SUCCESS);
  ASSERT_EQ(Submit(), VK_SUCCESS);
  EXPECT_EQ(tracker.Submitted(), 2U);
  ASSERT_EQ(gDriver.signals.size(), 2U);
  ASSERT_EQ(gDriver.signals[1].size(), 2U);
  EXPECT_EQ(gDriver.signals[1][0].first, kPresent);
  EXPECT_EQ(gDriver.signals[1][1].second, 2U);
  EXPECT_EQ(gDriver.submitted, (std::vector<VkFence>{VK_NULL_HANDLE, VK_NULL_HANDLE}));
  // What the GPU has done shows without a wait.
  EXPECT_EQ(tracker.Completed(), 0U);
  gDriver.counter = 1U;
  EXPECT_EQ(tracker.Completed(), 1U);
  ASSERT_EQ(tracker.Wait(0U), VK_SUCCESS);
  EXPECT_TRUE(gDriver.semaphoreWaits.empty());
  ASSERT_EQ(tracker.Wait(2U), VK_SUCCESS);
  EXPECT_EQ(gDriver.semaphoreWaits, std::vector<std::uint64_t>{2U});
  EXPECT_EQ(tracker.Completed(), 2U);
  tracker.Destroy();
  EXPECT_EQ(gDriver.semaphoresMade, 1);
  EXPECT_EQ(gDriver.semaphoresGone, 1);
  EXPECT_TRUE(gDriver.fences.empty());
}

TEST_F(
  SubmissionTrackerTest,
  WithFencesNothingIsEverLookedAt
)
{
  Start(true);
  for (int i = 0; i < 3; ++i) {
    ASSERT_EQ(Submit(), VK_SUCCESS);
    EXPECT_EQ(tracker.Completed(), 0U);
  }
  EXPECT_EQ(gDriver.signals[2].size(), 1U); // the caller's own alone
  ASSERT_EQ(tracker.Wait(2U), VK_SUCCESS);
  EXPECT_EQ(tracker.Completed(), 2U);
  EXPECT_EQ(gDriver.fences.at(gDriver.submitted[2]), FenceState::Pending);
  // Known already: no second wait.
  ASSERT_EQ(tracker.Wait(1U), VK_SUCCESS);
  ASSERT_EQ(tracker.Wait(2U), VK_SUCCESS);
  EXPECT_EQ(gDriver.fenceWaits, 1);
  EXPECT_EQ(gDriver.semaphoresMade, 0);
  EXPECT_EQ(gDriver.counterReads, 0);
}

TEST_F(
  SubmissionTrackerTest,
  FencesComeBackIntoUse
)
{
  Start(true);
  // Two frames in flight, with an upload of its own in each.
  for (std::uint64_t frame = 1U; frame <= 50U; ++frame) {
    ASSERT_EQ(Submit(), VK_SUCCESS);
    ASSERT_EQ(Submit(), VK_SUCCESS);
    if (frame > 1U) {
      ASSERT_EQ(tracker.Wait(2U * (frame - 1U)), VK_SUCCESS);
      EXPECT_EQ(tracker.Completed(), 2U * (frame - 1U));
    }
  }
  EXPECT_LE(gDriver.fences.size(), 4U);
  ASSERT_EQ(tracker.Wait(tracker.Submitted()), VK_SUCCESS);
  tracker.Destroy();
  EXPECT_TRUE(gDriver.fences.empty());
}

TEST_F(
  SubmissionTrackerTest,
  AFailedSubmissionTakesNoSerialAndLeavesItsFence
)
{
  for (const bool withFences : {false, true}) {
    Start(withFences);
    gDriver.submitResult = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    EXPECT_EQ(Submit(), VK_ERROR_OUT_OF_DEVICE_MEMORY);
    EXPECT_EQ(tracker.Submitted(), 0U);
    // Nothing waits for a submission that never came.
    ASSERT_EQ(tracker.WaitIdle(), VK_SUCCESS);
    EXPECT_EQ(gDriver.fenceWaits, 0);
    gDriver.submitResult = VK_SUCCESS;
    ASSERT_EQ(Submit(), VK_SUCCESS);
    EXPECT_EQ(tracker.Submitted(), 1U);
    EXPECT_EQ(gDriver.fences.size(), withFences ? 1U : 0U);
    tracker.Destroy();
    EXPECT_TRUE(gDriver.fences.empty());
  }
}

TEST_F(
  SubmissionTrackerTest,
  AnIdleDeviceIsDoneWithEverything
)
{
  Start(true);
  ASSERT_EQ(Submit(), VK_SUCCESS);
  ASSERT_EQ(Submit(), VK_SUCCESS);
  gDriver.idleResult = VK_ERROR_DEVICE_LOST;
  EXPECT_EQ(tracker.WaitIdle(), VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(tracker.Completed(), 0U); // and no wait for fences that may never come
  EXPECT_EQ(gDriver.fenceWaits, 0);
  gDriver.idleResult = VK_SUCCESS;
  ASSERT_EQ(tracker.WaitIdle(), VK_SUCCESS);
  EXPECT_EQ(tracker.Completed(), 2U);
  for (const auto& [fence, state] : gDriver.fences) {
    EXPECT_EQ(state, FenceState::Free);
  }
}

TEST_F(
  SubmissionTrackerTest,
  AFenceThatCantBeResetIsNotUsedAgain
)
{
  Start(true);
  ASSERT_EQ(Submit(), VK_SUCCESS);
  gDriver.resetResult = VK_ERROR_OUT_OF_DEVICE_MEMORY;
  ASSERT_EQ(tracker.Wait(1U), VK_SUCCESS); // the GPU is done all the same
  EXPECT_EQ(tracker.Completed(), 1U);
  EXPECT_TRUE(gDriver.fences.empty());
  gDriver.resetResult = VK_SUCCESS;
  ASSERT_EQ(Submit(), VK_SUCCESS);
  EXPECT_EQ(gDriver.fences.size(), 1U);
}
