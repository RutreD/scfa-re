// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (lua_QuickCalls): calls of engine functions in the interpreter of one function per
// instruction, and the built-ins that it does in place (`CClosure::builtinKind`). Included by LuaExecuteTail.inl. Each
// leaves the stack as the call would, down to the slots above its top, which a collection may still read.
//
// No hook is set here: LeanTailHook has the instruction then.

/**
 * The results of a call done in place, from `from`, at the called function's slot `ra`, as luaD_poscall leaves them.
 */
[[clang::always_inline]] static inline void LeanGiveResults(
  lua_State* const L,
  const StkId ra,
  const int nresults,
  const TObject* from,
  int produced
) noexcept
{
  if (nresults == 1 && produced != 0) [[likely]] {
    *ra = *from;
    L->top = L->ci->top;
    return;
  }
  StkId to = ra;
  int wanted = nresults;
  for (; wanted != 0 && produced != 0; --wanted, --produced) {
    *to++ = *from++;
  }
  for (; wanted > 0; --wanted) {
    (to++)->tt = LUA_TNIL;
  }
  L->top = (nresults >= 0) ? L->ci->top : to;
}

/**
 * LeanGiveResults for the one result `tag` and `valueBits`, whose own slot is `from`. It is written to both places from
 * the registers: read back from memory just after its halves were stored, it would have to wait for them.
 */
[[clang::always_inline]] static inline void LeanGiveOne(
  lua_State* const L,
  const StkId ra,
  const int nresults,
  const StkId from,
  const int tag,
  const std::uint32_t valueBits
) noexcept
{
  LuaSetWhole(from, tag, valueBits);
  if (nresults == 1) [[likely]] {
    LuaSetWhole(ra, tag, valueBits);
    L->top = L->ci->top;
    return;
  }
  LeanGiveResults(L, ra, nresults, from, 1);
}

/**
 * Where a call's arguments end.
 */
#define SCFA_LEAN_ARGS_END() ((LuaGetArgB(i) != 0) ? ra + LuaGetArgB(i) : L->top)
#define SCFA_LEAN_IN_PLACE(name)                                                                                       \
  SCFA_LEAN_FUNCTION(InPlace##name)                                                                                    \
  {                                                                                                                    \
    const StkId ra = base + LuaGetArgA(i);                                                                             \
    const StkId top = SCFA_LEAN_ARGS_END();
#define SCFA_LEAN_MAKE_CALL() [[clang::musttail]] return LeanTailEngineCallFramed(SCFA_LEAN_ARGS)

SCFA_LEAN_IN_PLACE(
  Type
)
if (top == ra + 1) [[unlikely]] {
  SCFA_LEAN_MAKE_CALL();
}
StkId const last = top - 1; // luaB_type names the last argument, in its slot
LeanGiveOne(L, ra, LuaGetArgC(i) - 1, last, LUA_TSTRING, LuaPointerWord(L->l_G->typenames[last->tt]));
SCFA_LEAN_NEXT();
}

SCFA_LEAN_IN_PLACE(
  Next
)
if (top == ra + 1 || ra[1].tt != LUA_TTABLE) [[unlikely]] {
  SCFA_LEAN_MAKE_CALL();
}
TObject* const key = ra + 2;
Table* const table = static_cast<Table*>(ra[1].value.p);
if (top == key) { // `next(t)`
  key->tt = LUA_TNIL;
}
int index = 0;
if (!LuaNextInPlace(table, key, index)) [[unlikely]] {
  SCFA_LEAN_MAKE_CALL();
}
int produced = 2;
if (LuaNextFrom(table, index, key) == 0) {
  key->tt = LUA_TNIL;
  produced = 1;
}
LeanGiveResults(L, ra, LuaGetArgC(i) - 1, key, produced);
SCFA_LEAN_NEXT();
}

/**
 * The number that the math function `kind` gives for `value`, as the engine holds it.
 */
[[nodiscard, clang::always_inline]] static inline float LeanMath(
  const lu_byte kind,
  const float value
)
{
  switch (kind) {
  case kBuiltinFloor:
    return static_cast<float>(std::floor(static_cast<double>(value)));
  case kBuiltinAbs:
    return static_cast<float>(platform::Abs(static_cast<double>(value)));
  case kBuiltinSin:
    return static_cast<float>(fa::sinf(value));
  case kBuiltinCos:
    return static_cast<float>(fa::cosf(value));
  case kBuiltinAtan:
    return static_cast<float>(fa::atanf(value));
  default:
    return static_cast<float>(std::sqrt(static_cast<double>(value)));
  }
}

