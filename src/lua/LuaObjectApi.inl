// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included there: the C API (lapi).

/**
 * Resolves one Lua stack index to its `TObject*` slot. Positive indices are relative to the current call's base;
 * non-positive indices route through `negindex` (registry, globals, upvalues, or negative stack offsets).
 */
TObject* luaA_index(
  lua_State* const state,
  const int stackIndex
)
{
  if (stackIndex > 0) {
    return &state->base[stackIndex - 1];
  }
  return negindex(state, stackIndex);
}

/**
 * Resolves one stack index the way every read-only lua_* accessor does: like `luaA_index`, except a positive index past
 * the top yields nothing instead of a slot nobody pushed.
 */
[[nodiscard]] TObject* luaA_indexAcceptable(
  lua_State* const state,
  const int stackIndex
)
{
  if (stackIndex <= 0) {
    return negindex(state, stackIndex);
  }

  TObject* const candidate = &state->base[stackIndex - 1];
  return candidate < state->top ? candidate : nullptr;
}

/**
 * Resolves a non-positive stack index to its slot. Ordinary negative indices count back from the top; below those sit
 * the pseudo-indices - this fork adds a registry-by-integer range beneath the usual globals/registry pair.
 */
TObject* negindex(
  lua_State* const L,
  const int idx
)
{
  // Registry slots addressed by integer, a LuaPlus extension below the
  // stock pseudo-index pair.
  constexpr int kRegistryIntegerIndexBase = -40000;

  if (idx > LUA_REGISTRYINDEX) {
    return &L->top[idx];
  }

  if (idx < kRegistryIntegerIndexBase) {
    auto* const registry = static_cast<Table*>(L->l_G->_registry.value.p);
    LuaTableWritten(registry); // Added in our engine implementation (lua_GcCleanLists): the slot may be written through
    LuaGcBarrierTable(L, registry); // Added in our engine implementation: and so may the incremental collector's
    return const_cast<TObject*>(luaH_getnum(registry, kRegistryIntegerIndexBase - idx));
  }

  if (idx == LUA_GLOBALSINDEX) {
    return &L->_gt;
  }

  if (idx == LUA_REGISTRYINDEX) {
    return &L->l_G->_registry;
  }

  // Upvalue of the running C closure, counted down from the globals
  // pseudo-index.
  GCObject* const closure = static_cast<GCObject*>(L->base[-1].value.p);
  const int upvalueIndex = LUA_GLOBALSINDEX - idx;
  if (upvalueIndex > closure->cl.c.nupvalues) {
    return nullptr;
  }

  return &closure->cl.c.upvalue_m1[upvalueIndex];
}

/**
 * Copies one `TObject` lane to stack top, grows stack when the guard lane
 * reaches one slot, then advances top.
 */
void luaA_pushobject(
  lua_State* const state,
  const TObject* const object
)
{
  *state->top = *object;
  if ((state->stack_last - state->top) <= 1) {
    luaD_growstack(state, 1);
  }

  ++state->top;
}

/**
 * Returns the type tag at `idx`, or LUA_TNONE for an index that addresses nothing: past the live top for a positive
 * index, or a pseudo-index with no slot (an upvalue the running closure does not have).
 */
int lua_type(
  lua_State* const state,
  const int idx
)
{
  const TObject* slot = nullptr;
  if (idx > 0) {
    slot = &state->base[idx - 1];
    if (slot >= state->top) {
      return LUA_TNONE;
    }
  } else {
    slot = negindex(state, idx);
    if (slot == nullptr) {
      return LUA_TNONE;
    }
  }

  return slot->tt;
}

/**
 * Names one type tag. The state argument is unused - the table is global.
 */
const char* lua_typename(
  [[maybe_unused]] lua_State* const state,
  const int t
)
{
  if (t == LUA_TNONE) {
    return "no value";
  }

  return luaT_typenames[t];
}

/**
 * Copies the value at `idx` onto the top of the stack.
 */
void lua_pushvalue(
  lua_State* const state,
  const int idx
)
{
  *state->top = *luaA_index(state, idx);
  api_incr_top(state);
}

/**
 * Deletes the value at `idx`, shifting everything above it down one slot.
 */
void lua_remove(
  lua_State* const state,
  const int idx
)
{
  TObject* slot = luaA_index(state, idx);
  for (++slot; slot < state->top; ++slot) {
    slot[-1] = *slot;
  }

  --state->top;
}

/**
 * Moves the top value down to `idx`, shifting everything from `idx` up one
 * slot to make room. The stack height is unchanged.
 */
void lua_insert(
  lua_State* const state,
  const int idx
)
{
  TObject* const destination = luaA_index(state, idx);
  for (TObject* slot = state->top; slot > destination; --slot) {
    *slot = slot[-1];
  }

  *destination = *state->top;
}

/**
 * Pops the top value and stores it into `idx`.
 */
