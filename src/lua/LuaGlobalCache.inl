// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (lua_GlobalCache, 64-bit): a function's reads of globals remember the node that
// held the value: in the function's environment, or in the table that the environment's metatable has as `__index` (a
// script file's environment has the state's globals there). The next read of that global in the function takes the
// value from the node. Included by LuaObject.cpp before the code that changes tables; LeanTailShortGetGlobal
// (LuaExecuteTail.inl) has the read itself.
//
// `Proto::globalSlots` has the nodes, for one environment and one `global_State::globalEpoch`. A value may change
// at any time: the read takes what the node holds, and nil there means the usual lookup. What would make another node
// the right one starts a new epoch, and nothing remembered before counts:
// - a new key in the environment, its metatable or the table the nodes are in (`Table::gcFlags`, bit 7);
// - another metatable for such a table;
// - the end of a collection, before any address it frees is used again (the incremental collector: the flip).
// Another value of `__index` is seen by the read. A key that the environment has with nil is never remembered from
// `__index`. Switched off, the functions read what they remember until the next epoch. Each Lua state counts its own
// epochs, and its functions are its own, so states on other threads don't meet. None of it is in the memory Lua counts,
// and none is saved.

extern "C++" {
namespace global_reads
{
#if SCFA_ARCH_64BIT                                  // lua_GlobalCache
  constexpr std::uint32_t kSlotUnread = 0u;          // `Proto::globalSlots`: not looked at yet
  constexpr std::uint32_t kSlotNever = 1u;           // the usual lookup, until the next epoch
  constexpr std::uint32_t kLastEpoch = 0xFFFF'FFFFu; // counting ends here, and nothing is remembered in it
  constexpr std::uint32_t kFirstWait = 4u;
  constexpr std::uint32_t kOffWait = 64u; // reads of a function until it asks again whether the switch is on
  constexpr std::uint32_t kStartsPerStep = 16u; // so many fresh starts between two collections double the wait
  constexpr std::uint32_t kLongestStep = 10u;
  constexpr std::uint32_t kLongestAgain = 32u; // reads between two that ask in vain
  constexpr int kIndexEvent = 0; // `__index` in `global_State::tmname` and `Table::flags`

  static inline void Start(
    global_State* const g
  ) noexcept
  {
    g->globalEpoch = 1u;
    g->globalCollected = 1u;
    g->globalAgain = 0u;
  }

  static inline void Init(
    Proto* const proto
  ) noexcept
  {
    proto->globalWait = kFirstWait;
    proto->globalSlots = nullptr;
    proto->globalEnv = nullptr;
    proto->globalEpoch = 0u;
    proto->globalIndex = nullptr;
    proto->globalHandler = nullptr;
    proto->globalChecked = nullptr;
    proto->globalStarts = 0u;
  }

  /**
   * Leaves none: lua_GcCheck frees what is dead once on trial before lua_GcSweepAfter does.
   */
  static inline void Free(
    Proto* const proto
  ) noexcept
  {
    std::free(std::exchange(proto->globalSlots, nullptr));
  }

  /**
   * A new epoch. Without a branch, as NoteChanged: one would cost its callers their stored profile.
   */
  static inline void Forget(
    global_State* const g
  ) noexcept
  {
    g->globalEpoch += static_cast<std::uint32_t>(g->globalEpoch != kLastEpoch);
    g->globalCollected = g->globalEpoch;
  }

  /**
   * `table` gets a new key, and new nodes if it is full, or another metatable.
   */
  static inline void NoteChanged(
    global_State* const g,
    const Table* const table
  ) noexcept
  {
    static_assert(kTableReadByCache == 0x80u);
    g->globalEpoch +=
      static_cast<std::uint32_t>(table->gcFlags >> 7u) & static_cast<std::uint32_t>(g->globalEpoch != kLastEpoch);
  }

  /**
   * The value of constant `index` as remembered for the environment `known`; null: the usual lookup.
   */
  [[clang::always_inline]] static inline const TObject* Find(
    const global_State* const g,
    const Proto* const proto,
    const Table* const known,
    const Table* const env,
    const int index
  ) noexcept
  {
    if (known != env || proto->globalEpoch != g->globalEpoch) {
      return nullptr;
    }
    const std::uint32_t slot = proto->globalSlots[index];
    if (slot <= kSlotNever) {
      return nullptr;
    }
    if (
      const TObject* const handler = proto->globalIndex; handler != nullptr &&
      (handler->tt != LUA_TTABLE || static_cast<const Table*>(handler->value.p) != proto->globalHandler)
    ) [[unlikely]] {
      return nullptr;
    }
    const TObject* const value = static_cast<const TObject*>(lua::PointerFromBits(slot));
    return value->tt != LUA_TNIL ? value : nullptr;
  }

  /**
   * lua_GlobalCacheCheck: a remembered value against the lookup.
   */
  static void Check(
    lua_State* const L,
    const LClosure* const cl,
    const int index
  )
  {
    const Proto* const proto = cl->p;
    auto* const env = static_cast<Table*>(cl->g.value.p);
    const TObject* const found = Find(L->l_G, proto, proto->globalChecked, env, index);
    if (found == nullptr) {
      return;
    }
    const TObject* const key = &proto->k[index];
    const TObject* full = luaH_getstr(env, static_cast<TString*>(key->value.p));
    if (full->tt == LUA_TNIL) {
      full = luaV_index(L, &cl->g, key, 0); // runs no script when `found` is right
    }
    static std::atomic<std::uint64_t> sChecks{0};
    static std::atomic<int> sReports{0};
    if (const std::uint64_t checks = sChecks.fetch_add(1, std::memory_order_relaxed) + 1; checks % (1u << 20u) == 0u) {
      scfa::Logf("LUAGLOBALS checks=%llu", static_cast<unsigned long long>(checks));
    }
    if (full != found && sReports.fetch_add(1, std::memory_order_relaxed) < 50) {
      scfa::Logf("LUAGLOBALS mismatch: %s", static_cast<TString*>(key->value.p)->str);
    }
  }

  /**
   * Where a read of constant `index` finds its value, as `Proto::globalSlots` keeps it.
   */
  static std::uint32_t Look(
    lua_State* const L,
    Proto* const proto,
    Table* const env,
    const int index
  )
  {
    auto* const key = static_cast<TString*>(proto->k[index].value.p);
    const TObject* value = luaH_getstr(env, key);
    if (value->tt != LUA_TNIL) {
      env->gcFlags |= kTableReadByCache;
      return lua::PointerBits(value);
    }
    Table* const metatable = env->metatable;
    if (value != &luaO_nilobject || (metatable->flags & (1 << kIndexEvent)) != 0) {
      return kSlotNever;
    }
    const TObject* const handler = luaH_getstr(metatable, L->l_G->tmname[kIndexEvent]);
    if (handler->tt != LUA_TTABLE || (proto->globalIndex != nullptr && proto->globalIndex != handler)) {
      return kSlotNever;
    }
    auto* const globals = static_cast<Table*>(handler->value.p);
    value = luaH_getstr(globals, key);
    if (value->tt == LUA_TNIL || (proto->globalIndex != nullptr && proto->globalHandler != globals)) {
      return kSlotNever;
    }
    env->gcFlags |= kTableReadByCache;
    metatable->gcFlags |= kTableReadByCache;
    globals->gcFlags |= kTableReadByCache;
    proto->globalIndex = handler;
    proto->globalHandler = globals;
    return lua::PointerBits(value);
  }

  /**
   * A read of constant `index` that found nothing remembered, once `globalWait` has run out: remembers it. The wait
   * it sets counts this read too, which the usual lookup makes afterwards.
   */
  [[gnu::noinline, maybe_unused]] static void Note(
    lua_State* const L,
    const LClosure* const cl,
    const int index
  )
  {
    Proto* const proto = cl->p;
    global_State* const g = L->l_G;
    auto* const env = static_cast<Table*>(cl->g.value.p);
    if (!moho::lua_GlobalCache || g->globalEpoch == kLastEpoch) {
      proto->globalEnv = nullptr;
      proto->globalChecked = nullptr;
      proto->globalWait = kOffWait;
      return;
    }
    const bool started = proto->globalEnv != nullptr || proto->globalChecked != nullptr;
    const Table* const known = proto->globalEnv != nullptr ? proto->globalEnv : proto->globalChecked;
    if (started && (known != env || proto->globalEpoch != g->globalEpoch)) {
      // Starting over costs a write per constant: it waits until the function has read about as much again. Where
      // scripts change environments or metatables all the time, it waits longer and longer, until the next collection.
      proto->globalEnv = nullptr;
      proto->globalChecked = nullptr;
      proto->globalWait = 1u +
        ((1u + static_cast<std::uint32_t>(proto->sizek) / 8u)
         << std::min(proto->globalStarts / kStartsPerStep, kLongestStep));
      return;
    }
    proto->globalWait = 2u;
    if (!started) {
      const std::size_t bytes = static_cast<std::size_t>(proto->sizek) * sizeof(std::uint32_t);
      if (proto->globalSlots == nullptr) {
        proto->globalSlots = static_cast<std::uint32_t*>(std::malloc(bytes));
        if (proto->globalSlots == nullptr) {
          proto->globalWait = kOffWait;
          return;
        }
      }
      std::memset(proto->globalSlots, 0, bytes);
      proto->globalIndex = nullptr;
      proto->globalHandler = nullptr;
      proto->globalStarts = proto->globalEpoch < g->globalCollected ? 1u : proto->globalStarts + 1u;
      proto->globalEpoch = g->globalEpoch;
      (moho::lua_GlobalCacheCheck ? proto->globalChecked : proto->globalEnv) = env;
    }
    if (proto->globalChecked != nullptr) {
      Check(L, cl, index);
    }
    if (std::uint32_t& slot = proto->globalSlots[index]; slot == kSlotUnread) {
      slot = Look(L, proto, env, index);
      g->globalAgain = 0u;
    } else if (proto->globalChecked == nullptr) { // the check compares every read
      // Nothing to remember here: a nil, or a value further away. A function that reads only such asks more and more
      // seldom, after waits of different lengths, so that its other reads get their turn too.
      g->globalAgain = g->globalAgain % kLongestAgain + 1u;
      proto->globalWait = 1u + g->globalAgain;
    }
  }
#else
  static inline void Start(
    global_State*
  ) noexcept
  {}
  static inline void Free(
    Proto*
  ) noexcept
  {}
  static inline void Forget(
    global_State*
  ) noexcept
  {}
  static inline void NoteChanged(
    global_State*,
    const Table*
  ) noexcept
  {}
#endif
} // namespace global_reads
} // extern "C++"