SCFA_LEAN_IN_PLACE(
  Math
)
if (top == ra + 1 || ra[1].tt != LUA_TNUMBER) [[unlikely]] {
  SCFA_LEAN_MAKE_CALL();
}
const lu_byte kind = static_cast<GCObject*>(ra->value.p)->cl.c.builtinKind;
const float result = platform::NanToPc(LeanMath(kind, platform::NanFromPc(ra[1].value.n)));
LeanGiveOne(L, ra, LuaGetArgC(i) - 1, top, LUA_TNUMBER, std::bit_cast<std::uint32_t>(result));
SCFA_LEAN_NEXT();
}

/**
 * math.min and math.max.
 */
SCFA_LEAN_IN_PLACE(
  Most
)
if (top == ra + 1) [[unlikely]] {
  SCFA_LEAN_MAKE_CALL();
}
for (const TObject* argument = ra + 1; argument < top; ++argument) {
  if (argument->tt != LUA_TNUMBER) [[unlikely]] {
    SCFA_LEAN_MAKE_CALL();
  }
}
const bool least = static_cast<GCObject*>(ra->value.p)->cl.c.builtinKind == kBuiltinMin;
float most = platform::NanFromPc(ra[1].value.n);
for (const TObject* argument = ra + 2; argument < top; ++argument) {
  const float value = platform::NanFromPc(argument->value.n);
  if (least ? most > value : value > most) {
    most = value;
  }
}
LeanGiveOne(L, ra, LuaGetArgC(i) - 1, top, LUA_TNUMBER, std::bit_cast<std::uint32_t>(platform::NanToPc(most)));
SCFA_LEAN_NEXT();
}

/**
 * The global `next`, for `for k, v in t` and `pairs`: through the string found last, `name`, if the globals have it as
 * a key. It is told by its text, as the memory of a freed string gets another one.
 */
[[nodiscard, clang::always_inline]] static inline const TObject* LeanGlobalNext(
  const lua_State* const L,
  const std::uint32_t name,
  const std::uint32_t hash
) noexcept
{
  if (name == 0u) {
    return nullptr;
  }
  const TObject* const value = LeanFindName(static_cast<const Table*>(L->_gt.value.p), name, hash);
  if (value == nullptr || value->tt == LUA_TNIL) {
    return nullptr;
  }
  const auto* const string = static_cast<const TString*>(lua::PointerFromBits(name));
  return string->len == 4u && std::memcmp(string->str, "next", 4u) == 0 ? value : nullptr;
}

SCFA_LEAN_IN_PLACE(
  Pairs
)
Proto* const proto = cl->p;
const TObject* const next = LeanGlobalNext(L, proto->nextName, proto->nextHash);
if (next == nullptr || top == ra + 1 || ra[1].tt != LUA_TTABLE || LuaGcThresholdReached(L->l_G)) [[unlikely]] {
  if (next == nullptr) {
    if (const TString* const string = FindInternedString(L, "next"); string != nullptr) {
      proto->nextName = LuaPointerWord(string);
      proto->nextHash = static_cast<std::uint32_t>(string->hash);
    }
  }
  SCFA_LEAN_MAKE_CALL();
}
top[0] = *next;
top[1] = ra[1];
top[2].tt = LUA_TNIL;
LeanGiveResults(L, ra, LuaGetArgC(i) - 1, top, 3);
SCFA_LEAN_NEXT();
}

static constexpr LeanTailFunction kLeanTailInPlace[kBuiltinKinds] = {
  &LeanTailEngineCallFramed, // kBuiltinNone
  &LeanTailInPlaceType,
  &LeanTailInPlaceNext,
  &LeanTailInPlacePairs,
  &LeanTailInPlaceMath, // kBuiltinFloor
  &LeanTailInPlaceMath,
  &LeanTailInPlaceMath,
  &LeanTailInPlaceMath,
  &LeanTailInPlaceMath,
  &LeanTailInPlaceMath, // kBuiltinSqrt
  &LeanTailInPlaceMost,
  &LeanTailInPlaceMost,
};

/**
 * OP_CALL of an engine function: in place, or with a frame, or as before while its frame needs more room.
 */
SCFA_LEAN_FUNCTION(
  EngineCall
)
{
  const StkId ra = base + LuaGetArgA(i);
  const StkId top = SCFA_LEAN_ARGS_END();
  if (L->ci + 1 == L->end_ci || L->stack_last - top <= kLeanMinCStackSlots || !kLeanQuickCalls || !moho::lua_QuickCalls)
    [[unlikely]] {
    SCFA_LEAN_SHARED(Call);
  }
  const CClosure& closure = static_cast<GCObject*>(ra->value.p)->cl.c;
  if (sLuaCallWatchers.load(std::memory_order_relaxed) != 0) [[unlikely]] {
    SCFA_LEAN_SHARED(Call);
  }
  if (closure.builtinKind == kBuiltinNone || !moho::lua_FastBuiltins) {
    [[clang::musttail]] return LeanTailEngineCallFramed(SCFA_LEAN_ARGS);
  }
  [[clang::musttail]] return kLeanTailInPlace[closure.builtinKind](SCFA_LEAN_ARGS);
}

