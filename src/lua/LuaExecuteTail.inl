// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (lua_TailDispatch): the lean interpreter with a function for each instruction,
// which ends in a jump to the next one's. The interpreter's state is the arguments, so it stays in registers from one
// handler to the next, and a handler that calls out keeps only what it needs itself. Included by LuaObjectVm.inl after
// LuaExecuteLean.inl. A line or count hook makes the loop take over (LuaExecuteLean), until this call into Lua ends.
// A watched state (LuaScriptWatch.h) runs the same functions from a jump table of its own.

#if (SCFA_ARCH_X64 || SCFA_ARCH_ARM64) && __has_cpp_attribute(clang::preserve_none) &&                                 \
  __has_cpp_attribute(clang::musttail)
#define SCFA_LUA_TAIL_DISPATCH 1 // lua_TailDispatch

extern "C++" {
#define SCFA_LEAN_PARAMS                                                                                               \
  [[maybe_unused]] lua_State *const L, [[maybe_unused]] const Instruction *pc, [[maybe_unused]] StkId base,            \
    [[maybe_unused]] TObject *const k, [[maybe_unused]] LClosure *const cl, [[maybe_unused]] const void *dispatch,     \
    [[maybe_unused]] Instruction i
#define SCFA_LEAN_ARGS L, pc, base, k, cl, dispatch, i
// Never one inside another: a rare handler in a short one makes that keep values on the C stack.
#define SCFA_LEAN_FUNCTION(name)                                                                                       \
  [[clang::preserve_none, gnu::noinline]] static TObject* LeanTail##name(SCFA_LEAN_PARAMS)

SCFA_LEAN_FUNCTION(Move);
SCFA_LEAN_FUNCTION(LoadK);
SCFA_LEAN_FUNCTION(LoadBool);
SCFA_LEAN_FUNCTION(LoadNil);
SCFA_LEAN_FUNCTION(GetUpval);
SCFA_LEAN_FUNCTION(GetGlobal);
SCFA_LEAN_FUNCTION(GetTable);
SCFA_LEAN_FUNCTION(SetGlobal);
SCFA_LEAN_FUNCTION(SetUpval);
SCFA_LEAN_FUNCTION(SetTable);
SCFA_LEAN_FUNCTION(NewTable);
SCFA_LEAN_FUNCTION(Self);
SCFA_LEAN_FUNCTION(Add);
SCFA_LEAN_FUNCTION(Sub);
SCFA_LEAN_FUNCTION(Mul);
SCFA_LEAN_FUNCTION(Div);
SCFA_LEAN_FUNCTION(BAnd);
SCFA_LEAN_FUNCTION(Unm);
SCFA_LEAN_FUNCTION(Not);
SCFA_LEAN_FUNCTION(Concat);
SCFA_LEAN_FUNCTION(Jmp);
SCFA_LEAN_FUNCTION(Eq);
SCFA_LEAN_FUNCTION(Lt);
SCFA_LEAN_FUNCTION(Le);
SCFA_LEAN_FUNCTION(Test);
SCFA_LEAN_FUNCTION(Call);
SCFA_LEAN_FUNCTION(Return);
SCFA_LEAN_FUNCTION(ForLoop);
SCFA_LEAN_FUNCTION(TForLoop);
SCFA_LEAN_FUNCTION(TForPrep);
SCFA_LEAN_FUNCTION(SetList);
SCFA_LEAN_FUNCTION(Close);
SCFA_LEAN_FUNCTION(Closure);
SCFA_LEAN_FUNCTION(Default);
SCFA_LEAN_FUNCTION(ShortGetUpval);
SCFA_LEAN_FUNCTION(ShortGetGlobal);
SCFA_LEAN_FUNCTION(NextGetGlobal);
SCFA_LEAN_FUNCTION(NoteGetGlobal);
SCFA_LEAN_FUNCTION(ShortGetTable);
SCFA_LEAN_FUNCTION(NextGetTable);
SCFA_LEAN_FUNCTION(AbsentGetTable);
SCFA_LEAN_FUNCTION(ShortSetTable);
SCFA_LEAN_FUNCTION(ShortSelf);
SCFA_LEAN_FUNCTION(NextSelf);
SCFA_LEAN_FUNCTION(ShortAdd);
SCFA_LEAN_FUNCTION(ShortSub);
SCFA_LEAN_FUNCTION(ShortMul);
SCFA_LEAN_FUNCTION(ShortDiv);
SCFA_LEAN_FUNCTION(ShortEq);
SCFA_LEAN_FUNCTION(ShortLt);
SCFA_LEAN_FUNCTION(ShortLe);
SCFA_LEAN_FUNCTION(ShortCall);
SCFA_LEAN_FUNCTION(ShortReturn);
SCFA_LEAN_FUNCTION(ShortForLoop);
SCFA_LEAN_FUNCTION(ShortTForLoop);
SCFA_LEAN_FUNCTION(ShortTForPrep);
SCFA_LEAN_FUNCTION(MissedName);
SCFA_LEAN_FUNCTION(EngineCall);
SCFA_LEAN_FUNCTION(EngineCallFramed);
SCFA_LEAN_FUNCTION(InPlaceType);
SCFA_LEAN_FUNCTION(InPlaceNext);
SCFA_LEAN_FUNCTION(InPlacePairs);
SCFA_LEAN_FUNCTION(InPlaceMath);
SCFA_LEAN_FUNCTION(InPlaceMost);
SCFA_LEAN_FUNCTION(Hook);
SCFA_LEAN_FUNCTION(CallEntry);
SCFA_LEAN_FUNCTION(RetEntry);
SCFA_LEAN_FUNCTION(WatchedCall);
SCFA_LEAN_FUNCTION(WatchedStop);
SCFA_LEAN_FUNCTION(EndScript);
#define SCFA_LUA_JOINED_DECLARE(name, handler, opcode) SCFA_LEAN_FUNCTION(Joined##name);
SCFA_LUA_JOINED_OPS(
  SCFA_LUA_JOINED_DECLARE
)
#undef SCFA_LUA_JOINED_DECLARE
using LeanTailFunction = decltype(&LeanTailMove);

// clang-format off
static constexpr LeanTailFunction kLeanTailTargets[64] = {
  &LeanTailMove,           &LeanTailLoadK,         &LeanTailLoadBool,     &LeanTailLoadNil,  &LeanTailShortGetUpval,
  &LeanTailShortGetGlobal, &LeanTailShortGetTable, &LeanTailSetGlobal,    &LeanTailSetUpval, &LeanTailShortSetTable,
  &LeanTailNewTable,       &LeanTailShortSelf,     &LeanTailShortAdd,     &LeanTailShortSub, &LeanTailShortMul,
  &LeanTailShortDiv,       &LeanTailBAnd,          &LeanTailBAnd,         &LeanTailBAnd,     &LeanTailBAnd,
  &LeanTailBAnd,           &LeanTailUnm,           &LeanTailNot,          &LeanTailConcat,   &LeanTailJmp,
  &LeanTailShortEq,        &LeanTailShortLt,       &LeanTailShortLe,      &LeanTailTest,     &LeanTailShortCall,
  &LeanTailCall,           &LeanTailShortReturn,   &LeanTailShortForLoop, &LeanTailShortTForLoop, &LeanTailShortTForPrep,
  &LeanTailSetList,        &LeanTailSetList,       &LeanTailClose,        &LeanTailClosure,
#define SCFA_LUA_JOINED_TARGET(name, handler, opcode) &LeanTailJoined##name,
  SCFA_LUA_JOINED_OPS(SCFA_LUA_JOINED_TARGET)
#undef SCFA_LUA_JOINED_TARGET
  &LeanTailDefault,
};
// clang-format on
// What the dispatch reads: the same, except while the scripts of a simulation that nobody waits for have to end
// (LuaScriptEnd.h).
alignas(64) static constinit std::array<LeanTailFunction, lua::script_end::kJumpTableSize> gLeanTailLive = [] {
  std::array<LeanTailFunction, lua::script_end::kJumpTableSize> targets{};
  std::copy_n(kLeanTailTargets, targets.size(), targets.begin());
  return targets;
}();
// Every instruction to LeanTailHook: what the dispatch reads after each call while a hook is set, and in a watched
// state, where that function goes on with the watched table. So the other states test nothing more, also not at a call
// of a script function or a return from one.
static constexpr LeanTailFunction kLeanTailHookTargets[64] = {
  &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook,
  &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook,
  &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook,
  &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook,
  &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook,
  &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook,
  &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook,
  &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook,
  &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook, &LeanTailHook,
  &LeanTailHook,
};
static constexpr int kHookMaskNotPlain = 0xFF; // any hook, and kWatchedBit

// The watched table's plain form: a call of an engine function is noted for the thread that watches.
static constexpr auto kLeanTailWatchedTargets = [] {
  std::array<LeanTailFunction, lua::script_watch::kJumpTableSize> targets{};
  for (std::size_t code = 0; code < targets.size(); ++code) { // no joined ones: each call has to be seen
    targets[code] = kLeanTailTargets[lua::joined_ops::kPlainOpcode[code]];
  }
  targets[kOpCall] = &LeanTailWatchedCall;
  targets[kOpTailCall] = &LeanTailWatchedCall;
  return targets;
}();
static constinit thread_local const void* gLeanTailWatched = nullptr; // set by LuaExecuteWatched

#define SCFA_LEAN_NEXT()                                                                                               \
  do {                                                                                                                 \
    i = *pc++;                                                                                                         \
    [[clang::musttail]] return static_cast<const LeanTailFunction*>(dispatch)[LuaGetOpcode(i)](SCFA_LEAN_ARGS);        \
  } while (false)
#define SCFA_LEAN_RELOAD()                                                                                             \
  do {                                                                                                                 \
    base = L->base;                                                                                                    \
    dispatch = ((L->l_G->hookmask & kHookMaskNotPlain) != 0) ? kLeanTailHookTargets : gLeanTailLive.data();            \
  } while (false)
#define SCFA_LEAN_SAVEPC() (L->ci->savedpc = pc - 1)
#define SCFA_LEAN_RB() (base + LuaGetArgB(i))
#define SCFA_LEAN_RKB() ((LuaGetArgB(i) >= kLuaMaxStack) ? &k[LuaGetArgB(i) - kLuaMaxStack] : &base[LuaGetArgB(i)])
#define SCFA_LEAN_RKC() ((LuaGetArgC(i) >= kLuaMaxStack) ? &k[LuaGetArgC(i) - kLuaMaxStack] : &base[LuaGetArgC(i)])
#define SCFA_LEAN_LEAVE() ((void)0) // LuaExecuteTail puts `lstate` back
#define SCFA_LEAN_CALLENTRY() [[clang::musttail]] return LeanTailCallEntry(SCFA_LEAN_ARGS)
#define SCFA_LEAN_RETENTRY() [[clang::musttail]] return LeanTailRetEntry(SCFA_LEAN_ARGS)
#define SCFA_LEAN_INDEX(object) LeanTailIndex(L, object, key, pc)
#define SCFA_LEAN_OP(name)                                                                                             \
  SCFA_LEAN_FUNCTION(name)                                                                                             \
  {                                                                                                                    \
    [[maybe_unused]] constexpr bool kCheck = false;                                                                    \
    [[maybe_unused]] constexpr bool kWatched = false;                                                                  \
    [[maybe_unused]] const global_State* const G = L->l_G;                                                             \
    [[maybe_unused]] const StkId ra = base + LuaGetArgA(i);
#define SCFA_LEAN_ALSO(name)
#define SCFA_LEAN_END }

/**
 * LuaLeanIndex apart from the handlers, which then keep nothing across a call on their fast path.
 */
[[gnu::noinline]] static const TObject* LeanTailIndex(
  lua_State* const L,
  const TObject* const t,
  const TObject* const key,
  const Instruction* const pc
)
{
  return LuaLeanIndex(L, t, key, [&] {
    SCFA_LEAN_SAVEPC();
  });
}

#include "LuaLeanHandlers.inl"

// ---- lua_NameRecords (LuaNameRecords.h): `k` is a function's runConstants here, with the records in front of it.

using lua::name_records::SRecord;

[[nodiscard, clang::always_inline]] static inline SRecord& LeanNamed(
  TObject* const k,
  const int constant
) noexcept
{
  return lua::name_records::Of(k, constant);
}

/**
 * luaH_getstr for a string whose hash is at hand; null when no node has it.
 */
[[nodiscard, clang::always_inline]] static inline const TObject* LeanFindName(
  const Table* const table,
  const std::uint32_t name,
  const std::uint32_t hash
) noexcept
{
  const Node* node = static_cast<const Node*>(table->node) + (hash & LuaHashMask(table));
  while (static_cast<std::uint32_t>(node->KeyValue().b) != name || !node->KeyIs(LUA_TSTRING)) {
    node = node->Next();
    if (node == nullptr) {
      return nullptr;
    }
  }
  return &node->i_val;
}

// ---- the most-run instructions in their usual case, with no call: each tests everything before it writes, and what it
// doesn't take goes to the shared handler, which starts over.

#define SCFA_LEAN_SHORT(name)                                                                                          \
  SCFA_LEAN_FUNCTION(Short##name)                                                                                      \
  {                                                                                                                    \
    [[maybe_unused]] const StkId ra = base + LuaGetArgA(i);
#define SCFA_LEAN_SHARED(name) [[clang::musttail]] return LeanTail##name(SCFA_LEAN_ARGS)

SCFA_LEAN_SHORT(
  GetUpval
)
const int upIndex = LuaGetArgB(i);
if (upIndex >= static_cast<int>(cl->nupvalues) || cl->upvals[upIndex] == nullptr) [[unlikely]] {
  SCFA_LEAN_SHARED(GetUpval);
}
*ra = *cl->upvals[upIndex]->v;
SCFA_LEAN_NEXT();
}

// A table read: `Short` finds a string key in the table itself, `Next` in its `__index` table or a number key in the
// array, and the shared handler does the rest.
#define SCFA_LEAN_NEXT_STEP(name)                                                                                      \
  SCFA_LEAN_FUNCTION(Next##name)                                                                                       \
  {                                                                                                                    \
    [[maybe_unused]] const StkId ra = base + LuaGetArgA(i);
#define SCFA_LEAN_GO_NEXT(name) [[clang::musttail]] return LeanTailNext##name(SCFA_LEAN_ARGS)

/**
 * lua_DeepIndex: the rest of luaV_index for a name that `handler`, an `__index` table, lacks: the tables behind it, or
 * nil at their end. Null, with nothing done, for another kind of handler and for a chain so long that it may be a ring.
 */
[[nodiscard, gnu::noinline]] static const TObject* LeanDeepIndex(
  const lua_State* const L,
  const Table* handler,
  const std::uint32_t name,
  const std::uint32_t hash
) noexcept
{
  constexpr int kNoIndexTagMethodFlag = 1 << kTmIndex;
  constexpr int kMostTables = 16; // luaV_gettable's own limit is 100
  if (!moho::lua_DeepIndex) {
    return nullptr;
  }
  for (int table = 0; table < kMostTables; ++table) {
    Table* const metatable = handler->metatable;
    if ((metatable->flags & kNoIndexTagMethodFlag) != 0) {
      return &luaO_nilobject;
    }
    const TObject* const next = luaH_getstr(metatable, L->l_G->tmname[kTmIndex]);
    if (next->tt != LUA_TTABLE) {
      return nullptr; // none: the shared way notes that in the metatable's flags
    }
    handler = static_cast<const Table*>(next->value.p);
    if (const TObject* const value = LeanFindName(handler, name, hash); value != nullptr && value->tt != LUA_TNIL) {
      return value;
    }
  }
  return nullptr;
}

/**
 * The value of a string key that `t` itself lacks, from its `__index` tables; null when that takes another way.
 */
[[clang::always_inline]] static inline const TObject* LeanNextIndex(
  lua_State* const L,
  const TObject* const t,
  const TObject* const key
)
{
  const TObject* next = nullptr;
  const TObject* const value = moho::lua_LeanIndex ? LuaLeanIndexString(L, t, key, &next) : nullptr;
  if (value != nullptr || next == nullptr) {
    return value;
  }
  const auto hash = static_cast<std::uint32_t>(static_cast<const TString*>(key->value.p)->hash);
  return LeanDeepIndex(L, static_cast<const Table*>(next->value.p), static_cast<std::uint32_t>(key->value.b), hash);
}

/**
 * The same for a name with a record.
 */
[[clang::always_inline]] static inline const TObject* LeanNextIndex(
  lua_State* const L,
  const TObject* const t,
  const SRecord& named
)
{
  constexpr int kNoIndexTagMethodFlag = 1 << kTmIndex;
  Table* const metatable = static_cast<Table*>(t->value.p)->metatable;
  if ((metatable->flags & kNoIndexTagMethodFlag) != 0) {
    return moho::lua_LeanIndex ? &luaO_nilobject : nullptr;
  }
  const TObject* const handler = luaH_getstr(metatable, L->l_G->tmname[kTmIndex]);
  if (handler->tt != LUA_TTABLE || !moho::lua_LeanIndex) {
    return nullptr;
  }
  const auto* const from = static_cast<const Table*>(handler->value.p);
  const TObject* const value = LeanFindName(from, named.name, named.hash);
  return value != nullptr && value->tt != LUA_TNIL ? value : LeanDeepIndex(L, from, named.name, named.hash);
}

// A global: `Short` takes it from the node that an earlier read remembered (lua_GlobalCache, LuaGlobalCache.inl),
// `Next` looks it up, and every so often `Note` has the function remember where.
SCFA_LEAN_SHORT(
  GetGlobal
)
const Proto* const proto = cl->p;
const TObject* const value =
  global_reads::Find(L->l_G, proto, proto->globalEnv, static_cast<Table*>(cl->g.value.p), LuaGetArgBx(i));
if (value == nullptr) {
  SCFA_LEAN_GO_NEXT(GetGlobal);
}
*ra = *value;
SCFA_LEAN_NEXT();
}

SCFA_LEAN_NEXT_STEP(
  GetGlobal
)
if (--cl->p->globalWait == 0u) [[unlikely]] {
  [[clang::musttail]] return LeanTailNoteGetGlobal(SCFA_LEAN_ARGS);
}
const TObject* const key = &k[LuaGetArgBx(i)];
const TObject* value = luaH_getstr(static_cast<Table*>(cl->g.value.p), static_cast<TString*>(key->value.p));
if (value->tt == LUA_TNIL) {
  value = LeanNextIndex(L, &cl->g, key);
  if (value == nullptr) [[unlikely]] {
    SCFA_LEAN_SHARED(GetGlobal);
  }
}
*ra = *value;
SCFA_LEAN_NEXT();
}

SCFA_LEAN_FUNCTION(
  NoteGetGlobal
)
{
  global_reads::Note(L, cl, LuaGetArgBx(i));
  [[clang::musttail]] return LeanTailNextGetGlobal(SCFA_LEAN_ARGS);
}

SCFA_LEAN_SHORT(
  GetTable
)
const TObject* const table = SCFA_LEAN_RB();
const TObject* const key = SCFA_LEAN_RKC();
if (table->tt != LUA_TTABLE || key->tt != LUA_TSTRING) {
  SCFA_LEAN_GO_NEXT(GetTable);
}
const TObject* const value = luaH_getstr(static_cast<Table*>(table->value.p), static_cast<TString*>(key->value.p));
if (value->tt == LUA_TNIL) {
  SCFA_LEAN_GO_NEXT(GetTable);
}
*ra = *value;
SCFA_LEAN_NEXT();
}

SCFA_LEAN_NEXT_STEP(
  GetTable
)
const TObject* const table = SCFA_LEAN_RB();
const TObject* const key = SCFA_LEAN_RKC();
if (table->tt != LUA_TTABLE) [[unlikely]] {
  [[clang::musttail]] return LeanTailAbsentGetTable(SCFA_LEAN_ARGS);
}
const int constant = LuaGetArgC(i) - kLuaMaxStack;
const TObject* const value = (constant >= 0 && LeanNamed(k, constant).name != 0u)
  ? LeanNextIndex(L, table, LeanNamed(k, constant))
  : (key->tt == LUA_TSTRING) ? LeanNextIndex(L, table, key)
                             : LuaArraySlot(static_cast<Table*>(table->value.p), key);
if (value == nullptr || (value->tt == LUA_TNIL && key->tt != LUA_TSTRING)) {
  [[clang::musttail]] return LeanTailAbsentGetTable(SCFA_LEAN_ARGS);
}
*ra = *value;
SCFA_LEAN_NEXT();
}

/**
 * A number key that isn't in the array, or any of nil: nil, when nothing behind the table has an `__index`.
 */
SCFA_LEAN_FUNCTION(
  AbsentGetTable
)
{
  constexpr int kNoIndexTagMethodFlag = 1 << kTmIndex;
  const TObject* const table = SCFA_LEAN_RB();
  const TObject* const key = SCFA_LEAN_RKC();
  // What nil has by its type stands in for it. As in luaV_getnotable, an `__index` in that itself isn't asked.
  const TObject* const asked = table->tt == LUA_TNIL ? &L->l_G->_defaultmetatypes[LUA_TNIL] : table;
  if (asked->tt != LUA_TTABLE || key->tt != LUA_TNUMBER) {
    SCFA_LEAN_SHARED(GetTable);
  }
  auto* const from = static_cast<Table*>(asked->value.p);
  const TObject* value = LuaArraySlot(from, key);
  if (value == nullptr) {
    // lua_QuickTables: a script that looks for something around a place asks for the next number next, whose node lies
    // elsewhere.
    if (moho::lua_QuickTables) {
      __builtin_prefetch(LuaNumberMainNode(from, key->value.n + 1.0f));
    }
    value = LuaNumberNode(from, key->value.n);
  }
  if (value->tt == LUA_TNIL && (from->metatable->flags & kNoIndexTagMethodFlag) == 0) {
    SCFA_LEAN_SHARED(GetTable);
  }
  base[LuaGetArgA(i)] = *value;
  SCFA_LEAN_NEXT();
}

SCFA_LEAN_SHORT(
  Self
)
const TObject* const object = SCFA_LEAN_RB();
const int constant = LuaGetArgC(i) - kLuaMaxStack; // its key is always one
if (object->tt != LUA_TTABLE || constant < 0 || LeanNamed(k, constant).name == 0u) {
  SCFA_LEAN_SHARED(Self);
}
const SRecord& named = LeanNamed(k, constant);
const TObject* const value = LeanFindName(static_cast<Table*>(object->value.p), named.name, named.hash);
if (value == nullptr || value->tt == LUA_TNIL) {
  SCFA_LEAN_GO_NEXT(Self);
}
ra[1] = *object;
*ra = *value;
SCFA_LEAN_NEXT();
}