void lua_replace(
  lua_State* const state,
  const int idx
)
{
  const TObject* const source = state->top - 1;
  *luaA_index(state, idx) = *source;
  // Added in our engine implementation: an upvalue pseudo-index (below the globals, above negindex's
  // registry-by-integer range) is an edge of the running C closure (Lua 5.1's lua_replace barrier).
  constexpr int kRegistryIntegerIndexBase = -40000;
  if (idx < LUA_GLOBALSINDEX && idx >= kRegistryIntegerIndexBase) {
    LuaGcBarrierValue(state, static_cast<GCObject*>(state->base[-1].value.p), *source);
  }
  --state->top;
}

/**
 * Interns `len` bytes as a Lua string and pushes it, running the GC gate
 * first because the intern may allocate.
 */
void lua_pushlstring(
  lua_State* const state,
  const char* const s,
  const size_t len
)
{
  luaC_checkGC(state);

  TString* const interned = luaS_newlstr(state, s, len);
  TObject* const top = state->top;
  LuaSetWhole(top, static_cast<int>(interned->tt), LuaPointerWord(interned));
  api_incr_top(state);
}

/**
 * Creates one empty table and pushes it, running the GC gate first because
 * the table allocates.
 */
void lua_newtable(
  lua_State* const state
)
{
  luaC_checkGC(state);

  Table* const table = luaH_new(state, 0, 0);
  TObject* const top = state->top;
  LuaSetWhole(top, static_cast<int>(table->tt), LuaPointerWord(table));
  api_incr_top(state);
}

/**
 * Returns the number of values on the current frame's stack.
 */
int lua_gettop(
  lua_State* const state
)
{
  return static_cast<int>(state->top - state->base);
}

/**
 * Sets the stack height. A non-negative `idx` is an absolute height, and any slots opened up by growing are niled -
 * only the tag is written, the value half is left as it was.
 */
void lua_settop(
  lua_State* const state,
  const int idx
)
{
  if (idx >= 0) {
    TObject* const target = state->base + idx;
    for (; state->top < target; ++state->top) {
      state->top->tt = LUA_TNIL;
    }

    state->top = target;
  } else {
    state->top += idx + 1;
  }
}

/**
 * Pushes nil. Only the tag is written - the value half keeps whatever the
 * slot held before.
 */
void lua_pushnil(
  lua_State* const state
)
{
  state->top->tt = LUA_TNIL;
  api_incr_top(state);
}

/**
 * Pushes a number. The parameter is lua_Number, which the build defines as
 * float (LUA_NUMBER=float in src/CMakeLists.txt).
 */
void lua_pushnumber(
  lua_State* const state,
  const lua_Number n
)
{
  TObject* const top = state->top;
  LuaSetWholeNumber(top, platform::NanToPc(static_cast<float>(n)));
  api_incr_top(state);
}

/**
 * Pushes a boolean, normalising any non-zero input to 1.
 */
void lua_pushboolean(
  lua_State* const state,
  const int b
)
{
  TObject* const top = state->top;
  LuaSetWhole(top, LUA_TBOOLEAN, (b != 0) ? 1u : 0u);
  api_incr_top(state);
}

/**
 * Pushes a raw pointer the collector does not own.
 */
void lua_pushlightuserdata(
  lua_State* const state,
  void* const p
)
{
  TObject* const top = state->top;
  top->tt = LUA_TLIGHTUSERDATA;
  SetLightPointer(top->value, p);
  api_incr_top(state);
}

/**
 * Pushes a NUL-terminated string, or nil when `s` is null.
 */
void lua_pushstring(
  lua_State* const state,
  const char* const s
)
{
  if (s == nullptr) {
    state->top->tt = LUA_TNIL;
    api_incr_top(state);
    return;
  }

  lua_pushlstring(state, s, std::strlen(s));
}

/**
 * Allocates one C closure with `n` upvalues from stack top, runs the
 * GC-threshold check lane, then pushes closure object back onto the stack.
 */
void lua_pushcclosure(
  lua_State* const state,
  lua_CFunction fn,
  int n
)
{
  luaC_checkGC(state);

  Closure* const closure = luaF_newCclosure(state, n);
  LuaSetCFunction(closure->c, fn);
  state->top -= n;

  for (int upvalueIndex = n - 1; upvalueIndex >= 0; --upvalueIndex) {
    closure->c.upvalue[upvalueIndex] = state->top[upvalueIndex];
  }

  TObject* const top = state->top;
  top->tt = static_cast<int>(closure->c.tt);
  top->value.p = closure;

  if (top >= state->ci->top && state->stack_last - top <= 1) {
    luaD_growstack(state, 1);
  }

  state->top += 1;
}

/**
 * Pops one value from stack top and, when that value is a table, writes it
 * into the default-metatable slot for `type`.
 */
void lua_setdefaultmetatable(
  lua_State* const state,
  const int type
)
{
  TObject* const topValue = state->top - 1;
  if (topValue->tt == LUA_TTABLE) {
    state->l_G->_defaultmetatypes[type] = *topValue;
  }
  --state->top;
}

/**
 * Returns the current GC threshold in KiB units.
 */
int lua_getgcthreshold(
  lua_State* const state
)
{
  lua::FinishSweepAfter(state->l_G); // Added in our engine implementation: lua_GcSweepAfter
  return static_cast<int>(static_cast<std::uint32_t>(state->l_G->GCthreshold) >> 10);
}

