// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "lua/LuaRuntimeTypes.h"

/**
 * Added in our engine implementation (`lua_GcUpdate`): the new userdata, threads and strings of the one heap a sim
 * collection brings up to date, oldest first. A log per thread; `gLinkedElsewhere` says that another thread made
 * something in that heap, so that the collection reads the lists themselves.
 *
 * The new objects of `rootgc` are not here: the interpreter's loop links those, and `link_log::tLog` in LuaObject.cpp
 * has them already. The logs are in a file of their own because every thread_local of a file is set up at the first use
 * of any of them, and LuaObject.cpp does that in what the interpreter inlines.
 */
namespace lua::gc_log
{
#if INTPTR_MAX != INT32_MAX // lua_GcUpdate
  enum EKind : std::size_t
  {
    kUserdata = 0, // as in sweep_boundaries::EList
    kThreads = 1,
    kStrings = 2,
    kKinds = 3
  };

  struct Log
  {
    const global_State* g = nullptr;
    std::array<std::vector<std::uint32_t>, kKinds> made; // lua::PointerBits
  };

  extern std::atomic<const global_State*> gHeap; // the heap the log in use is about
  extern std::atomic<const Log*> gLog;           // the log in use: that of the thread which collected last
  extern std::atomic<bool> gLinkedElsewhere;

  /**
   * This thread's log.
   */
  [[nodiscard]] Log& Current() noexcept;

  void Note(const global_State* g, EKind kind, const GCObject* object);
#else
  enum EKind
  {
    kUserdata,
    kThreads,
    kStrings
  };

  inline void Note(
    const global_State*,
    EKind,
    const GCObject*
  ) noexcept
  {}
#endif
} // namespace lua::gc_log