SCFA_LEAN_NEXT_STEP(
  Self
)
const TObject* const object = SCFA_LEAN_RB();
const TObject* const value = LeanNextIndex(L, object, LeanNamed(k, LuaGetArgC(i) - kLuaMaxStack));
if (value == nullptr) {
  SCFA_LEAN_SHARED(Self);
}
ra[1] = *object;
*ra = *value;
SCFA_LEAN_NEXT();
}

#undef SCFA_LEAN_NEXT_STEP
#undef SCFA_LEAN_GO_NEXT

SCFA_LEAN_SHORT(
  SetTable
)
const TObject* const key = SCFA_LEAN_RKB();
if (ra->tt == LUA_TTABLE) [[likely]] {
  Table* const h = static_cast<Table*>(ra->value.p);
  const int constant = LuaGetArgB(i) - kLuaMaxStack;
  TObject* const slot = (constant >= 0 && LeanNamed(k, constant).name != 0u)
    ? const_cast<TObject*>(LeanFindName(h, LeanNamed(k, constant).name, LeanNamed(k, constant).hash))
    : (key->tt == LUA_TSTRING) ? const_cast<TObject*>(luaH_getstr(h, static_cast<TString*>(key->value.p)))
                               : LuaArraySlot(h, key);
  // Nothing to tell a collector: LuaTableWritten and LuaGcBarrierTable would do nothing.
  if (slot != nullptr && slot->tt != LUA_TNIL && (h->gcFlags & 1u) != 0u && (h->marked & lua::igc::kBlack) == 0u)
    [[likely]] {
    h->flags = 0;
    *slot = *SCFA_LEAN_RKC();
    SCFA_LEAN_NEXT();
  }
}
SCFA_LEAN_SHARED(SetTable);
}