/**
 * Returns the current allocated-block count in KiB units.
 */
int lua_getgccount(
  lua_State* const state
)
{
  lua::FinishSweepAfter(state->l_G); // Added in our engine implementation: lua_GcSweepAfter
  return static_cast<int>(static_cast<std::uint32_t>(state->l_G->nblocks) >> 10);
}

/**
 * Sets the GC threshold in KiB units (saturating to max on overflow) and
 * runs one GC cycle when allocated bytes already cross the new limit.
 */
void lua_setgcthreshold(
  lua_State* const state,
  const int newThreshold
)
{
  global_State* const globalState = state->l_G;
  // Added in our engine implementation (LuaGcIncremental.h): a threshold already passed runs a whole incremental cycle.
  if (lua::igc::IsOn(globalState)) {
    const lu_mem threshold = static_cast<std::uint32_t>(newThreshold) <= 0x3FFFFFu
      ? static_cast<lu_mem>(static_cast<std::uint32_t>(newThreshold) << 10)
      : lu_mem{0xFFFFFFFFu};
    if (globalState->gcTraversalLockDepth == 0) {
      lua::igc::SetThreshold(state, threshold);
    }
    return;
  }
  lua::FinishSweepAfter(globalState); // Added in our engine implementation: lua_GcSweepAfter
  if (static_cast<std::uint32_t>(newThreshold) <= 0x3FFFFFu) {
    globalState->GCthreshold = static_cast<std::uint32_t>(newThreshold) << 10;
  } else {
    globalState->GCthreshold = 0xFFFFFFFFu;
  }

  luaC_checkGC(state);
}

/**
 * Concatenates `n` values at stack top through VM concat, pushes empty
 * string when `n == 0`, and preserves Lua stack-growth guard behavior.
 */
void lua_concat(
  lua_State* const state,
  const int n
)
{
  luaC_checkGC(state);

  if (n >= 2) {
    const int last = static_cast<int>(state->top - state->base) - 1;
    luaV_concat(state, n, last);
    state->top += 1 - n;
    return;
  }

  if (n == 0) {
    TObject* const top = state->top;
    TString* const emptyString = luaS_newlstr(state, nullptr, 0u);
    top->tt = static_cast<int>(emptyString->tt);
    top->value.p = emptyString;

    if (top >= state->ci->top && state->stack_last - top <= 1) {
      luaD_growstack(state, 1);
    }

    state->top += 1;
  }
}

/**
 * Resolves one upvalue pointer/name pair for either C closures (`upvalue_m1[n]`) or Lua closures (`upvals[n-1]` +
 * `proto->upvalues[n-1]`) and returns null on type/index mismatch.
 */
const char* aux_upvalue(
  lua_State* const state,
  const int functionIndex,
  TObject** const outValueSlot,
  const int upvalueIndex
)
{
  if (upvalueIndex < 1) {
    return nullptr; // the first upvalue is 1
  }

  TObject* functionObject = nullptr;
  if (functionIndex <= 0) {
    functionObject = negindex(state, functionIndex);
  } else {
    functionObject = &state->base[functionIndex - 1];
  }

  if (functionObject->tt == LUA_CFUNCTION) {
    auto* const cClosure = static_cast<CClosure*>(functionObject->value.p);
    if (upvalueIndex <= static_cast<int>(cClosure->nupvalues)) {
      *outValueSlot = &cClosure->upvalue_m1[upvalueIndex];
      return "";
    }
    return nullptr;
  }

  if (functionObject->tt == LUA_TFUNCTION) {
    auto* const lClosure = static_cast<LClosure*>(functionObject->value.p);
    Proto* const prototype = lClosure->p;
    if (upvalueIndex <= prototype->sizeupvalues) {
      *outValueSlot = lClosure->upvals[upvalueIndex - 1]->v;
      return prototype->upvalues[upvalueIndex - 1]->str;
    }
  }

  return nullptr;
}

/**
 * Resolves upvalue `n` of the closure at `funcindex` through `aux_upvalue` and, when it exists, pushes its value onto
 * the stack and returns its name.
 */
extern "C" const char* lua_getupvalue(
  lua_State* const state,
  const int functionIndex,
  const int upvalueIndex
)
{
  TObject* valueSlot = nullptr;
  const char* const upvalueName = aux_upvalue(state, functionIndex, &valueSlot, upvalueIndex);
  if (upvalueName == nullptr) {
    return nullptr;
  }

  *state->top = *valueSlot;

  if (state->top >= state->ci->top && state->stack_last - state->top <= 1) {
    luaD_growstack(state, 1);
  }
  ++state->top;

  return upvalueName;
}

/**
 * Resolves upvalue `n` of the closure at `funcindex` through `aux_upvalue` and, when it exists, pops the stack top into
 * it and returns its name.
 */
