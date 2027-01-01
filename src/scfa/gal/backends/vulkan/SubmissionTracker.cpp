// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/gal/backends/vulkan/SubmissionTracker.h"

#include <algorithm>
#include <iterator>

#include "scfa/gal/backends/vulkan/VulkanLoader.h"

namespace scfa::gal::vulkan
{
  VkResult SubmissionTracker::Create(
    const VkDevice device,
    const bool withFences
  )
  {
    *this = SubmissionTracker();
    mDevice = device;
    mWithFences = withFences;
    if (withFences) {
      return VK_SUCCESS; // each is made when it is first needed
    }
    VkSemaphoreTypeCreateInfo type{};
    type.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type.initialValue = 0U;
    VkSemaphoreCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    info.pNext = &type;
    return Vk().vkCreateSemaphore(device, &info, nullptr, &mTimeline);
  }

  void SubmissionTracker::Destroy() noexcept
  {
    if (mTimeline != VK_NULL_HANDLE) {
      Vk().vkDestroySemaphore(mDevice, mTimeline, nullptr);
    }
    for (const Pending& pending : mPending) {
      Vk().vkDestroyFence(mDevice, pending.fence, nullptr);
    }
    for (const VkFence fence : mFree) {
      Vk().vkDestroyFence(mDevice, fence, nullptr);
    }
    *this = SubmissionTracker();
  }

  VkResult SubmissionTracker::TakeFence(
    VkFence& fence
  )
  {
    if (!mFree.empty()) {
      fence = mFree.back();
      mFree.pop_back();
      return VK_SUCCESS;
    }
    VkFenceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    return Vk().vkCreateFence(mDevice, &info, nullptr, &fence);
  }

  VkResult SubmissionTracker::Submit(
    const VkQueue queue,
    VkSubmitInfo2 submit,
    std::vector<VkSemaphoreSubmitInfo> signals
  )
  {
    const std::uint64_t serial = mSubmitted + 1U;
    VkFence fence = VK_NULL_HANDLE;
    if (mWithFences) {
      if (const VkResult made = TakeFence(fence); made != VK_SUCCESS) {
        return made;
      }
    } else {
      VkSemaphoreSubmitInfo timeline{};
      timeline.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
      timeline.semaphore = mTimeline;
      timeline.value = serial;
      timeline.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      signals.push_back(timeline);
    }
    submit.signalSemaphoreInfoCount = static_cast<std::uint32_t>(signals.size());
    submit.pSignalSemaphoreInfos = signals.data();
    const VkResult result = Vk().vkQueueSubmit2(queue, 1U, &submit, fence);
    if (result != VK_SUCCESS) {
      if (fence != VK_NULL_HANDLE) {
        mFree.push_back(fence); // a failed submission leaves its fence as it was
      }
      return result;
    }
    if (fence != VK_NULL_HANDLE) {
      mPending.push_back({serial, fence});
    }
    mSubmitted = serial;
    return VK_SUCCESS;
  }

  VkResult SubmissionTracker::Wait(
    const std::uint64_t serial
  )
  {
    if (serial == 0U) {
      return VK_SUCCESS;
    }
    if (!mWithFences) {
      VkSemaphoreWaitInfo info{};
      info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
      info.semaphoreCount = 1U;
      info.pSemaphores = &mTimeline;
      info.pValues = &serial;
      return Vk().vkWaitSemaphores(mDevice, &info, ~0ULL);
    }
    const auto last = std::ranges::find_if(mPending, [serial](const Pending& pending) {
      return pending.serial > serial;
    });
    if (last == mPending.begin()) {
      return VK_SUCCESS;
    }
    // One queue ends its submissions in order, so the last fence comes with those before it. All are waited for, as a
    // fence can be reset only once it is known to be signalled.
    std::vector<VkFence> fences;
    std::for_each(mPending.begin(), last, [&fences](const Pending& pending) {
      fences.push_back(pending.fence);
    });
    const std::uint32_t count = static_cast<std::uint32_t>(fences.size());
    if (
      const VkResult waited = Vk().vkWaitForFences(mDevice, count, fences.data(), VK_TRUE, ~0ULL); waited != VK_SUCCESS
    ) {
      return waited;
    }
    mWaitedFor = std::prev(last)->serial;
    mPending.erase(mPending.begin(), last);
    if (Vk().vkResetFences(mDevice, count, fences.data()) == VK_SUCCESS) {
      mFree.insert(mFree.end(), fences.begin(), fences.end());
    } else { // out of memory: new ones are made when they are needed
      for (const VkFence fence : fences) {
        Vk().vkDestroyFence(mDevice, fence, nullptr);
      }
    }
    return VK_SUCCESS;
  }

  std::uint64_t SubmissionTracker::Completed() const noexcept
  {
    if (mWithFences || mTimeline == VK_NULL_HANDLE) {
      return mWaitedFor;
    }
    std::uint64_t completed = 0U;
    return Vk().vkGetSemaphoreCounterValue(mDevice, mTimeline, &completed) == VK_SUCCESS ? completed : 0U;
  }

  VkResult SubmissionTracker::WaitIdle()
  {
    const VkResult idle = Vk().vkDeviceWaitIdle(mDevice);
    return idle == VK_SUCCESS && mWithFences ? Wait(mSubmitted) : idle;
  }
} // namespace scfa::gal::vulkan