#define SCFA_LEAN_SHORT_MATH(name, ...)                                                                                \
  SCFA_LEAN_SHORT(name)                                                                                                \
  const TObject* const b = SCFA_LEAN_RKB();                                                                            \
  const TObject* const c = SCFA_LEAN_RKC();                                                                            \
  if (b->tt != LUA_TNUMBER || c->tt != LUA_TNUMBER) [[unlikely]] {                                                     \
    SCFA_LEAN_SHARED(name);                                                                                            \
  }                                                                                                                    \
  ra->value.n = platform::ScriptResult(__VA_ARGS__);                                                                   \
  ra->tt = LUA_TNUMBER;                                                                                                \
  SCFA_LEAN_NEXT();                                                                                                    \
  }
SCFA_LEAN_SHORT_MATH(
  Add,
  c->value.n + b->value.n,
  c->value.n,
  b->value.n
)
SCFA_LEAN_SHORT_MATH(
  Sub,
  b->value.n - c->value.n,
  b->value.n,
  c->value.n
)
SCFA_LEAN_SHORT_MATH(
  Mul,
  c->value.n * b->value.n,
  c->value.n,
  b->value.n
)
SCFA_LEAN_SHORT_MATH(
  Div,
  b->value.n / c->value.n,
  b->value.n,
  c->value.n
)
#undef SCFA_LEAN_SHORT_MATH