extern "C" const char* lua_setupvalue(
  lua_State* const state,
  const int functionIndex,
  const int upvalueIndex
)
{
  TObject* valueSlot = nullptr;
  const char* const upvalueName = aux_upvalue(state, functionIndex, &valueSlot, upvalueIndex);
  if (upvalueName == nullptr) {
    return nullptr;
  }

  // Added in our engine implementation: the object the value goes into, a C closure or a Lua closure's upvalue.
  const TObject* const functionObject =
    functionIndex <= 0 ? negindex(state, functionIndex) : &state->base[functionIndex - 1];
  GCObject* const owner = functionObject->tt == LUA_CFUNCTION
    ? static_cast<GCObject*>(functionObject->value.p)
    : valtogco(static_cast<LClosure*>(functionObject->value.p)->upvals[upvalueIndex - 1]);

  --state->top;
  *valueSlot = *state->top;
  LuaGcBarrierValue(state, owner, *valueSlot); // Added in our engine implementation: Lua 5.1's lua_setupvalue barrier

  return upvalueName;
}

/**
 * Flushes pending buffer bytes as one Lua string lane, then concatenates
 * all buffered segments and resets buffer nesting level to one.
 */
void luaL_pushresult(
  luaL_Buffer* const buffer
)
{
  const auto bufferedLength = buffer->p - buffer->buffer;
  if (bufferedLength != 0) {
    lua_pushlstring(buffer->L, buffer->buffer, static_cast<size_t>(bufferedLength));
    ++buffer->lvl;
    buffer->p = buffer->buffer;
  }

  lua_concat(buffer->L, buffer->lvl);
  buffer->lvl = 1;
}

/**
 * Resolves one stack lane by positive or negative index, converts it to a
 * string when needed, and returns the resulting byte length.
 */
[[nodiscard]] size_t lua_strlen(
  lua_State* const state,
  const int idx
)
{
  TObject* object = nullptr;
  if (idx <= 0) {
    // `negindex`, not `top + idx`. Anything at or below LUA_REGISTRYINDEX is a
    // pseudo-index - the registry, the globals table, or a C closure upvalue -
    // and top-relative arithmetic sends those far below the stack base, where
    // the guard below answers 0. `string.gfind` measures its subject through
    // `lua_upvalueindex(1)`, so every iterator built by it saw a zero-length
    // subject, matched nothing, and yielded no words at all: `WrapText`
    // returned no lines and every wrapped string in the UI - dialog bodies,
    // tooltips - came out blank.
    object = negindex(state, idx);
  } else {
    object = &state->base[idx - 1];
    if (object >= state->top) {
      return 0;
    }
  }

  if (object == nullptr) {
    return 0;
  }

  if (object->tt == LUA_TSTRING) {
    return static_cast<TString*>(object->value.p)->len;
  }

  LuaNoteUpvalueWritten(state, idx); // Added in our engine implementation
  if (luaV_tostring(state, object) == 0) {
    return 0;
  }

  return static_cast<TString*>(object->value.p)->len;
}

/**
 * Formats one Lua type-mismatch message (`"%s expected, got %s"`) and raises
 * argument error for the offending stack index.
 */
static int tag_error(
  const int expectedTag,
  const int argumentIndex,
  lua_State* const state
)
{
  const char* const expectedName = lua_typename(state, expectedTag);
  const int gotTag = lua_type(state, argumentIndex);
  const char* const gotName = lua_typename(state, gotTag);
  const char* const message = lua_pushfstring(state, "%s expected, got %s", expectedName, gotName);
  return luaL_argerror(state, argumentIndex, message);
}

// ---------------------------------------------------------------------
// Public C API accessors that were still resolving to the prebuilt
// LuaPlus library.
//
// Every one of these reads the lua_State and global_State this tree
// builds, and the library's copies read them at stock offsets - so each
// was a live fault waiting for the first script that touched it.
// lua_getmetatable was the one that fired: tostring(ClientVersion) in
// init_faf.lua reached luaL_callmeta, and the library's copy compared
// against a defaultmeta it found at the wrong place and pushed a table
// that was not one.
// ---------------------------------------------------------------------

/**
 * Pushes the metatable governing one value and always reports success. That is a fork change: stock Lua returns 0 and
 * pushes nothing when the value has no metatable of its own, whereas here every type has one.
 */
int lua_getmetatable(
  lua_State* const state,
  const int objindex
)
{
  const TObject* const object = luaA_indexAcceptable(state, objindex);
  Table* const metatable = luaT_getmetatable(state, object);

  state->top->tt = static_cast<int>(metatable->tt);
  state->top->value.p = metatable;
  api_incr_top(state);
  return 1;
}

/**
 * Returns the raw pointer behind a userdata slot: the payload for a full userdata, the stored pointer for a light one.
 * Without one it resolved to the prebuilt LuaPlus copy, which tests stock's LUA_TUSERDATA of 7.
 */
void* lua_touserdata(
  lua_State* const state,
  const int idx
)
{
  const TObject* const object = luaA_indexAcceptable(state, idx);
  if (object == nullptr) {
    return nullptr;
  }

  switch (object->tt) {
  case LUA_TUSERDATA:
    return static_cast<std::uint8_t*>(object->value.p) + sizeof(Udata);
  case LUA_TLIGHTUSERDATA:
    return LightPointer(object->value);
  default:
    return nullptr;
  }
}

