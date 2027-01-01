// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (see scfa/gal/PipelineDiskCache.h).

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "platform/PlatformDefines.h"
#include "scfa/gal/backends/common/BackgroundWorker.h"
#include "scfa/gal/backends/vulkan/PipelineCacheSchedule.h"
#include "scfa/gal/backends/vulkan/VulkanLoader.h"

namespace scfa::gal::vulkan
{
  /**
   * The Vulkan side of `gPipelineDiskCache`: the device's VkPipelineCache starts from one file in the shader cache
   * directory, so the next session's pipelines come from it instead of the driver building each one again. The file
   * is written as `PipelineCacheSchedule` says (from `OnFrame`, on its own thread): once the cache stops growing,
   * while it grows every `kLongestUnsaved`, and when the device closes. A file from another device or driver, or a
   * damaged one, is left out before the driver sees it.
   */
  class PipelineCacheFile
  {
  public:
    /**
     * The saved data for the device `properties` describes, or nothing (another device, the cache off, no file).
     */
    [[nodiscard]] std::vector<std::uint8_t>
    Open(const VkPhysicalDeviceProperties& properties, const std::string& directory);

    /**
     * Added in our engine implementation (issue #1415): there was no memory for what `Open` gave, so this session does
     * not write its own over it.
     */
    void LeaveFile() noexcept
    {
      mPath.clear();
    }

    /**
     * Once a frame: every kCheckEvery the thread measures the cache and writes it when `mSchedule` says so. Both calls
     * into the driver go through the whole cache, 17 ms of a frame on Direct3D 12 before it moved to a thread too.
     */
    void OnFrame(VkDevice device, VkPipelineCache cache);

    /**
     * Writes the cache if it changed, before the device destroys it.
     */
    void Close(VkDevice device, VkPipelineCache cache) noexcept;

  private:
    static constexpr std::chrono::seconds kCheckEvery{2};
    /**
     * A phone's driver builds the pipeline list (ren_PipelineList) for a minute or more without a pause, and the app
     * may end at any time meanwhile: by Android, or in the driver. What it has built by then would be built anew.
     */
    static constexpr std::chrono::seconds kLongestUnsaved{SCFA_PLATFORM_ANDROID ? 5 : 60};

    /**
     * On the thread, or after it ended.
     */
    void SaveIfDue(VkDevice device, VkPipelineCache cache) noexcept;
    void Save(VkDevice device, VkPipelineCache cache) noexcept;

    std::string mPath; // empty: the cache isn't kept on disk
    std::chrono::steady_clock::time_point mLastCheck{};
    PipelineCacheSchedule mSchedule{kLongestUnsaved}; // the thread's while it runs
    bool mFailureLogged = false;                      // as mSchedule
    backend::BackgroundWorker mWorker;
  };
} // namespace scfa::gal::vulkan