#if defined(TRACY_ENABLE) // luaD_precall has the zone of an engine function
inline constexpr bool kLeanQuickCalls = false;
#else
inline constexpr bool kLeanQuickCalls = true;
#endif

/**
 * Whether an engine function whose arguments end at `top` may be done without its frame: what EngineCall asks.
 */
[[nodiscard, clang::always_inline]] static inline bool LeanCallInPlace(
  const lua_State* const L,
  const TObject* const top
) noexcept
{
  return L->ci + 1 != L->end_ci && L->stack_last - top > kLeanMinCStackSlots && kLeanQuickCalls &&
    moho::lua_QuickCalls && moho::lua_FastBuiltins && sLuaCallWatchers.load(std::memory_order_relaxed) == 0;
}

// A comparison's jump, which follows it, when `result` is what A asks for; else past it.
#define SCFA_LEAN_COMPARED(result)                                                                                     \
  do {                                                                                                                 \
    pc += ((result) == (LuaGetArgA(i) != 0)) ? LuaGetArgSBx(*pc) + 1 : 1;                                              \
    SCFA_LEAN_NEXT();                                                                                                  \
  } while (false)

SCFA_LEAN_SHORT(
  Eq
)
const TObject* const b = SCFA_LEAN_RKB();
const TObject* const c = SCFA_LEAN_RKC();
bool equal = false;
if (b->tt == c->tt) {
  switch (b->tt) { // luaV_equalval; tables and userdata that differ may have an __eq
  case LUA_TNIL:
    equal = true;
    break;
  case LUA_TBOOLEAN:
    equal = b->value.b == c->value.b;
    break;
  case LUA_TNUMBER:
    equal = b->value.n == c->value.n;
    break;
  default:
    equal = b->value.p == c->value.p;
    if (!equal && (b->tt == LUA_TTABLE || b->tt == LUA_TUSERDATA)) {
      SCFA_LEAN_SHARED(Eq);
    }
    break;
  }
}
SCFA_LEAN_COMPARED(equal);
}