/**
 * Reads one stack slot as a number, parsing a numeric string on the way
 * through a scratch slot. Anything else reads as zero.
 */
lua_Number lua_tonumber(
  lua_State* const state,
  const int idx
)
{
  const TObject* object = luaA_indexAcceptable(state, idx);
  if (object == nullptr) {
    return 0.0f;
  }

  TObject scratch{};
  if (object->tt != LUA_TNUMBER) {
    object = luaV_tonumber(object, &scratch);
    if (object == nullptr) {
      return 0.0f;
    }
  }

  return platform::NanFromPc(object->value.n);
}

/**
 * Reports whether one stack slot is a number or a string that parses as
 * one.
 */
int lua_isnumber(
  lua_State* const state,
  const int idx
)
{
  const TObject* const object = luaA_indexAcceptable(state, idx);
  if (object == nullptr) {
    return 0;
  }

  TObject scratch{};
  return (object->tt == LUA_TNUMBER || luaV_tonumber(object, &scratch) != nullptr) ? 1 : 0;
}

/**
 * Reports whether one stack slot holds a string. Note this fork does not
 * accept a number here the way stock Lua does - the tag test is exact.
 */
int lua_isstring(
  lua_State* const state,
  const int idx
)
{
  const TObject* const object = luaA_indexAcceptable(state, idx);
  return (object != nullptr && object->tt == LUA_TSTRING) ? 1 : 0;
}

/**
 * Compares two stack slots by identity, without consulting `__eq`.
 */
int lua_rawequal(
  lua_State* const state,
  const int index1,
  const int index2
)
{
  const TObject* const left = luaA_indexAcceptable(state, index1);
  const TObject* const right = luaA_indexAcceptable(state, index2);
  return (left != nullptr && right != nullptr && luaO_rawequalObj(left, right) != 0) ? 1 : 0;
}

/**
 * Orders two stack slots with full `__lt` semantics.
 */
int lua_lessthan(
  lua_State* const state,
  const int index1,
  const int index2
)
{
  const TObject* const left = luaA_indexAcceptable(state, index1);
  const TObject* const right = luaA_indexAcceptable(state, index2);
  if (left == nullptr || right == nullptr) {
    return 0;
  }

  return luaV_lessthan(state, left, right);
}

/**
 * Reads one stack slot and reports whether it is "truthy" - anything except nil and the boolean `false` counts as true.
 * An out-of-range positive index (at or past the stack top) short-circuits to false without consulting the tag at all.
 */
int lua_toboolean(
  lua_State* const state,
  const int idx
)
{
  TObject* object = nullptr;
  if (idx <= 0) {
    object = negindex(state, idx);
  } else {
    object = &state->base[idx - 1];
    if (object >= state->top) {
      return 0;
    }
  }

  return (object != nullptr && object->tt != LUA_TNIL && (object->tt != LUA_TBOOLEAN || object->value.b != 0)) ? 1 : 0;
}

/**
 * Added in our engine implementation: the function a C function value calls.
 */
lua_CFunction lua_tocfunction(
  lua_State* const state,
  const int idx
)
{
  const TObject* const object = luaA_indexAcceptable(state, idx);
  if (object == nullptr || object->tt != LUA_CFUNCTION) {
    return nullptr;
  }
  return static_cast<const Closure*>(object->value.p)->c.f;
}

/**
 * Returns an identity pointer for the collectable value at one index - the payload itself for userdata, the object for
 * everything else, and nothing for values that are not collectable.
 */
const void* lua_topointer(
  lua_State* const state,
  const int idx
)
{
  const TObject* const object = luaA_indexAcceptable(state, idx);
  if (object == nullptr) {
    return nullptr;
  }

  switch (object->tt) {
  case LUA_TLIGHTUSERDATA:
    return LightPointer(object->value);
  case LUA_TTABLE:
  case LUA_CFUNCTION:
  case LUA_TFUNCTION:
  case LUA_TTHREAD:
    return object->value.p;
  case LUA_TUSERDATA:
    // Full userdata identifies by its payload, which starts one header past the
    // object.
    return static_cast<const std::uint8_t*>(object->value.p) + sizeof(Udata);
  default:
    return nullptr;
  }
}

/**
 * Returns the coroutine at one index, or nothing when the slot holds
 * something else.
 */
lua_State* lua_tothread(
  lua_State* const state,
  const int idx
)
{
  const TObject* const object = luaA_indexAcceptable(state, idx);
  if (object == nullptr || object->tt != LUA_TTHREAD) {
    return nullptr;
  }

  return static_cast<lua_State*>(object->value.p);
}

/**
 * Moves `n` values off one thread's stack and onto another's, in order.
 * Both threads share a global_State, so the values are copied as they are.
 */
void lua_xmove(
  lua_State* const from,
  lua_State* const to,
  const int n
)
{
  from->top -= n;
  for (int index = 0; index < n; ++index) {
    *to->top = from->top[index];
    api_incr_top(to);
  }
}

/**
 * Makes room for `size` more slots, growing the stack and widening the current frame's ceiling if that is what it
 * takes. Reports failure only when the request would push the frame past the API stack limit.
 */
