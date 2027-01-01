// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/UnderlayPaths.h"

#include <atomic>
#include <mutex>

// Added in our engine implementation, server mode: see UnderlayPaths.h.

namespace scfa::remote
{
  namespace
  {
    /**
     * The sim thread writes, the frame builder reads (in loopback on another thread).
     */
    std::mutex gLock;
    std::unordered_map<std::uint32_t, std::string> gPaths;
    std::atomic<std::uint64_t> gVersion{0}; // counts the changes, written under the lock
    std::atomic<bool> gAny{false};          // whether gPaths holds anything, written under the lock
  } // namespace

  void SetUnderlayPath(
    const std::uint32_t entityId,
    const std::string& path
  )
  {
    if (path.empty() && !HasUnderlayPaths()) {
      return;
    }
    const std::lock_guard<std::mutex> lock(gLock);
    gVersion.fetch_add(1u, std::memory_order_release);
    if (path.empty()) {
      gPaths.erase(entityId);
    } else {
      gPaths[entityId] = path;
    }
    gAny.store(!gPaths.empty(), std::memory_order_relaxed);
  }

  bool HasUnderlayPaths() noexcept
  {
    return gAny.load(std::memory_order_relaxed);
  }

  void CopyUnderlayPath(
    const std::uint32_t fromEntityId,
    const std::uint32_t toEntityId
  )
  {
    if (!HasUnderlayPaths()) {
      return;
    }
    const std::lock_guard<std::mutex> lock(gLock);
    gVersion.fetch_add(1u, std::memory_order_release);
    if (const auto it = gPaths.find(fromEntityId); it != gPaths.end()) {
      gPaths[toEntityId] = it->second;
    } else {
      gPaths.erase(toEntityId);
    }
  }

  void ForgetUnderlayPath(
    const std::uint32_t entityId
  )
  {
    if (!HasUnderlayPaths()) {
      return;
    }
    const std::lock_guard<std::mutex> lock(gLock);
    gVersion.fetch_add(1u, std::memory_order_release);
    gPaths.erase(entityId);
    gAny.store(!gPaths.empty(), std::memory_order_relaxed);
  }

  void CUnderlayPathReader::Refresh()
  {
    if (gVersion.load(std::memory_order_acquire) == mVersion) {
      return;
    }
    const std::lock_guard<std::mutex> lock(gLock);
    mVersion = gVersion.load(std::memory_order_relaxed);
    mPaths = gPaths;
  }
} // namespace scfa::remote
