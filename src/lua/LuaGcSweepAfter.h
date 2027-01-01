// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>

struct global_State;

namespace LuaPlus
{
  class LuaState;
}

/**
 * Added in our engine implementation (`lua_GcSweepAfter`): a sim collection may leave the sweep of the list `rootgc` to
 * the thread between two collections, for the next steps of the sim (LuaGcUpdate.inl). Until it is finished `rootgc`
 * holds only what was made since, `nblocks` still counts what is dead, and `GCthreshold` is a lower limit than the one
 * to come. Whoever reads one of them calls `FinishSweepAfter` first.
 */
namespace lua
{
  /**
   * The heap with such a sweep, null for none. Its own thread sets and clears it.
   */
  extern std::atomic<const global_State*> gSweepAfterOf;

  /**
   * `FinishSweepAfter` for the heap that has one. Without the memory for it, the dead wait for the next collection.
   */
  void FinishTheSweepAfter() noexcept;

  /**
   * On the thread that runs `globalState`: from here on its lists and counts are those a sweep in the step leaves.
   */
  inline void FinishSweepAfter(
    const global_State* const globalState
  ) noexcept
  {
    if (gSweepAfterOf.load(std::memory_order_relaxed) == globalState) [[unlikely]] {
      FinishTheSweepAfter();
    }
  }

  /**
   * A step of the sim that runs `state`, if there is one, ends.
   */
  void SimStepEnded(const LuaPlus::LuaState* state) noexcept;

  /**
   * The heap of `state` was just loaded, all of it: with `lua_GcMarkAtLoad` its marks are made now, and nothing in it
   * changes. Whether they were.
   */
  bool MarkLoadedHeap(const LuaPlus::LuaState* state);
} // namespace lua