int lua_checkstack(
  lua_State* const state,
  const int size
)
{
  constexpr int kMaxApiStackSlots = 0x800;

  // In 64 bits: a huge size must not wrap round to one that fits.
  if (static_cast<std::int64_t>(size) + (state->top - state->base) > kMaxApiStackSlots) {
    return 0;
  }

  if (state->stack_last - state->top <= size) {
    luaD_growstack(state, size);
  }

  StkId const requiredTop = state->top + size;
  if (state->ci->top < requiredTop) {
    state->ci->top = requiredTop;
  }

  return 1;
}

/**
 * Requires that an argument slot exists at all.
 */
void luaL_checkany(
  lua_State* const state,
  const int narg
)
{
  if (lua_type(state, narg) == LUA_TNONE) {
    (void)luaL_argerror(state, narg, "value expected");
  }
}

/**
 * Requires that an argument slot holds exactly type `t`.
 */
void luaL_checktype(
  lua_State* const state,
  const int narg,
  const int t
)
{
  if (lua_type(state, narg) != t) {
    (void)tag_error(t, narg, state);
  }
}

/**
 * Requires that an argument slot reads as a string, optionally reporting
 * its length.
 */
const char* luaL_checklstring(
  lua_State* const state,
  const int narg,
  size_t* const len
)
{
  const char* const text = lua_tostring(state, narg);
  if (text == nullptr) {
    (void)tag_error(LUA_TSTRING, narg, state);
  }

  if (len != nullptr) {
    *len = lua_strlen(state, narg);
  }

  return text;
}

/**
 * Same as `luaL_checklstring`, except an absent or nil argument yields
 * the caller's default.
 */
const char* luaL_optlstring(
  lua_State* const state,
  const int narg,
  const char* const def,
  size_t* const len
)
{
  if (lua_type(state, narg) > LUA_TNIL) {
    return luaL_checklstring(state, narg, len);
  }

  if (len != nullptr) {
    *len = (def != nullptr) ? std::strlen(def) : 0u;
  }

  return def;
}

/**
 * Requires that an argument slot reads as a number. Zero is ambiguous - lua_tonumber returns it both for the number
 * zero and for anything unconvertible - so that one case is re-tested with lua_isnumber.
 */
lua_Number luaL_checknumber(
  lua_State* const state,
  const int narg
)
{
  const lua_Number value = lua_tonumber(state, narg);
  if (value == 0.0f && lua_isnumber(state, narg) == 0) {
    (void)tag_error(LUA_TNUMBER, narg, state);
  }

  return value;
}

/**
 * Advances one table traversal: takes the key on top, replaces it with the next key and pushes that key's value. On
 * reaching the end it pops the key and reports 0.
 */
int lua_next(
  lua_State* const state,
  const int idx
)
{
  const TObject* const table = luaA_index(state, idx);
  const int hasMore = luaH_next(state, static_cast<Table*>(table->value.p), state->top - 1);

  if (hasMore == 0) {
    --state->top; // traversal finished: drop the key
    return 0;
  }

  api_incr_top(state); // key was replaced in place; publish its value
  return hasMore;
}

/**
 * Pushes `t[n]` for an integer key without consulting `__index`.
 */
void lua_rawgeti(
  lua_State* const state,
  const int idx,
  const int n
)
{
  const TObject* const table = luaA_index(state, idx);
  *state->top = *luaH_getnum(static_cast<Table*>(table->value.p), n);
  api_incr_top(state);
}

/**
 * Raises the value on top of the stack as an error.
 */
int lua_error(
  lua_State* const state
)
{
  luaG_errormsg(state);
}

/**
 * Pushes the environment of the function at `idx`; anything that is not a
 * Lua closure answers with the running thread's globals.
 */
void lua_getfenv(
  lua_State* const state,
  const int idx
)
{
  const TObject* const object = luaA_index(state, idx);
  const TObject* const environment =
    (object->tt == LUA_TFUNCTION) ? &static_cast<GCObject*>(object->value.p)->cl.l.g : &state->_gt;

  *state->top = *environment;
  api_incr_top(state);
}

/**
 * Pops a value and installs it as the environment of the Lua closure at `idx`. The value is consumed either way; only
 * the assignment is conditional.
 */
int lua_setfenv(
  lua_State* const state,
  const int idx
)
{
  TObject* const object = luaA_index(state, idx);
  --state->top;

  if (object->tt != LUA_TFUNCTION) {
    return 0;
  }

  static_cast<GCObject*>(object->value.p)->cl.l.g = *state->top;
  // Added in our engine implementation: Lua 5.1's lua_setfenv barrier.
  LuaGcBarrierValue(state, static_cast<GCObject*>(object->value.p), *state->top);
  return 1;
}

/**
 * Answers a table's length the way this fork defines it: an `n` field wins outright; otherwise it is the larger of the
 * array part's last non-nil index and the largest numeric key in the hash part.
 */