/**
 * The call itself: luaD_precall and luaD_poscall for a frame that needs no larger call-info array or stack.
 */
SCFA_LEAN_FUNCTION(
  EngineCallFramed
)
{
  {
    const StkId ra = base + LuaGetArgA(i);
    const StkId top = SCFA_LEAN_ARGS_END();
    CallInfo* const ci = L->ci + 1;
    L->ci->savedpc = pc - 1;
    L->top = top;
    ci->base = ra + 1;
    ci->top = top + kLeanMinCStackSlots;
    ci->state = kLeanFrameCFunction;
    ci->savedpc = nullptr;
    ci->pc = nullptr;
    ci->reserved0 = 0;
    ci->reserved1 = 0;
    ci->reserved2 = 0;
    ci->tailcalls = 0;
    L->ci = ci;
    L->base = ra + 1;
  }
  const int produced = static_cast<GCObject*>(base[LuaGetArgA(i)].value.p)->cl.c.f(L);
  const TObject* from = L->top - produced;
  if (produced < 0) [[unlikely]] { // it yielded
    L->ci[-1].state = kFrameSuspended;
    L->ci[-1].savedpc = pc;
    return nullptr;
  }
  if (L->l_G->hookmask != 0) [[unlikely]] { // a hook that it has set sees its return; or a watched state
    luaD_poscall(L, LuaGetArgC(i) - 1, L->top - produced);
    if (LuaGetArgC(i) != 0) {
      L->top = L->ci->top;
    }
    SCFA_LEAN_RELOAD();
    SCFA_LEAN_NEXT();
  }
  CallInfo* const caller = --L->ci;
  StkId to = L->base - 1;
  base = caller->base;
  L->base = base;
  const int nresults = LuaGetArgC(i) - 1;
  if (nresults == 1 && produced == 1) [[likely]] {
    *to = *from;
    L->top = caller->top;
  } else {
    int wanted = nresults;
    for (const TObject* const end = L->top; wanted != 0 && from < end; --wanted) {
      *to++ = *from++;
    }
    for (; wanted > 0; --wanted) {
      (to++)->tt = LUA_TNIL;
    }
    L->top = (nresults >= 0) ? caller->top : to;
  }
  dispatch = gLeanTailLive.data();
  SCFA_LEAN_NEXT();
}

/**
 * lua_LoopAhead: asks for the memory of the entries behind `entry`, of which `left` are there: first their tables, and
 * nearer ones' nodes of the names `first` and `second`. Nothing is kept for the next round, which looks at the list as
 * the body left it. The start of a list asks for several at once.
 */
[[clang::always_inline]] static inline void LeanLoopAhead(
  const TObject* const entry,
  const int index,
  const int left,
  const SRecord& first,
  const SRecord& second
) noexcept
{
  constexpr int kTables = 8;
  constexpr int kNodes = 4;
  const auto table = [entry, left](const int ahead) {
    if (ahead < left && entry[ahead].tt == LUA_TTABLE) {
      __builtin_prefetch(static_cast<const void*>(entry[ahead].value.p));
    }
  };
  const auto nodes = [&](const int ahead) {
    if (ahead < left && entry[ahead].tt == LUA_TTABLE) {
      const auto* const from = static_cast<const Table*>(entry[ahead].value.p);
      const auto* const node = static_cast<const Node*>(from->node);
      __builtin_prefetch(node + (first.hash & LuaHashMask(from)));
      __builtin_prefetch(node + (second.hash & LuaHashMask(from)));
    }
  };
  if (index == 0) {
    for (int ahead = 1; ahead <= kTables; ++ahead) {
      table(ahead);
    }
    return;
  }
  table(kTables);
  if (index == 1) {
    for (int ahead = 0; ahead < kNodes; ++ahead) {
      nodes(ahead);
    }
  }
  nodes(kNodes);
}

/**
 * A loop over a table by the built-in `next`: LuaInlineNextCall and what LeanTailTForLoop does around it, for one or
 * two loop variables. `CallInfo::reserved0` has the node of the last key, which is looked at before it is used.
 */