SCFA_LEAN_SHORT(
  Lt
)
const TObject* const b = SCFA_LEAN_RKB();
const TObject* const c = SCFA_LEAN_RKC();
if (b->tt != LUA_TNUMBER || c->tt != LUA_TNUMBER) [[unlikely]] {
  SCFA_LEAN_SHARED(Lt);
}
SCFA_LEAN_COMPARED(c->value.n > b->value.n);
}

SCFA_LEAN_SHORT(
  Le
)
const TObject* const b = SCFA_LEAN_RKB();
const TObject* const c = SCFA_LEAN_RKC();
if (b->tt != LUA_TNUMBER || c->tt != LUA_TNUMBER) [[unlikely]] {
  SCFA_LEAN_SHARED(Le);
}
SCFA_LEAN_COMPARED(c->value.n >= b->value.n);
}

// ---- lua_JoinedOps (LuaJoinedOps.h): instructions that often follow each other. The first ones are done here, and the
// last one here or by a jump straight into its own function. Each does all of its work or none, so what one doesn't
// take goes to the function that takes it alone, with `pc` behind that instruction, and the ones after it run by
// themselves.

#define SCFA_LUA_JOINED(name) SCFA_LEAN_FUNCTION(Joined##name)
#define SCFA_LUA_JOINED_FETCH() (i = *pc++)
#define SCFA_LUA_JOINED_GO(name) [[clang::musttail]] return LeanTail##name(SCFA_LEAN_ARGS)

/**
 * The value of the table read `i`, whose key is of a known kind, or null.
 */
[[clang::always_inline]] static inline const TObject* LeanReadName(
  const Instruction i,
  const StkId base,
  TObject* const k
)
{
  const TObject* const table = base + LuaGetArgB(i);
  if (table->tt != LUA_TTABLE) [[unlikely]] {
    return nullptr;
  }
  const SRecord& named = LeanNamed(k, LuaGetArgC(i) - kLuaMaxStack);
  const TObject* const value = LeanFindName(static_cast<Table*>(table->value.p), named.name, named.hash);
  return value != nullptr && value->tt != LUA_TNIL ? value : nullptr;
}
[[clang::always_inline]] static inline const TObject* LeanReadNumber(
  const Instruction i,
  const StkId base,
  const TObject* const k
)
{
  const TObject* const table = base + LuaGetArgB(i);
  if (table->tt != LUA_TTABLE) [[unlikely]] {
    return nullptr;
  }
  const TObject* const value = LuaArraySlot(static_cast<Table*>(table->value.p), &k[LuaGetArgC(i) - kLuaMaxStack]);
  return value != nullptr && value->tt != LUA_TNIL ? value : nullptr;
}
[[clang::always_inline]] static inline const TObject* LeanReadRegister(
  const Instruction i,
  const StkId base,
  const TObject* const
)
{
  const TObject* const table = base + LuaGetArgB(i);
  const TObject* const key = base + LuaGetArgC(i);
  if (table->tt != LUA_TTABLE) [[unlikely]] {
    return nullptr;
  }
  auto* const h = static_cast<Table*>(table->value.p);
  const TObject* value = nullptr;
  if (key->tt == LUA_TNUMBER) {
    value = LuaArraySlot(h, key);
  } else if (key->tt == LUA_TSTRING) {
    value = luaH_getstr(h, static_cast<TString*>(key->value.p));
  }
  return value != nullptr && value->tt != LUA_TNIL ? value : nullptr;
}

/**
 * LeanReadRegister after a read by the name of `named`: most often the key is the string which that one gives each
 * time. Its hash is at hand then, and the lookup needn't wait for the name's.
 */
[[clang::always_inline]] static inline const TObject* LeanReadRegisterNamed(
  const Instruction i,
  const StkId base,
  SRecord& named
)
{
  const TObject* const table = base + LuaGetArgB(i);
  const TObject* const key = base + LuaGetArgC(i);
  if (table->tt != LUA_TTABLE) [[unlikely]] {
    return nullptr;
  }
  auto* const h = static_cast<Table*>(table->value.p);
  const TObject* value = nullptr;
  if (key->tt == LUA_TNUMBER) {
    value = LuaArraySlot(h, key);
  } else if (key->tt == LUA_TSTRING) {
    const auto string = static_cast<std::uint32_t>(key->value.b);
    if (string == named.value) [[likely]] {
      value = LeanFindName(h, string, named.valueHash);
    }
    if (value == nullptr) {
      const std::uint32_t hash = static_cast<std::uint32_t>(static_cast<const TString*>(key->value.p)->hash);
      if (string != named.value || hash != named.valueHash) {
        named.value = string;
        named.valueHash = hash;
        value = LeanFindName(h, string, hash);
      }
    }
  }
  return value != nullptr && value->tt != LUA_TNIL ? value : nullptr;
}