int lua_getn(
  lua_State* const state,
  const int index
)
{
  const TObject* const object = luaA_index(state, index);
  Table* const table = static_cast<Table*>(object->value.p);

  TString* const nField = luaS_newlstr(state, "n", 1u);
  const TObject* const recorded = luaH_getstr(table, nField);
  if (recorded->tt == LUA_TNUMBER) {
    return fa::TruncateToInt(recorded->value.n);
  }

  // Walk the array part back to its last non-nil slot. An empty or
  // all-nil array leaves the index at -1, so the count comes out zero.
  int lastArrayIndex = table->sizearray - 1;
  for (; lastArrayIndex >= 0; --lastArrayIndex) {
    if (table->array[lastArrayIndex].tt != LUA_TNIL) {
      break;
    }
  }

  auto largest = static_cast<float>(lastArrayIndex + 1);

  const Node* node = table->node;
  for (int remaining = 1 << table->lsizenode; remaining != 0; --remaining, ++node) {
    if (node->KeyIs(LUA_TNUMBER) && node->i_val.tt != LUA_TNIL && node->KeyValue().n > largest) {
      largest = node->KeyValue().n;
    }
  }

  return fa::TruncateToInt(largest);
}

/**
 * Returns light-userdata pointer for one stack index (`nullptr` for
 * out-of-range/non-lightuserdata lanes).
 */
[[nodiscard]] void* lua_tolightuserdata(
  lua_State* const state,
  const int idx
)
{
  TObject* object = nullptr;
  if (idx <= 0) {
    object = negindex(state, idx);
  } else {
    object = &state->base[idx - 1];
    if (object >= state->top) {
      return nullptr;
    }
  }

  if (object == nullptr || object->tt != LUA_TLIGHTUSERDATA) {
    return nullptr;
  }

  return LightPointer(object->value);
}

/**
 * Chooses one suffix of stacked Lua string fragments to concatenate,
 * balancing total top-fragment length against fragment count.
 */
void adjuststack(
  luaL_Buffer* const buffer
)
{
  int fragmentsToConcat = 1;
  if (buffer->lvl <= 1) {
    return;
  }

  lua_State* const state = buffer->L;
  size_t topLength = lua_strlen(state, -1);
  int relativeIndex = -2;

  while (fragmentsToConcat < buffer->lvl) {
    const size_t currentLength = lua_strlen(state, relativeIndex);
    const int remainingFragments = buffer->lvl - fragmentsToConcat + 1;
    if (remainingFragments < 10 && topLength <= currentLength) {
      break;
    }

    topLength += currentLength;
    ++fragmentsToConcat;
    --relativeIndex;
  }

  lua_concat(state, fragmentsToConcat);
  buffer->lvl += 1 - fragmentsToConcat;
}

/**
 * Writes one quoted Lua string literal into the buffer, escaping embedded
 * NUL, newline, quote, and backslash bytes with the legacy Lua escape lane.
 */
void luaI_addquoted(
  lua_State* const state,
  const int argumentIndex,
  luaL_Buffer* const buffer
)
{
  char* const bufferEnd = reinterpret_cast<char*>(&buffer[1]);
  size_t remainingLength = 0;
  const char* source = luaL_checklstring(state, argumentIndex, &remainingLength);

  if (buffer->p >= bufferEnd) {
    luaL_prepbuffer(buffer);
  }

  *buffer->p++ = '"';
  for (; remainingLength != 0; ++source) {
    --remainingLength;

    switch (*source) {
    case '\0':
      luaL_addlstring(buffer, "\\000", 4u);
      break;

    case '\n':
    case '"':
    case '\\':
      if (buffer->p >= bufferEnd) {
        luaL_prepbuffer(buffer);
      }

      *buffer->p++ = '\\';
      if (buffer->p >= bufferEnd) {
        luaL_prepbuffer(buffer);
      }

      *buffer->p = *source;
      ++buffer->p;
      break;

    default:
      if (buffer->p >= bufferEnd) {
        luaL_prepbuffer(buffer);
      }

      *buffer->p = *source;
      ++buffer->p;
      break;
    }
  }

  --remainingLength;
  if (buffer->p >= bufferEnd) {
    luaL_prepbuffer(buffer);
  }

  *buffer->p++ = '"';
}

/**
 * Compares two tagged Lua values with raw-equality semantics (no
 * metamethod dispatch), including exact-number and pointer-lane equality.
 */
int luaO_rawequalObj(
  const TObject* const t1,
  const TObject* const t2
)
{
  if (t1->tt != t2->tt) {
    return 0;
  }

  switch (t1->tt) {
  case LUA_TNIL:
    return 1;
  case LUA_TNUMBER:
    return (t1->value.n == t2->value.n) ? 1 : 0;
  case LUA_TBOOLEAN:
    // Booleans are written through `b`, which on x64 leaves the upper half of
    // `p` holding whatever the slot held before, so compare `b`.
    return (t1->value.b == t2->value.b) ? 1 : 0;
  default:
    return (t1->value.p == t2->value.p) ? 1 : 0;
  }
}

/**
 * Starts one varargs lane for `format`, forwards to `luaO_pushvfstring`,
 * then returns that pushed Lua string pointer.
 */
