// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "lua/LuaScriptEnd.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <mutex>

#include "lua/LuaPrimitives.h"
#include "lua/LuaRuntimeTypes.h"
#include "scfa/core/utils/Logging.h"

extern "C" [[noreturn]] void luaG_runerror(lua_State* L, const char* format, ...);

namespace lua::script_end
{
  namespace
  {
    struct STable
    {
      void** live = nullptr;
      void* const* plain = nullptr;
      void* stop = nullptr;
    };

    constexpr std::size_t kMostTables = 6;

    constinit std::mutex sLock; // the fields below
    constinit std::array<STable, kMostTables> sTables{};
    constinit std::size_t sTableCount = 0;
    constinit std::array<std::array<void*, kJumpTableSize>, kMostTables> sCopies{};
    constinit std::array<std::atomic<void* const*>, kMostTables> sCopied{}; // whose, in order; written under the lock
    constinit int sRequests = 0;

    constinit thread_local SWish* tWish = nullptr;

    /**
     * Under the lock.
     */
    void Point(
      const STable& table
    ) noexcept
    {
      for (int code = 0; code < kJumpTableSize; ++code) {
        std::atomic_ref<void*>(table.live[code])
          .store(sRequests > 0 ? table.stop : table.plain[code], std::memory_order_release);
      }
    }

    /**
     * Under the lock.
     */
    void Add(
      const STable& table
    ) noexcept
    {
      if (sTableCount < sTables.size()) {
        sTables[sTableCount++] = table;
        Point(table);
      }
    }
  } // namespace

  ThreadScope::ThreadScope(
    SWish& wish
  ) noexcept
    : mBefore(tWish)
  {
    tWish = &wish;
  }

  ThreadScope::~ThreadScope()
  {
    tWish = mBefore;
  }

  Request::Request(
    SWish& wish
  )
    : mWish(wish)
  {
    const std::lock_guard lock(sLock);
    mWish.wanted.store(true, std::memory_order_release);
    ++sRequests;
    for (std::size_t index = 0; index < sTableCount; ++index) {
      Point(sTables[index]);
    }
  }

  Request::~Request()
  {
    const std::lock_guard lock(sLock);
    mWish.wanted.store(false, std::memory_order_release);
    --sRequests;
    for (std::size_t index = 0; index < sTableCount; ++index) {
      Point(sTables[index]);
    }
  }

  void AddTable(
    void** const live,
    void* const* const plain,
    void* const stop
  )
  {
    const std::lock_guard lock(sLock);
    Add({live, plain, stop});
  }

  void* const* LiveTable(
    void* const* const plain,
    void* const stop
  )
  {
    for (std::size_t index = 0; index < sCopied.size(); ++index) {
      if (sCopied[index].load(std::memory_order_acquire) == plain) {
        return sCopies[index].data();
      }
    }
    const std::lock_guard lock(sLock);
    for (std::size_t index = 0; index < sCopied.size(); ++index) {
      void* const* const whose = sCopied[index].load(std::memory_order_relaxed);
      if (whose == plain) {
        return sCopies[index].data(); // another thread was first
      }
      if (whose == nullptr) {
        std::copy_n(plain, sCopies[index].size(), sCopies[index].begin());
        Add({sCopies[index].data(), plain, stop});
        sCopied[index].store(plain, std::memory_order_release);
        return sCopies[index].data();
      }
    }
    return plain; // not ended, which no form of the interpreter comes to
  }

  void Stop(
    lua_State* const state
  )
  {
    if (tWish == nullptr || !tWish->wanted.load(std::memory_order_acquire)) {
      return;
    }
    if (tWish->ended.fetch_add(1, std::memory_order_relaxed) == 0) {
      lua_Debug at{};
      if (lua_getstack(state, 0, &at) != 0 && lua_getinfo(state, "Sl", &at) != 0) {
        scfa::Warnf("A script was ended, because its game was left: %s(%d)", at.short_src, at.currentline);
      }
    }
    luaG_runerror(state, "ended, because the game was left");
  }

  int NextHookCount(
    lua_State* const state,
    const unsigned int* const pc
  )
  {
    if (tWish != nullptr && tWish->wanted.load(std::memory_order_acquire)) {
      state->ci->savedpc = pc;
      Stop(state);
    }
    return state->l_G->hookcount - 1;
  }
} // namespace lua::script_end