#define SCFA_LUA_JOINED_MISSED(kind) SCFA_LUA_JOINED_MISSED_##kind()
#define SCFA_LUA_JOINED_MISSED_Name() SCFA_LUA_JOINED_GO(MissedName)
#define SCFA_LUA_JOINED_MISSED_Number() SCFA_LUA_JOINED_GO(AbsentGetTable)
#define SCFA_LUA_JOINED_MISSED_Register() SCFA_LUA_JOINED_GO(MissedRegister)
#define SCFA_LUA_JOINED_READ(kind)                                                                                     \
  do {                                                                                                                 \
    const TObject* const value = LeanRead##kind(i, base, k);                                                           \
    if (value == nullptr) [[unlikely]] {                                                                               \
      SCFA_LUA_JOINED_MISSED(kind);                                                                                    \
    }                                                                                                                  \
    base[LuaGetArgA(i)] = *value;                                                                                      \
  } while (false)
#define SCFA_LUA_JOINED_READ_NAMED()                                                                                   \
  do {                                                                                                                 \
    SRecord& named = LeanNamed(k, LuaGetArgC(i) - kLuaMaxStack);                                                       \
    SCFA_LUA_JOINED_READ(Name);                                                                                        \
    SCFA_LUA_JOINED_FETCH();                                                                                           \
    const TObject* const value = LeanReadRegisterNamed(i, base, named);                                                \
    if (value == nullptr) [[unlikely]] {                                                                               \
      SCFA_LUA_JOINED_MISSED(Register);                                                                                \
    }                                                                                                                  \
    base[LuaGetArgA(i)] = *value;                                                                                      \
  } while (false)
#define SCFA_LUA_JOINED_UPVAL()                                                                                        \
  do {                                                                                                                 \
    const int upIndex = LuaGetArgB(i);                                                                                 \
    if (upIndex >= static_cast<int>(cl->nupvalues) || cl->upvals[upIndex] == nullptr) [[unlikely]] {                   \
      SCFA_LUA_JOINED_GO(GetUpval);                                                                                    \
    }                                                                                                                  \
    base[LuaGetArgA(i)] = *cl->upvals[upIndex]->v;                                                                     \
  } while (false)
#define SCFA_LUA_JOINED_GLOBAL()                                                                                       \
  do {                                                                                                                 \
    const Proto* const proto = cl->p;                                                                                  \
    const TObject* const value =                                                                                       \
      global_reads::Find(L->l_G, proto, proto->globalEnv, static_cast<Table*>(cl->g.value.p), LuaGetArgBx(i));         \
    if (value == nullptr) [[unlikely]] {                                                                               \
      SCFA_LUA_JOINED_GO(NextGetGlobal);                                                                               \
    }                                                                                                                  \
    base[LuaGetArgA(i)] = *value;                                                                                      \
  } while (false)
#define SCFA_LUA_JOINED_MOVE() (base[LuaGetArgA(i)] = base[LuaGetArgB(i)])
#define SCFA_LUA_JOINED_BOOL()                                                                                         \
  do {                                                                                                                 \
    LuaSetWhole(base + LuaGetArgA(i), LUA_TBOOLEAN, static_cast<std::uint32_t>(LuaGetArgB(i)));                        \
  } while (false)
#define SCFA_LUA_JOINED_ADD()                                                                                          \
  do {                                                                                                                 \
    const TObject* const b = SCFA_LEAN_RKB();                                                                          \
    const TObject* const c = SCFA_LEAN_RKC();                                                                          \
    if (b->tt != LUA_TNUMBER || c->tt != LUA_TNUMBER) [[unlikely]] {                                                   \
      SCFA_LUA_JOINED_GO(Add);                                                                                         \
    }                                                                                                                  \
    const StkId ra = base + LuaGetArgA(i);                                                                             \
    ra->value.n = platform::ScriptResult(c->value.n + b->value.n, c->value.n, b->value.n);                             \
    ra->tt = LUA_TNUMBER;                                                                                              \
  } while (false)
#define SCFA_LUA_JOINED_TEST()                                                                                         \
  do {                                                                                                                 \
    const TObject* const value = base + LuaGetArgB(i);                                                                 \
    if ((LuaIsFalse(value) ? 1 : 0) == LuaGetArgC(i)) {                                                                \
      ++pc;                                                                                                            \
    } else {                                                                                                           \
      base[LuaGetArgA(i)] = *value;                                                                                    \
      pc += LuaGetArgSBx(*pc) + 1;                                                                                     \
    }                                                                                                                  \
  } while (false)

/**
 * A read by name that found no value in the table: without a record nothing was looked up yet.
 */
SCFA_LEAN_FUNCTION(
  MissedName
)
{
  if (LeanNamed(k, LuaGetArgC(i) - kLuaMaxStack).name == 0u) {
    SCFA_LUA_JOINED_GO(ShortGetTable);
  }
  SCFA_LUA_JOINED_GO(NextGetTable);
}

/**
 * A read by a register that found no value: a number needn't look in the array first.
 */
SCFA_LEAN_FUNCTION(
  MissedRegister
)
{
  if (SCFA_LEAN_RKC()->tt == LUA_TNUMBER) {
    SCFA_LUA_JOINED_GO(AbsentGetTable);
  }
  SCFA_LUA_JOINED_GO(NextGetTable);
}

