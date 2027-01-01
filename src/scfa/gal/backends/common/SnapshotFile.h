// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the file of a renderer's pipeline cache, written whole from any thread
// (PipelineCacheD3D12.cpp, PipelineCacheVulkan.cpp; tests/vulkan/SnapshotFileTests.cpp).
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "scfa/core/memory/MemoryRefusal.h"

namespace scfa::gal::backend
{
  /**
   * Each save numbers its snapshot, and a write older than the one on disk is dropped, so a slow writer can't put an
   * older cache over a newer one. A write that fails counts for nothing: an older snapshot still on its way is kept.
   */
  class SnapshotFile
  {
  public:
    [[nodiscard]] std::uint64_t NextSnapshot() noexcept
    {
      return ++mNext;
    }

    /**
     * Writes through a temporary file renamed over the old one, so a crash mid-write leaves the old file.
     * @return Whether the disk has this snapshot or a newer one; if not, `TakeFailure` says so once too.
     */
    bool Write(
      const std::string& path,
      const std::vector<std::uint8_t>& bytes,
      const std::uint64_t snapshot
    ) noexcept
    {
      // A detached thread runs this, where an exception would end the process.
      try {
        const scfa::MayBeRefused without(scfa::RefusableRequest::CacheFile);
        const std::lock_guard<std::mutex> lock(mWriting);
        if (snapshot <= mWritten || Replace(path, bytes)) {
          mWritten = snapshot > mWritten ? snapshot : mWritten;
          return true;
        }
      } catch (...) {
        // Out of memory: a failed write as any other.
      }
      NoteFailure();
      return false;
    }

    /**
     * A save that ended before its write: `TakeFailure` hears of it.
     */
    void NoteFailure() noexcept
    {
      mFailed = true;
    }

    /**
     * Whether a save failed since the last call.
     */
    [[nodiscard]] bool TakeFailure() noexcept
    {
      return mFailed.load(std::memory_order_relaxed) && mFailed.exchange(false);
    }

  private:
    [[nodiscard]] static bool Replace(
      const std::string& path,
      const std::vector<std::uint8_t>& bytes
    )
    {
      // Unique across game processes writing the same folder: the thread and the time.
      const auto unique = std::hash<std::thread::id>{}(std::this_thread::get_id()) ^
        static_cast<std::size_t>(std::chrono::steady_clock::now().time_since_epoch().count());
      const std::string temporary = path + "." + std::to_string(unique) + ".tmp";
      bool ok = false;
      {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        ok = file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())) &&
          file.flush();
      }
      std::error_code error;
      if (ok) {
        std::filesystem::rename(temporary, path, error);
        ok = !error;
      }
      if (!ok) {
        std::filesystem::remove(temporary, error);
      }
      return ok;
    }

    std::mutex mWriting;
    std::uint64_t mWritten = 0U; // under mWriting
    std::atomic<std::uint64_t> mNext{0U};
    std::atomic<bool> mFailed{false};
  };
} // namespace scfa::gal::backend
