// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "lua/LuaGcLinkLog.h"

#include "lua/LuaArena.h"

#if INTPTR_MAX != INT32_MAX // lua_GcUpdate
constinit std::atomic<const global_State*> lua::gc_log::gHeap{nullptr};
constinit std::atomic<const lua::gc_log::Log*> lua::gc_log::gLog{nullptr};
constinit std::atomic<bool> lua::gc_log::gLinkedElsewhere{false};

namespace
{
  thread_local lua::gc_log::Log tLog;
}

lua::gc_log::Log& lua::gc_log::Current() noexcept
{
  return tLog;
}

/**
 * A call of its own: inlined, its branches would cost its callers their counts in the stored profile, which are found
 * by a function's shape.
 */
[[gnu::noinline]] void lua::gc_log::Note(
  const global_State* const g,
  const EKind kind,
  const GCObject* const object
)
{
  if (gHeap.load(std::memory_order_relaxed) != g) {
    return;
  }
  if (Log& log = tLog; gLog.load(std::memory_order_relaxed) == &log && log.g == g) {
    log.made[kind].push_back(PointerBits(object));
  } else {
    gLinkedElsewhere.store(true, std::memory_order_relaxed);
  }
}
#endif