// clang-format off
SCFA_LUA_JOINED(ReadName) { SCFA_LUA_JOINED_READ(Name); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(ReadNumber) { SCFA_LUA_JOINED_READ(Number); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(ReadRegister) { SCFA_LUA_JOINED_READ(Register); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(UpvalName) { SCFA_LUA_JOINED_UPVAL(); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_READ(Name); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(UpvalNameRegister) { SCFA_LUA_JOINED_UPVAL(); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_READ_NAMED(); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(UpvalRegister) { SCFA_LUA_JOINED_UPVAL(); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_READ(Register); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(GlobalName) { SCFA_LUA_JOINED_GLOBAL(); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_READ(Name); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(NameName) { SCFA_LUA_JOINED_READ(Name); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_READ(Name); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(NameNumber) { SCFA_LUA_JOINED_READ(Name); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_READ(Number); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(NameRegister) { SCFA_LUA_JOINED_READ_NAMED(); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(NameTest) { SCFA_LUA_JOINED_READ(Name); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_TEST(); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(NumberNumber) { SCFA_LUA_JOINED_READ(Number); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_READ(Number); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(NumberCall) { SCFA_LUA_JOINED_READ(Number); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_GO(ShortCall); }
SCFA_LUA_JOINED(RegisterRegister) { SCFA_LUA_JOINED_READ(Register); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_READ(Register); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(RegisterTest) { SCFA_LUA_JOINED_READ(Register); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_TEST(); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(MoveMove) { SCFA_LUA_JOINED_MOVE(); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_MOVE(); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(MoveMoveCall) { SCFA_LUA_JOINED_MOVE(); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_MOVE(); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_GO(ShortCall); }
SCFA_LUA_JOINED(MoveCall) { SCFA_LUA_JOINED_MOVE(); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_GO(ShortCall); }
SCFA_LUA_JOINED(ConstantCall) { base[LuaGetArgA(i)] = k[LuaGetArgBx(i)]; SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_GO(ShortCall); }
SCFA_LUA_JOINED(BoolReturn) { SCFA_LUA_JOINED_BOOL(); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_GO(ShortReturn); }
SCFA_LUA_JOINED(AddRegister) { SCFA_LUA_JOINED_ADD(); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_READ(Register); SCFA_LEAN_NEXT(); }
SCFA_LUA_JOINED(AddLess) { SCFA_LUA_JOINED_ADD(); SCFA_LUA_JOINED_FETCH(); SCFA_LUA_JOINED_GO(ShortLt); }
// clang-format on

/**
 * `x == true`: Join has looked that the second operand is the value just loaded, and the first is another one.
 */
SCFA_LUA_JOINED(
  BoolEqual
)
{
  const int loaded = LuaGetArgB(i);
  SCFA_LUA_JOINED_BOOL();
  SCFA_LUA_JOINED_FETCH();
  const TObject* const other = base + LuaGetArgB(i);
  SCFA_LEAN_COMPARED(other->tt == LUA_TBOOLEAN && other->value.b == loaded);
}

/**
 * lua_TypeTests: `type(x)` leaves the stack as InPlaceType does, and a comparison of its result with a constant, which
 * comes next in most scripts, is made with the text at hand.
 */
SCFA_LUA_JOINED(
  GlobalMoveCall
)
{
  SCFA_LUA_JOINED_GLOBAL();
  SCFA_LUA_JOINED_FETCH();
  SCFA_LUA_JOINED_MOVE();
  SCFA_LUA_JOINED_FETCH();
  const StkId ra = base + LuaGetArgA(i);
  if (ra->tt != LUA_CFUNCTION) {
    SCFA_LUA_JOINED_GO(ShortCall);
  }
  if (
    static_cast<const GCObject*>(ra->value.p)->cl.c.builtinKind != kBuiltinType || LuaGetArgB(i) != 2 ||
    LuaGetArgC(i) != 2 || !moho::lua_TypeTests || !LeanCallInPlace(L, ra + 2)
  ) {
    SCFA_LUA_JOINED_GO(EngineCall);
  }
  const std::uint32_t text = LuaPointerWord(L->l_G->typenames[ra[1].tt]);
  LuaSetWhole(ra + 1, LUA_TSTRING, text);
  LuaSetWhole(ra, LUA_TSTRING, text);
  L->top = L->ci->top;
  const int result = LuaGetArgA(i);
  SCFA_LUA_JOINED_FETCH();
  const int constant = LuaGetArgC(i) - kLuaMaxStack;
  if (LuaGetOpcode(i) != kOpEq || LuaGetArgB(i) != result || constant < 0) {
    [[clang::musttail]] return static_cast<const LeanTailFunction*>(dispatch)[LuaGetOpcode(i)](SCFA_LEAN_ARGS);
  }
  const TObject& other = k[constant];
  SCFA_LEAN_COMPARED(other.tt == LUA_TSTRING && static_cast<std::uint32_t>(other.value.b) == text);
}

#undef SCFA_LUA_JOINED
#undef SCFA_LUA_JOINED_FETCH
#undef SCFA_LUA_JOINED_GO
#undef SCFA_LUA_JOINED_READ
#undef SCFA_LUA_JOINED_READ_NAMED
#undef SCFA_LUA_JOINED_MISSED
#undef SCFA_LUA_JOINED_MISSED_Name
#undef SCFA_LUA_JOINED_MISSED_Number
#undef SCFA_LUA_JOINED_MISSED_Register
#undef SCFA_LUA_JOINED_UPVAL
#undef SCFA_LUA_JOINED_GLOBAL
#undef SCFA_LUA_JOINED_MOVE
#undef SCFA_LUA_JOINED_BOOL
#undef SCFA_LUA_JOINED_ADD
#undef SCFA_LUA_JOINED_TEST

/**
 * The first or next instruction of the running frame, whose function is `running`; no hook is set.
 */
#define SCFA_LEAN_ENTER(running, at)                                                                                   \
  do {                                                                                                                 \
    LClosure* const entered = (running);                                                                               \
    pc = (at);                                                                                                         \
    base = L->base;                                                                                                    \
    i = *pc++;                                                                                                         \
    [[clang::musttail]] return static_cast<const LeanTailFunction*>(dispatch)[LuaGetOpcode(i)](                        \
      L, pc, base, entered->p->runConstants, entered, dispatch, i                                                      \
    );                                                                                                                 \
  } while (false)

SCFA_LEAN_SHORT(
  Call
)
if (ra->tt != LUA_TFUNCTION) {
  if (ra->tt == LUA_CFUNCTION) {
    [[clang::musttail]] return LeanTailEngineCall(SCFA_LEAN_ARGS);
  }
  SCFA_LEAN_SHARED(Call);
}
LClosure* const callee = &static_cast<GCObject*>(ra->value.p)->cl.l;
Proto* const proto = callee->p;
StkId slot = (LuaGetArgB(i) != 0) ? ra + LuaGetArgB(i) : L->top;
CallInfo* const ci = L->ci + 1;
if (proto->is_vararg != 0 || ci == L->end_ci || L->stack_last - slot <= proto->maxstacksize) [[unlikely]] {
  SCFA_LEAN_SHARED(Call);
}
L->ci->state = kFrameCalling;
L->ci->savedpc = pc - 1; // points at this OP_CALL
L->ci = ci;
const StkId top = ra + 1 + proto->maxstacksize;
ci->base = ra + 1;
L->base = ra + 1;
ci->top = top;
ci->savedpc = proto->code;
ci->tailcalls = 0;
ci->state = kFrameRunning;
ci->pc = nullptr;
ci->reserved0 = 0;
ci->reserved1 = 0;
ci->reserved2 = 0;
LuaClearSlots(slot, top);
L->top = top;
SCFA_LEAN_ENTER(callee, proto->code);
}

SCFA_LEAN_SHORT(
  Return
)
CallInfo* const caller = L->ci - 1;
if (caller->state != kFrameCalling) [[unlikely]] {
  SCFA_LEAN_SHARED(Return);
}
// The open upvalues begin with the one highest on the stack: when that is of a frame below, luaF_close has none to
// close here (lua_QuickReturns).
if (const GCObject* const open = L->openupval; open != nullptr && (open->uv.v >= base || !moho::lua_QuickReturns)) {
  SCFA_LEAN_SHARED(Return);
}
const StkId end = (LuaGetArgB(i) != 0) ? ra + LuaGetArgB(i) - 1 : L->top;
const Instruction* const call = caller->savedpc;
/**
 * luaD_poscall
 */
const int nresults = LuaGetArgC(*call) - 1;
int wanted = nresults;
StkId to = base - 1;
const TObject* from = ra;
for (; wanted != 0 && from < end; --wanted) {
  *to++ = *from++;
}
for (; wanted > 0; --wanted) {
  (to++)->tt = LUA_TNIL;
}
L->ci = caller;
L->base = caller->base;
L->top = (nresults >= 0) ? caller->top : to;
caller->state = kFrameRunning;
caller->savedpc = call + 1; // step past the OP_CALL
caller->pc = nullptr;
SCFA_LEAN_ENTER(&static_cast<GCObject*>(caller->base[-1].value.p)->cl.l, call + 1);
}

SCFA_LEAN_SHORT(
  ForLoop
)
if (ra->tt != LUA_TNUMBER || ra[1].tt != LUA_TNUMBER || ra[2].tt != LUA_TNUMBER) [[unlikely]] {
  SCFA_LEAN_SHARED(ForLoop);
}
const float step = ra[2].value.n;
const float limit = ra[1].value.n;
const float index = ra->value.n + step;
if ((step > 0.0f) ? (index <= limit) : (index >= limit)) {
  pc += LuaGetArgSBx(i); // jump back to the body
  ra->value.n = index;
}
SCFA_LEAN_NEXT();
}

#include "LuaExecuteCalls.inl"

#undef SCFA_LEAN_SHORT
#undef SCFA_LEAN_SHARED
#undef SCFA_LEAN_COMPARED
#undef SCFA_LEAN_ENTER

SCFA_LEAN_FUNCTION(
  Hook
)
{
  const bool watching = gLeanTailWatched != nullptr && lua::script_watch::Watching(L);
  if ((L->l_G->hookmask & ~lua::script_watch::kWatchedBit) == 0) { // a watched state, back from a call
    if (watching) {
      lua::script_watch::InEngineFunction(false);
    }
    dispatch = watching ? gLeanTailWatched : kLeanTailTargets;
    [[clang::musttail]] return static_cast<const LeanTailFunction*>(dispatch)[LuaGetOpcode(i)](SCFA_LEAN_ARGS);
  }
  SCFA_LEAN_SAVEPC();
  return watching ? LuaExecuteLean<true, true, true>(L) : LuaExecuteLean<false, true, true>(L);
}

/**
 * OP_CALL and OP_TAILCALL of a watched state. LeanTailHook runs after an engine function, but not after a built-in in
 * place, which is therefore made here, and nowhere else for such a state.
 */
SCFA_LEAN_FUNCTION(
  WatchedCall
)
{
  if (const StkId ra = base + LuaGetArgA(i); ra->tt == LUA_CFUNCTION) {
    if (LuaGetArgB(i) != 0) {
      L->top = ra + LuaGetArgB(i);
    }
    const int nresults = LuaGetArgC(i) - 1;
    if (LuaInlineBuiltinCall(L, ra, nresults)) { // lua_FastBuiltins
      if (nresults >= 0) {
        L->top = L->ci->top;
      }
      SCFA_LEAN_NEXT();
    }
    lua::script_watch::InEngineFunction(true);
    [[clang::musttail]] return LeanTailCall(SCFA_LEAN_ARGS);
  }
  [[clang::musttail]] return kLeanTailTargets[LuaGetOpcode(i)](SCFA_LEAN_ARGS);
}

/**
 * Every instruction of a watched state while a script has to end.
 */
SCFA_LEAN_FUNCTION(
  WatchedStop
)
{
  SCFA_LEAN_SAVEPC();
  lua::script_watch::Stop(L); // an error, or nothing
  [[clang::musttail]] return kLeanTailWatchedTargets[LuaGetOpcode(i)](SCFA_LEAN_ARGS);
}

/**
 * Every instruction of every state while the scripts of one simulation have to end.
 */
SCFA_LEAN_FUNCTION(
  EndScript
)
{
  SCFA_LEAN_SAVEPC();
  lua::script_end::Stop(L); // an error in that simulation, else nothing
  [[clang::musttail]] return kLeanTailTargets[LuaGetOpcode(i)](SCFA_LEAN_ARGS);
}

[[maybe_unused]] static const bool gLeanTailLiveAdded = [] {
  lua::script_end::AddTable(
    reinterpret_cast<void**>(gLeanTailLive.data()),
    reinterpret_cast<void* const*>(&kLeanTailTargets[0]),
    reinterpret_cast<void*>(&LeanTailEndScript)
  );
  return true;
}();

/**
 * A fresh call: the call hook sees it before the first instruction.
 */
SCFA_LEAN_FUNCTION(
  CallEntry
)
{
  if ((L->l_G->hookmask & kHookMaskCall) != 0) {
    luaD_callhook(L, kHookEventCall, -1);
  }
  SCFA_LEAN_RETENTRY();
}

/**
 * The frame is set up: its function, its constants and where it goes on.
 */
SCFA_LEAN_FUNCTION(
  RetEntry
)
{
  LClosure* const running = &static_cast<GCObject*>(L->base[-1].value.p)->cl.l;
  pc = L->ci->savedpc;
  SCFA_LEAN_RELOAD();
  L->ci->pc = nullptr; // the crash handler reads savedpc
  i = *pc++;
  [[clang::musttail]] return static_cast<const LeanTailFunction*>(dispatch)[LuaGetOpcode(i)](
    L, pc, base, running->p->runConstants, running, dispatch, i
  );
}

/**
 * luaV_execute by tail calls.
 */
static TObject* LuaExecuteTail(
  lua_State* const L
)
{
  struct ActiveThreadGuard
  {
    global_State* g;
    lua_State* previous;
    ~ActiveThreadGuard()
    {
      g->lstate = previous;
    }
  } const activeThreadGuard{L->l_G, L->l_G->lstate};
  L->l_G->lstate = L;
  return LeanTailCallEntry(L, nullptr, nullptr, nullptr, nullptr, nullptr, 0);
}

#undef SCFA_LEAN_PARAMS
#undef SCFA_LEAN_ARGS
#undef SCFA_LEAN_FUNCTION
#undef SCFA_LEAN_NEXT
#undef SCFA_LEAN_RELOAD
#undef SCFA_LEAN_SAVEPC
#undef SCFA_LEAN_RB
#undef SCFA_LEAN_RKB
#undef SCFA_LEAN_RKC
#undef SCFA_LEAN_LEAVE
#undef SCFA_LEAN_CALLENTRY
#undef SCFA_LEAN_RETENTRY
#undef SCFA_LEAN_INDEX
#undef SCFA_LEAN_OP
#undef SCFA_LEAN_ALSO
#undef SCFA_LEAN_END
} // extern "C++"
#else
#define SCFA_LUA_TAIL_DISPATCH 0
#endif