SCFA_LEAN_FUNCTION(
  ShortTForLoop
)
{
  constexpr unsigned int kMaxCCalls = 200;
  const StkId ra = base + LuaGetArgA(i);
  const int nvar = LuaGetArgC(i) + 1;
  const StkId call = ra + nvar + 2;
  if (
    ra->tt != LUA_CFUNCTION || ra[1].tt != LUA_TTABLE || nvar > 2 ||
    static_cast<GCObject*>(ra->value.p)->cl.c.builtinKind != kBuiltinNext || !kLeanQuickCalls ||
    !moho::lua_QuickCalls || !moho::lua_InlineNext || static_cast<unsigned int>(L->nCcalls) + 1u >= kMaxCCalls ||
    L->ci + 1 == L->end_ci || L->stack_last - (call + 3) <= kLeanMinCStackSlots ||
    sLuaCallWatchers.load(std::memory_order_relaxed) != 0 || LuaGcThresholdReached(L->l_G)
  ) [[unlikely]] {
    SCFA_LEAN_SHARED(TForLoop);
  }

  Table* const table = static_cast<Table*>(ra[1].value.p);
  const int sizearray = table->sizearray;
  const int nodeCount = 1 << table->lsizenode;
  const TObject last = ra[2];
  int index = 0; // where it goes on, among the array's slots and then the nodes
  if (last.tt == LUA_TNUMBER) {
    index = fa::TruncateToInt(last.value.n);
    if (static_cast<float>(index) != last.value.n || index < 1 || index > sizearray || index > 0x1000000) {
      index = -1;
    }
  } else if (last.tt != LUA_TNIL) {
    index = -1;
  }
  const Node* const nodes = table->node;
  if (index < 0) {
    const int hint = L->ci->reserved0;
    if (hint >= 0 && hint < nodeCount && nodes[hint].KeyIs(last.tt) && nodes[hint].KeyValue().b == last.value.b)
      [[likely]] {
      index = sizearray + hint;
    } else {
      TObject key = last;
      if (!LuaNextInPlace(table, &key, index)) [[unlikely]] {
        SCFA_LEAN_SHARED(TForLoop);
      }
    }
    ++index;
  }

  TObject key;
  TObject value;
  const TObject* found = nullptr;
  for (; index < sizearray; ++index) {
    if (table->array[index].tt != LUA_TNIL) {
      LuaSetWholeNumber(&key, static_cast<float>(index + 1));
      found = &table->array[index];
      if (LuaGetArgB(i) != 0 && found->tt == LUA_TTABLE && moho::lua_LoopAhead) {
        const int one = LuaGetArgB(i) - 1; // LuaJoinedOps.h
        const int two = LuaGetArgA(*pc) != 0 ? LuaGetArgA(*pc) - 1 : one;
        LeanLoopAhead(found, index, sizearray - index, LeanNamed(k, one), LeanNamed(k, two));
      }
      break;
    }
  }
  if (found == nullptr) {
    for (int node = index - sizearray; node < nodeCount; ++node) {
      if (nodes[node].i_val.tt != LUA_TNIL) {
        LuaSetWhole(&key, nodes[node].KeyTag(), static_cast<std::uint32_t>(nodes[node].KeyValue().b));
        found = &nodes[node].i_val;
        L->ci->reserved0 = node;
        break;
      }
    }
  }
  L->top = L->ci->top;
  if (found != nullptr) {
    value = *found;
    ra[2] = key;
    call[0] = key;
    if (nvar == 2) {
      ra[3] = value;
      call[1] = value;
    } else {
      call[1] = ra[1];
    }
    call[2] = key;
    call[3] = value;
    pc += LuaGetArgSBx(*pc) + 1; // go round again
    SCFA_LEAN_NEXT();
  }
  key = last;
  key.tt = LUA_TNIL;
  ra[2] = key;
  call[0] = key;
  value = ra[1];
  if (nvar == 2) {
    value.tt = LUA_TNIL;
    ra[3] = value;
  }
  call[1] = value;
  call[2] = key;
  ++pc; // no key is left: leave the loop
  SCFA_LEAN_NEXT();
}

/**
 * `for k, v in t`: the global `next` goes in front of the table.
 */
SCFA_LEAN_FUNCTION(
  ShortTForPrep
)
{
  const StkId ra = base + LuaGetArgA(i);
  Proto* const proto = cl->p;
  if (ra->tt != LUA_TTABLE || !moho::lua_QuickCalls) {
    SCFA_LEAN_SHARED(TForPrep);
  }
  const TObject* const next = LeanGlobalNext(L, proto->nextName, proto->nextHash);
  if (next == nullptr) [[unlikely]] {
    if (const TString* const string = FindInternedString(L, "next"); string != nullptr) {
      proto->nextName = LuaPointerWord(string);
      proto->nextHash = static_cast<std::uint32_t>(string->hash);
    }
    SCFA_LEAN_SHARED(TForPrep);
  }
  ra[1] = *ra;
  *ra = *next;
  pc += LuaGetArgSBx(i);
  SCFA_LEAN_NEXT();
}

#undef SCFA_LEAN_ARGS_END
#undef SCFA_LEAN_IN_PLACE
#undef SCFA_LEAN_MAKE_CALL
