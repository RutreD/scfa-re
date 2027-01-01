// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see PipelineCacheVulkan.h).

#include "scfa/gal/backends/vulkan/PipelineCacheVulkan.h"

#include <Windows.h> // GetCommandLineW (the POSIX shim provides it too)

#include <atomic>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>
#include <utility>

#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/PipelineDiskCache.h"
#include "scfa/gal/backends/common/SnapshotFile.h"

namespace scfa::gal::vulkan
{
  namespace
  {
    constexpr const char* kFileName = "pipelines-vulkan.bin";

    backend::SnapshotFile gFile;

    [[nodiscard]] bool StartupFlagDisables()
    {
      const wchar_t* const commandLine = ::GetCommandLineW();
      return commandLine != nullptr && std::wcsstr(commandLine, L"/nopipelinecache") != nullptr;
    }

    /**
     * @return The file, empty where there is none to use; nothing when it was refused memory (issue #1415).
     */
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> ReadFileBytes(
      const std::string& path
    )
    {
      std::vector<std::uint8_t> bytes;
      std::error_code error;
      const std::uintmax_t size = std::filesystem::file_size(path, error);
      if (error || size == 0U || size > (512ULL << 20U)) {
        return bytes;
      }
      std::ifstream file(path, std::ios::binary);
      if (!scfa::ResizeRefusable(scfa::RefusableRequest::CacheFile, bytes, static_cast<std::size_t>(size))) {
        return std::nullopt;
      }
      if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        bytes.clear();
      }
      return bytes;
    }

    /**
     * Temporary files a process left when it ended mid-write, untouched for ten minutes (another may be writing).
     */
    void RemoveStaleTemporaries(
      const std::string& path
    )
    {
      const std::filesystem::path file(path);
      const std::string prefix = file.filename().string() + ".";
      std::error_code error;
      const auto now = std::filesystem::file_time_type::clock::now();
      for (std::filesystem::directory_iterator entry(file.parent_path(), error), end; !error && entry != end;
           entry.increment(error)) {
        const std::string name = entry->path().filename().string();
        if (name.size() <= prefix.size() + 4U || !name.starts_with(prefix) || !name.ends_with(".tmp")) {
          continue;
        }
        std::error_code timeError;
        const auto written = std::filesystem::last_write_time(entry->path(), timeError);
        if (!timeError && now - written > std::chrono::minutes(10)) {
          std::filesystem::remove(entry->path(), timeError);
        }
      }
    }
  } // namespace

  std::vector<std::uint8_t> PipelineCacheFile::Open(
    const VkPhysicalDeviceProperties& properties,
    const std::string& directory
  )
  {
    mWorker.Stop();
    mPath.clear();
    mSchedule.Start(0U, std::chrono::steady_clock::now());
    if (!gPipelineDiskCache || StartupFlagDisables()) {
      gPipelineDiskCache = false;
      scfa::Logf("Vulkan: pipeline cache off");
      return {};
    }
    if (directory.empty()) {
      return {};
    }
    mPath = directory + kFileName;
    RemoveStaleTemporaries(mPath);
    std::optional<std::vector<std::uint8_t>> read = ReadFileBytes(mPath);
    if (!read.has_value()) {
      scfa::Warnf("Vulkan: no memory to read pipeline cache %s; this session leaves it as it is", mPath.c_str());
      LeaveFile();
      return {};
    }
    std::vector<std::uint8_t> bytes = std::move(*read);
    if (bytes.empty()) {
      scfa::Logf("Vulkan: pipeline cache %s (new)", mPath.c_str());
      return bytes;
    }
    // VkPipelineCacheHeaderVersionOne: some drivers trust the data they are handed, so a file from another device or
    // driver is dropped here.
    VkPipelineCacheHeaderVersionOne header{};
    bool usable = bytes.size() >= sizeof(header);
    if (usable) {
      std::memcpy(&header, bytes.data(), sizeof(header));
      usable = header.headerSize >= sizeof(header) && header.headerSize <= bytes.size() &&
        header.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE && header.vendorID == properties.vendorID &&
        header.deviceID == properties.deviceID &&
        std::memcmp(header.pipelineCacheUUID, properties.pipelineCacheUUID, VK_UUID_SIZE) == 0;
    }
    if (!usable) {
      scfa::Logf("Vulkan: pipeline cache %s is from another device or driver; starting empty", mPath.c_str());
      bytes.clear();
      return bytes;
    }
    mSchedule.Saved(bytes.size());
    scfa::Logf("Vulkan: pipeline cache %s (%zu KB)", mPath.c_str(), bytes.size() / 1024U);
    return bytes;
  }

  void PipelineCacheFile::OnFrame(
    const VkDevice device,
    const VkPipelineCache cache
  )
  {
    if (mPath.empty() || cache == VK_NULL_HANDLE || !gPipelineDiskCache) {
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - mLastCheck < kCheckEvery || !mWorker.Idle()) {
      return;
    }
    mLastCheck = now;
    mWorker.Give([this, device, cache] {
      SaveIfDue(device, cache);
    });
  }

  void PipelineCacheFile::SaveIfDue(
    const VkDevice device,
    const VkPipelineCache cache
  ) noexcept
  {
    std::size_t size = 0U;
    if (
      Vk().vkGetPipelineCacheData(device, cache, &size, nullptr) == VK_SUCCESS &&
      mSchedule.Due(size, std::chrono::steady_clock::now())
    ) {
      Save(device, cache);
    }
  }

  void PipelineCacheFile::Close(
    const VkDevice device,
    const VkPipelineCache cache
  ) noexcept
  {
    mWorker.Stop(); // the cache is destroyed next
    if (mPath.empty() || cache == VK_NULL_HANDLE || !gPipelineDiskCache) {
      return;
    }
    std::size_t size = 0U;
    if (Vk().vkGetPipelineCacheData(device, cache, &size, nullptr) == VK_SUCCESS && size != mSchedule.SavedSize()) {
      Save(device, cache); // the process may exit right after; write before returning
    }
  }

  void PipelineCacheFile::Save(
    const VkDevice device,
    const VkPipelineCache cache
  ) noexcept
  {
    try {
      const scfa::MayBeRefused without(scfa::RefusableRequest::CacheFile);
      // Pipeline workers add to the cache meanwhile: VK_INCOMPLETE means it grew between the size and the copy.
      for (int attempt = 0; attempt < 3; ++attempt) {
        std::size_t size = 0U;
        if (Vk().vkGetPipelineCacheData(device, cache, &size, nullptr) != VK_SUCCESS || size == 0U) {
          return;
        }
        std::vector<std::uint8_t> bytes(size);
        const VkResult result = Vk().vkGetPipelineCacheData(device, cache, &size, bytes.data());
        if (result == VK_INCOMPLETE) {
          continue;
        }
        if (result != VK_SUCCESS) {
          return;
        }
        bytes.resize(size);
        if (gFile.Write(mPath, bytes, gFile.NextSnapshot())) {
          mSchedule.Saved(size);
          return;
        }
        mSchedule.Failed(std::chrono::steady_clock::now());
        if (!mFailureLogged) {
          mFailureLogged = true;
          scfa::Warnf("Vulkan: pipeline cache %s can't be written; it is tried again", mPath.c_str());
        }
        return;
      }
    } catch (...) {
      // Out of memory: skipped; the next quiet frame or the close saves again.
    }
  }
} // namespace scfa::gal::vulkan