const char* luaO_pushfstring(
  lua_State* const state,
  const char* const format,
  ...
)
{
  va_list argp;
  va_start(argp, format);
  const char* const pushedString = luaO_pushvfstring(state, format, argp);
  va_end(argp);
  return pushedString;
}

/**
 * Interns one C-string, writes that tagged string object into caller-chosen
 * stack slot `slot`, and moves `L->top` to one-past that slot.
 */
TString* PushLuaStringAtStackSlot(
  lua_State* const L,
  TObject* const slot,
  const char* const source
)
{
  TString* const stringObject = luaS_newlstr(L, source, std::strlen(source));
  slot->tt = stringObject->tt;
  slot->value.p = stringObject;
  L->top = slot + 1;
  return stringObject;
}

/**
 * Interns one Lua string, writes the tagged string object into the current
 * stack slot, and grows the stack if only one slot of headroom remains.
 */
TString* pushstr(
  lua_State* const state,
  const char* const source
)
{
  TObject* const top = state->top;
  TString* const stringObject = luaS_newlstr(state, source, std::strlen(source));
  top->tt = stringObject->tt;
  top->value.p = stringObject;

  if (state->stack_last - state->top <= 1) {
    luaD_growstack(state, 1);
  }

  ++state->top;
  return stringObject;
}

/**
 * Rebuilds the Lua interned-string hash table to `newsize`, rehashing all
 * existing `TString` nodes and releasing the previous bucket array.
 */
void luaS_resize(
  lua_State* const state,
  const int newsize
)
{
  // Added in our engine implementation: Lua 5.1's luaS_resize waits while the incremental sweep walks the buckets.
  if (lua::igc::StringSweepInProgress(state->l_G)) {
    return;
  }
  GCObject** const newHash = luaM_newvector<GCObject*>(state, static_cast<lu_mem>(newsize));
  global_State* const globalState = state->l_G;
  if (newsize > 0) {
    std::memset(newHash, 0, static_cast<std::size_t>(sizeof(GCObject*) * newsize));
  }

  for (int bucketIndex = 0; bucketIndex < globalState->strt.size; ++bucketIndex) {
    GCObject* node = globalState->strt.hash[bucketIndex];
    while (node != nullptr) {
      GCObject* const next = node->gch.next;
      const int newBucket = static_cast<int>(node->ts.hash & static_cast<lu_hash>(newsize - 1));
      node->gch.next = newHash[newBucket];
      newHash[newBucket] = node;
      node = next;
    }
  }

  luaM_freearray<GCObject*>(state, globalState->strt.hash, static_cast<lu_mem>(globalState->strt.size));
  globalState->strt.hash = newHash;
  globalState->strt.size = newsize;
}

/**
 * Added in our engine implementation (`lua_GcUpdate`): luaM_realloc for a new string, which goes into the log of new
 * objects here: a call more in newlstr changes the machine code of the interpreter's loop, which inlines that.
 */
[[gnu::noinline]] void* LuaNewStringBlock(
  lua_State* const state,
  void* const block,
  const lu_mem oldSize,
  const lu_mem size,
  const lu_mem accountedOldSize,
  const lu_mem accountedSize
)
{
  void* const string = luaM_realloc(state, block, oldSize, size, accountedOldSize, accountedSize);
  lua::gc_log::Note(state->l_G, lua::gc_log::kStrings, static_cast<GCObject*>(string));
  return string;
}

/**
 * Allocates one `TString`, copies payload bytes plus terminating NUL, links it into the string-table bucket chain, and
 * triggers table growth when string usage exceeds bucket count.
 */
[[nodiscard]] static TString* newlstr(
  const lu_hash hashValue,
  lua_State* const state,
  const char* const source,
  const std::size_t length
)
{
  constexpr int kLuaStringTableMaxGrowth = 0x3FFFFFFE;

  const LuaBlockSize size = sizestring(length);
  // Changed in our engine implementation: LuaNewStringBlock, which tells lua_GcUpdate about the string.
  GCObject* const object = static_cast<GCObject*>(LuaNewStringBlock(state, nullptr, 0u, size.real, 0u, size.accounted));
  TString* const stringObject = &object->ts;
  stringObject->len = length;
  stringObject->hash = hashValue;
  stringObject->marked = lua::igc::NewObjectMark(state->l_G); // Added in our engine implementation: 0, or the white
  stringObject->tt = LUA_TSTRING;
  stringObject->reserved = 0;

  if (length != 0 && source != nullptr) {
    // Raw char blob copy into Lua string storage.
    std::copy_n(source, length, stringObject->str);
  }
  stringObject->str[length] = '\0';

  global_State* const globalState = state->l_G;
  const int bucket = static_cast<int>(hashValue & static_cast<lu_hash>(globalState->strt.size - 1));
  object->gch.next = globalState->strt.hash[bucket];
  globalState->strt.hash[bucket] = object;

  const int stringUseCount = ++globalState->strt.nuse;
  const int bucketCount = globalState->strt.size;
  if (stringUseCount > bucketCount && bucketCount <= kLuaStringTableMaxGrowth) {
    luaS_resize(state, bucketCount * 2);
  }

  return stringObject;
}
