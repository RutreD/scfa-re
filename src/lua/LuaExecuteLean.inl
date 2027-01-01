// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (lua_LeanInterpreter): the lean form of luaV_execute, included
// by LuaObjectVm.inl after LuaExecute<kThreaded>, whose handlers it repeats. Off, nothing here
// runs.

/**
 * luaD_precall's numbers for a C function's frame: the stack slots it guarantees and its CallInfo::state.
 */
constexpr int kLeanMinCStackSlots = 20;
constexpr int kLeanFrameCFunction = 3;

extern "C++" {
/**
 * Added in our engine implementation (lua_LeanInterpreter): the first step of luaV_index(L, t, key, 0) for a string key
 * that table `t` itself does not hold.
 */
[[nodiscard]] static inline const TObject* LuaLeanIndexString(
  lua_State* const L,
  const TObject* const t,
  const TObject* const key,
  const TObject** const next
)
{
  constexpr int kNoIndexTagMethodFlag = 1 << kTmIndex;
  *next = nullptr;
  Table* const metatable = static_cast<Table*>(t->value.p)->metatable;
  if ((metatable->flags & kNoIndexTagMethodFlag) != 0) {
    return &luaO_nilobject;
  }
  const TObject* const handler = luaH_getstr(metatable, L->l_G->tmname[kTmIndex]);
  if (handler->tt == LUA_TNIL) {
    metatable->flags |= static_cast<int8_t>(kNoIndexTagMethodFlag);
    return &luaO_nilobject;
  }
  if (handler->tt != LUA_TTABLE) {
    return nullptr;
  }
  const TObject* const value = luaH_getstr(static_cast<Table*>(handler->value.p), static_cast<TString*>(key->value.p));
  if (value->tt != LUA_TNIL) {
    return value;
  }
  *next = handler;
  return nullptr;
}

/**
 * Added in our engine implementation (lua_LeanInterpreter): luaV_index(L, t, key, 0) for a
 * string key, through LuaLeanIndexString first. `savePc` runs before any call.
 */
template <typename SavePc>
[[nodiscard]] static inline const TObject* LuaLeanIndex(
  lua_State* const L,
  const TObject* const t,
  const TObject* const key,
  SavePc&& savePc
)
{
  if (moho::lua_LeanIndex) {
    const TObject* next = nullptr;
    if (const TObject* const value = LuaLeanIndexString(L, t, key, &next); value != nullptr) {
      if (moho::lua_LeanInterpreterCheck) {
        // An answer here came from table lookups only, so the full call repeats them without running
        // any Lua, and must find the same slot.
        const TObject* const reference = luaV_index(L, t, key, 0);
        static std::atomic<std::uint64_t> sLeanIndexChecks{0};
        const std::uint64_t checks = sLeanIndexChecks.fetch_add(1, std::memory_order_relaxed) + 1;
        if ((checks & ((1u << 20) - 1u)) == 0u) {
          scfa::Logf("LEANIDX checks=%llu", static_cast<unsigned long long>(checks));
        }
        if (reference != value) {
          // Plain on purpose: it only limits log lines, and an atomic costs the interpreter loop its stored profile.
          static int sLeanIndexBudget = 0;
          if (sLeanIndexBudget < 50) {
            ++sLeanIndexBudget;
            scfa::Logf(
              "LEANIDX mismatch: key %s lean %p full %p",
              static_cast<const TString*>(key->value.p)->str,
              static_cast<const void*>(value),
              static_cast<const void*>(reference)
            );
          }
        }
      }
      return value;
    }
    savePc();
    return (next != nullptr) ? luaV_index(L, next, key, 1) : luaV_index(L, t, key, 0);
  }
  savePc();
  return luaV_index(L, t, key, 0);
}

/**
 * Added in our engine implementation (lua_LeanInterpreter): luaV_execute's body with the handlers of LuaExecute<true>
 * (lua_ThreadedDispatch), arranged so the work around each instruction is smaller: - `pc`, `base`.
 * kHookTable (lua_LeanHookTable): the dispatch reads a table that sends every opcode to the hooks while one is set.
 * kResume: the frame runs already, go on at its savedpc. A form of its own, so that the loop stays as it is.
 * kCheck with kResume, which nothing else combines, is the form for a watched state (LuaScriptWatch.h). It has no
 * parameter of its own, because the stored profiles know the other forms by their names.
 */
template <bool kCheckOrWatched, bool kHookTable, bool kResumeOrWatched = false>
TObject* LuaExecuteLean(
  lua_State* const L
)
{
  constexpr bool kWatched = kCheckOrWatched && kResumeOrWatched;
  constexpr bool kCheck = kCheckOrWatched && !kWatched;
  constexpr bool kResume = kResumeOrWatched && !kWatched;

  global_State* const G = L->l_G;
  lua_State* const previousActiveThread = G->lstate;

  // As LuaExecute: `lstate` goes back to the previous thread on every exit, errors included.
  struct ActiveThreadGuard
  {
    global_State* g;
    lua_State* previous;
    ~ActiveThreadGuard()
    {
      g->lstate = previous;
    }
  } const activeThreadGuard{G, previousActiveThread};

  G->lstate = L;

  static_assert(kOpClosure + 1 == 39 && kLuaSizeOp == 6);
  // clang-format off
  static void* const kTargets[64] = {
    &&op_Move,      &&op_LoadK,    &&op_LoadBool, &&op_LoadNil,  &&op_GetUpval, &&op_GetGlobal, &&op_GetTable,
    &&op_SetGlobal, &&op_SetUpval, &&op_SetTable, &&op_NewTable, &&op_Self,     &&op_Add,       &&op_Sub,
    &&op_Mul,       &&op_Div,      &&op_BAnd,     &&op_BOr,      &&op_BShl,     &&op_BShr,      &&op_BXor,
    &&op_Unm,       &&op_Not,      &&op_Concat,   &&op_Jmp,      &&op_Eq,       &&op_Lt,        &&op_Le,
    &&op_Test,      &&op_Call,     &&op_TailCall, &&op_Return,   &&op_ForLoop,  &&op_TForLoop,  &&op_TForPrep,
    &&op_SetList,   &&op_SetListO, &&op_Close,    &&op_Closure,
#define SCFA_LUA_JOINED_LABEL(name, handler, opcode) &&op_##handler, // lua_JoinedOps: the first of them alone
    SCFA_LUA_JOINED_OPS(SCFA_LUA_JOINED_LABEL)
#undef SCFA_LUA_JOINED_LABEL
    &&op_Default,
  };
  // clang-format on
  // Every opcode to lean_hook: the table the dispatch reads while a line or count hook is set, so the
  // dispatch itself never tests the hook mask. Hooks change only inside calls out of the interpreter,
  // and every call out ends in SCFA_LEAN_RELOAD.
  static void* const kHookTargets[64] = {
#define SCFA_LEAN_HOOK8                                                                                                \
  &&lean_hook, &&lean_hook, &&lean_hook, &&lean_hook, &&lean_hook, &&lean_hook, &&lean_hook, &&lean_hook
    SCFA_LEAN_HOOK8,
    SCFA_LEAN_HOOK8,
    SCFA_LEAN_HOOK8,
    SCFA_LEAN_HOOK8,
    SCFA_LEAN_HOOK8,
    SCFA_LEAN_HOOK8,
    SCFA_LEAN_HOOK8,
    SCFA_LEAN_HOOK8,
#undef SCFA_LEAN_HOOK8
  };

  // What the dispatch reads without a hook: a table that another thread can point at lean_hook, a watched state's or
  // the one of all other states (LuaScriptEnd.h). No branch more here or at lean_hook than a recorded profile of this
  // function has: the compiler drops one whose branches differ.
  void* const* const targets =
    kWatched ? lua::script_watch::JumpTable(kTargets, &&lean_hook) : lua::script_end::LiveTable(kTargets, &&lean_hook);

  LClosure* cl = nullptr;
  void* const* dispatch = kTargets;
  const Instruction* pc = nullptr;
  TObject* k = nullptr;
  StkId base = nullptr;
  StkId ra = nullptr;
  Instruction i = 0;
  int oldline = -1;

// The instruction being run is at pc - 1 in every handler until it changes pc.
#define SCFA_LEAN_SAVEPC() (L->ci->savedpc = pc - 1)
#define SCFA_LEAN_RB() (base + LuaGetArgB(i))
#define SCFA_LEAN_RKB() ((LuaGetArgB(i) >= kLuaMaxStack) ? &k[LuaGetArgB(i) - kLuaMaxStack] : &base[LuaGetArgB(i)])
#define SCFA_LEAN_RKC() ((LuaGetArgC(i) >= kLuaMaxStack) ? &k[LuaGetArgC(i) - kLuaMaxStack] : &base[LuaGetArgC(i)])
#define SCFA_LEAN_NEXT()                                                                                               \
  do {                                                                                                                 \
    i = *pc++;                                                                                                         \
    if constexpr (kCheck) {                                                                                            \
      L->ci->reserved3 = static_cast<std::int32_t>(pc - cl->p->code);                                                  \
    }                                                                                                                  \
    if constexpr (!kHookTable) {                                                                                       \
      if ((G->hookmask & (kHookMaskLine | kHookMaskCount)) != 0) {                                                     \
        goto lean_hook;                                                                                                \
      }                                                                                                                \
    }                                                                                                                  \
    ra = base + LuaGetArgA(i);                                                                                         \
    goto*(kHookTable ? dispatch : kTargets)[LuaGetOpcode(i)];                                                          \
  } while (false)
// After any call out of the interpreter: the stack may have moved and a hook may have been set or cleared.
#define SCFA_LEAN_RELOAD()                                                                                             \
  do {                                                                                                                 \
    base = L->base;                                                                                                    \
    dispatch = ((G->hookmask & (kHookMaskLine | kHookMaskCount)) != 0) ? kHookTargets : targets;                       \
  } while (false)

  if constexpr (kResume) {
    goto retentry;
  }

callentry: // a fresh call: the call hook sees it before the first instruction
  if ((G->hookmask & kHookMaskCall) != 0) {
    luaD_callhook(L, kHookEventCall, -1);
  }

retentry: // resuming: the frame is already set up
  cl = &static_cast<GCObject*>(L->base[-1].value.p)->cl.l;
  pc = L->ci->savedpc;
  k = cl->p->k;
  oldline = -1;
  SCFA_LEAN_RELOAD();
  L->ci->pc = nullptr; // the crash handler reads savedpc (see above)
  if constexpr (kCheck) {
    L->ci->reserved3 = 0; // no instruction run yet in this activation
  }
  SCFA_LEAN_NEXT();

lean_hook: // LuaExecute's line and count hooks, for the instruction just fetched (only while one is set)
  if constexpr (kWatched) {
    if (lua::script_watch::StopWanted()) {
      SCFA_LEAN_SAVEPC();
      lua::script_watch::Stop(L); // an error, or nothing
    }
    if ((G->hookmask & (kHookMaskLine | kHookMaskCount)) == 0) {
      SCFA_LEAN_RELOAD();
      ra = base + LuaGetArgA(i);
      goto* kTargets[LuaGetOpcode(i)];
    }
  }
  // Also ends the script when it has to end (LuaScriptEnd.h), which sends every instruction here with no hook set too;
  // nothing reads the count then.
  G->hookcount = lua::script_end::NextHookCount(L, pc - 1);
  if (G->hookcount == 0 || (G->hookmask & kHookMaskLine) != 0) {
    L->ci->savedpc = pc - 1;

    if ((G->hookmask & kHookMaskCount) != 0 && G->hookcount == 0) {
      G->hookcount = G->basehookcount;
      luaD_callhook(L, kHookEventCount, -1);
    } else if ((G->hookmask & kHookMaskLine) != 0) {
      const CallInfo* const ci = L->ci;
      const Proto* const p = static_cast<GCObject*>(ci->base[-1].value.p)->cl.l.p;
      const int line = (p->lineinfo != nullptr) ? p->lineinfo[ci->savedpc - p->code] : 0;
      if (line != oldline) {
        oldline = line;
        luaD_callhook(L, kHookEventLine, line);
      }
    }

    if (L->ci->state == kFrameSuspended) { // did the hook yield?
      G->lstate = previousActiveThread;
      return nullptr;
    }
  }
  SCFA_LEAN_RELOAD();
  ra = base + LuaGetArgA(i);
  goto* kTargets[LuaGetOpcode(i)];

#define SCFA_LEAN_OP(name) op_##name:
#define SCFA_LEAN_ALSO(name) op_##name:
#define SCFA_LEAN_END
#define SCFA_LEAN_LEAVE() (G->lstate = previousActiveThread)
#define SCFA_LEAN_CALLENTRY() goto callentry
#define SCFA_LEAN_RETENTRY() goto retentry
#define SCFA_LEAN_INDEX(object)                                                                                        \
  LuaLeanIndex(L, object, key, [&] {                                                                                   \
    SCFA_LEAN_SAVEPC();                                                                                                \
  })
#include "LuaLeanHandlers.inl"
#undef SCFA_LEAN_OP
#undef SCFA_LEAN_ALSO
#undef SCFA_LEAN_END
#undef SCFA_LEAN_LEAVE
#undef SCFA_LEAN_CALLENTRY
#undef SCFA_LEAN_RETENTRY
#undef SCFA_LEAN_INDEX
#undef SCFA_LEAN_RELOAD
#undef SCFA_LEAN_NEXT
#undef SCFA_LEAN_RKC
#undef SCFA_LEAN_RKB
#undef SCFA_LEAN_RB
#undef SCFA_LEAN_SAVEPC
}
} // extern "C++"
