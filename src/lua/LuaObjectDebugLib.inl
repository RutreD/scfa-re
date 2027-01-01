// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included there: the debug library (ldblib).

/**
 * Returns local variable name/value pair for stack level arg-1 and local
 * index arg-2; returns `nil` when local index is unavailable.
 */
int LuaDebugGetLocal(
  lua_State* const state
)
{
  const int level = static_cast<int>(luaL_checknumber(state, 1));
  ::lua_Debug activationRecord{};
  if (lua_getstack(state, level, &activationRecord) == 0) {
    return luaL_argerror(state, 1, kLuaDebugLevelOutOfRange);
  }

  const int localIndex = static_cast<int>(luaL_checknumber(state, 2));
  const char* const localName = lua_getlocal(state, &activationRecord, localIndex);
  if (localName != nullptr) {
    lua_pushstring(state, localName);
    lua_pushvalue(state, -2);
    return 2;
  }

  lua_pushnil(state);
  return 1;
}

/**
 * Sets one local variable for stack level arg-1/local index arg-2 using
 * stack arg-3 and returns assigned local name (or nil).
 */
int LuaDebugSetLocal(
  lua_State* const state
)
{
  const int level = static_cast<int>(luaL_checknumber(state, 1));
  ::lua_Debug activationRecord{};
  if (lua_getstack(state, level, &activationRecord) == 0) {
    return luaL_argerror(state, 1, kLuaDebugLevelOutOfRange);
  }

  luaL_checkany(state, 3);
  const int localIndex = static_cast<int>(luaL_checknumber(state, 2));
  lua_pushstring(state, lua_setlocal(state, &activationRecord, localIndex));
  return 1;
}

/**
 * Returns upvalue name+value for function arg-1 and upvalue index arg-2;
 * returns 0 when index is out of range.
 */
int LuaDebugGetUpvalue(
  lua_State* const state
)
{
  const int upvalueIndex = static_cast<int>(luaL_checknumber(state, 2));
  luaL_checktype(state, 1, LUA_TFUNCTION);

  const char* const upvalueName = lua_getupvalue(state, 1, upvalueIndex);
  if (upvalueName != nullptr) {
    lua_pushstring(state, upvalueName);
    lua_insert(state, -2);
    return 2;
  }

  return 0;
}

/**
 * Writes function upvalue from stack arg-3 for function arg-1/index arg-2
 * and returns upvalue name when the write succeeds.
 */
int LuaDebugSetUpvalue(
  lua_State* const state
)
{
  luaL_checkany(state, 3);
  const int upvalueIndex = static_cast<int>(luaL_checknumber(state, 2));
  luaL_checktype(state, 1, LUA_TFUNCTION);

  const char* const upvalueName = lua_setupvalue(state, 1, upvalueIndex);
  if (upvalueName != nullptr) {
    lua_pushstring(state, upvalueName);
    lua_insert(state, -1);
    return 1;
  }

  return 0;
}

/**
 * Dispatches one debug-hook event to the registry-stored `h` callback,
 * passing event-name + current line (`nil` when line < 0).
 */
void LuaDebugHookCallback(
  lua_State* const state,
  ::lua_Debug* const activationRecord
)
{
  lua_pushlightuserdata(state, const_cast<char*>(kLuaDebugHookRegistryKey));
  lua_rawget(state, LUA_REGISTRYINDEX);
  if ((lua_type(state, -1) | 1) == LUA_TFUNCTION) {
    lua_pushstring(state, kLuaDebugHookEventNames[activationRecord->event]);

    const int currentLine = activationRecord->currentline;
    if (currentLine < 0) {
      lua_pushnil(state);
    } else {
      lua_pushnumber(state, static_cast<lua_Number>(currentLine));
    }

    lua_call(state, 2, 0);
  } else {
    lua_settop(state, -2);
  }
}

/**
 * Parses textual hook mask (`c`,`r`,`l`) plus count gate and returns packed
 * Lua hook mask bits.
 */
int LuaDebugBuildHookMask(
  const char* const maskSpec,
  const int count
)
{
  int mask = (std::strchr(maskSpec, 'c') != nullptr) ? LUA_MASKCALL : 0;
  if (std::strchr(maskSpec, 'r') != nullptr) {
    mask |= LUA_MASKRET;
  }
  if (std::strchr(maskSpec, 'l') != nullptr) {
    mask |= LUA_MASKLINE;
  }
  if (count > 0) {
    mask |= LUA_MASKCOUNT;
  }
  return mask;
}

/**
 * Sets or clears the active debug hook based on arg-1 (`nil` clears),
 * then stores callback object in registry key `h`.
 */
int LuaDebugSetHook(
  lua_State* const state
)
{
  if (lua_type(state, 1) > LUA_TNIL) {
    const char* const maskSpec = luaL_checklstring(state, 2, nullptr);
    const int count = static_cast<int>(luaL_optnumber(state, 3, 0.0));
    const int mask = LuaDebugBuildHookMask(maskSpec, count);
    lua_sethook(state, &LuaDebugHookCallback, mask, count);
  } else {
    lua_settop(state, 1);
    lua_sethook(state, nullptr, 0, 0);
  }

  lua_pushlightuserdata(state, const_cast<char*>(kLuaDebugHookRegistryKey));
  lua_pushvalue(state, 1);
  lua_rawset(state, LUA_REGISTRYINDEX);
  return 0;
}

/**
 * Returns the current hook callback object (`h` or `"external hook"`),
 * active hook mask string, and hook count.
 */
int LuaDebugGetHook(
  lua_State* const state
)
{
  const int mask = lua_gethookmask(state);
  const auto hook = lua_gethook(state);
  const auto localHook = &LuaDebugHookCallback;
  if (hook == nullptr || hook == localHook) {
    lua_pushlightuserdata(state, const_cast<char*>(kLuaDebugHookRegistryKey));
    lua_rawget(state, LUA_REGISTRYINDEX);
  } else {
    lua_pushlstring(state, kLuaDebugExternalHookLabel, std::strlen(kLuaDebugExternalHookLabel));
  }

  char maskString[8]{};
  int writeIndex = 0;
  if ((mask & LUA_MASKCALL) != 0) {
    maskString[writeIndex++] = 'c';
  }
  if ((mask & LUA_MASKRET) != 0) {
    maskString[writeIndex++] = 'r';
  }
  if ((mask & LUA_MASKLINE) != 0) {
    maskString[writeIndex++] = 'l';
  }

  maskString[writeIndex] = '\0';
  lua_pushstring(state, maskString);
  lua_pushnumber(state, static_cast<lua_Number>(lua_gethookcount(state)));
  return 3;
}

/**
 * Runs one interactive debug REPL on stdin/stderr until EOF or `cont\\n`,
 * executing each entered line with `lua_dostring`.
 */
int LuaDebugConsole(
  lua_State* const state
)
{
  char inputBuffer[kLuaDebugInputBufferSize]{};

  // `stderr` and `stdin` are MSVC8's `&__iob_func()[2]` and `&__iob_func()[0]`.
  std::fputs(kLuaDebugPrompt, stderr);

  if (std::fgets(inputBuffer, kLuaDebugReadLineLimit, stdin) == nullptr) {
    return 0;
  }

  do {
    if (std::strcmp(inputBuffer, kLuaDebugContinueToken) == 0) {
      break;
    }

    lua_dostring(state, inputBuffer);
    lua_settop(state, 0);

    std::fputs(kLuaDebugPrompt, stderr);
  } while (std::fgets(inputBuffer, kLuaDebugReadLineLimit, stdin) != nullptr);

  return 0;
}

/**
 * Populates one `lua_Debug` function-source lane from function object type:
 * C closure (`=[C]`) or Lua prototype-backed closure info.
 */
void LuaDebugPopulateFuncInfo(
  ::lua_Debug* const activationRecord,
  TObject* const functionObject
)
{
  if (functionObject->tt == LUA_CFUNCTION) {
    activationRecord->source = "=[C]";
    activationRecord->linedefined = -1;
    activationRecord->what = "C";
    luaO_chunkid(activationRecord->short_src, activationRecord->source, LUA_IDSIZE);
    return;
  }

  const auto* const closure = static_cast<const Closure*>(functionObject->value.p);
  const Proto* const proto = closure->l.p;
  activationRecord->source = proto->source->str;
  activationRecord->linedefined = proto->lineDefined;
  activationRecord->what = (proto->lineDefined == 0) ? "main" : "Lua";
  luaO_chunkid(activationRecord->short_src, activationRecord->source, LUA_IDSIZE);
}

/**
 * Fills one activation record for a frame that only exists as a tail call, where there is no function object left to
 * describe, and pushes a nil in place of the function `lua_getinfo` would otherwise have left behind.
 */
void info_tailcall(
  ::lua_Debug* const activationRecord,
  lua_State* const state
)
{
  activationRecord->namewhat = "";
  activationRecord->name = "";
  activationRecord->currentline = -1;
  activationRecord->linedefined = -1;
  activationRecord->what = "tail";
  activationRecord->source = "=(tail call)";
  luaO_chunkid(activationRecord->short_src, activationRecord->source, LUA_IDSIZE);
  activationRecord->nups = 0;
  state->top->tt = LUA_TNIL;
}

/**
 * Fills the activation record for one frame, a field per option letter. An unrecognised letter leaves the record alone
 * and makes the whole call report failure, but the rest of the string is still processed.
 */
int auxgetinfo(
  const char* what,
  TObject* const functionObject,
  ::lua_Debug* const activationRecord,
  lua_State* const state,
  CallInfo* const ci
)
{
  int status = 1;

  for (; *what != '\0'; ++what) {
    switch (*what) {
    case 'S':
      LuaDebugPopulateFuncInfo(activationRecord, functionObject);
      break;

    case 'f':
      // Parked at the top for lua_getinfo to publish once it has
      // seen an 'f' in the option string.
      *state->top = *functionObject;
      break;

    case 'l':
      activationRecord->currentline = (ci != nullptr) ? currentline(ci) : -1;
      break;

    case 'n': {
      const char* nameWhat = (ci != nullptr) ? getfuncname(&activationRecord->name, ci) : nullptr;
      activationRecord->namewhat = nameWhat;
      if (nameWhat == nullptr) {
        // Not resolvable from the call site, so fall back to
        // whatever global happens to hold this function.
        const char* const globalName = travglobals(state, functionObject);
        activationRecord->name = globalName;
        activationRecord->namewhat = (globalName != nullptr) ? "global" : "";
      }
      break;
    }

    case 'u':
      activationRecord->nups = static_cast<const Closure*>(functionObject->value.p)->c.nupvalues;
      break;

    default:
      status = 0;
      break;
    }
  }

  return status;
}

/**
 * Formats one Lua bytecode instruction into a debug line with source line,
 * instruction index, opcode mnemonic, and decoded operand lane values.
 */
const char* LuaDebugBuildOpcodeText(
  const Proto* const proto,
  const int instructionIndex,
  const std::span<char> outputBuffer
)
{
  const Instruction instruction = lua::joined_ops::Plain(proto->code[instructionIndex]);
  const auto opcode = static_cast<unsigned int>(instruction) & kLuaOpcodeMask;
  const int sourceLine = proto->lineinfo != nullptr ? proto->lineinfo[instructionIndex] : 0;
  std::snprintf(outputBuffer.data(), outputBuffer.size(), "(%4d) %4d - ", sourceLine, instructionIndex);

  const std::size_t written = std::strlen(outputBuffer.data());
  char* const writeCursor = outputBuffer.data() + written;
  const std::size_t room = outputBuffer.size() - written;
  const auto mode = kLuaOpcodeModes[opcode] & kLuaOpcodeModeMask;
  const auto registerA = static_cast<unsigned int>(instruction) >> kLuaInstructionAFieldShift;

  if (mode == 0) {
    std::snprintf(
      writeCursor,
      room,
      "%-12s%4u %4u %4u",
      kLuaOpcodeNames[opcode],
      registerA,
      (static_cast<unsigned int>(instruction) >> kLuaInstructionBFieldShift) & kLuaInstructionBOrCMask,
      (static_cast<unsigned int>(instruction) >> kLuaInstructionCFieldShift) & kLuaInstructionBOrCMask
    );
  } else if (mode == 1) {
    std::snprintf(
      writeCursor,
      room,
      "%-12s%4u %4u",
      kLuaOpcodeNames[opcode],
      registerA,
      (static_cast<unsigned int>(instruction) >> kLuaInstructionCFieldShift) & kLuaInstructionABxMask
    );
  } else if (mode == 2) {
    std::snprintf(
      writeCursor,
      room,
      "%-12s%4u %4d",
      kLuaOpcodeNames[opcode],
      registerA,
      static_cast<int>(
        ((static_cast<unsigned int>(instruction) >> kLuaInstructionCFieldShift) & kLuaInstructionABxMask)
      ) -
        kLuaInstructionSignedBxBias
    );
  }

  return outputBuffer.data();
}

/**
 * Builds one Lua table describing function bytecode: fixed fields
 * (`maxstack`, `numparams`) plus formatted per-instruction listing lines.
 */
int LuaDebugListCode(
  lua_State* const state
)
{
  if (lua_type(state, 1) != LUA_TFUNCTION) {
    luaL_argerror(state, 1, "Lua function expected");
  }

  auto* const stackValueObject = static_cast<GCObject*>(state->ci->base->value.p);
  Proto* const proto = stackValueObject->cl.l.p;

  lua_newtable(state);

  lua_pushstring(state, "maxstack");
  lua_pushnumber(state, static_cast<lua_Number>(proto->maxstacksize));
  lua_rawset(state, -3);

  lua_pushstring(state, "numparams");
  lua_pushnumber(state, static_cast<lua_Number>(proto->numparams));
  lua_rawset(state, -3);

  char opcodeText[100]{};
  for (int instructionIndex = 0; instructionIndex < proto->sizecode; ++instructionIndex) {
    lua_pushnumber(state, static_cast<lua_Number>(instructionIndex + 1));
    lua_pushstring(state, LuaDebugBuildOpcodeText(proto, instructionIndex, std::span<char>(opcodeText)));
    lua_settable(state, -3);
  }

  return 1;
}

/**
 * Returns one table containing function constant slots (`proto->k`) indexed
 * from 1..sizek for Lua function arg-1.
 */
int LuaDebugListConstants(
  lua_State* const state
)
{
  if (lua_type(state, 1) != LUA_TFUNCTION) {
    luaL_argerror(state, 1, "Lua function expected");
  }

  auto* const closureObject = static_cast<GCObject*>(state->ci->base->value.p);
  Proto* const proto = closureObject->cl.l.p;

  lua_newtable(state);
  for (int constantIndex = 0; constantIndex < proto->sizek; ++constantIndex) {
    lua_pushnumber(state, static_cast<lua_Number>(constantIndex + 1));
    luaA_pushobject(state, &proto->k[constantIndex]);
    lua_settable(state, -3);
  }
  return 1;
}

/**
 * Pushes all local variable names visible at the requested pc lane (arg-2)
 * for function arg-1 and returns pushed name count.
 */
int LuaDebugListLocals(
  lua_State* const state
)
{
  const int pc = static_cast<int>(luaL_checknumber(state, 2)) - 1;

  // An engine function has no locals to list.
  if (lua_type(state, 1) != LUA_TFUNCTION) {
    luaL_argerror(state, 1, "Lua function expected");
  }

  auto* const closureObject = static_cast<GCObject*>(state->ci->base->value.p);
  const Proto* const proto = closureObject->cl.l.p;

  int localNumber = 1;
  for (const char* localName = luaF_getlocalname(proto, 1, pc); localName != nullptr;
       localName = luaF_getlocalname(proto, localNumber, pc)) {
    lua_pushstring(state, localName);
    ++localNumber;
  }
  return localNumber - 1;
}

[[nodiscard]] std::size_t AlignSizeToEight(
  const std::size_t value
)
{
  return (value + 7u) & ~7uz;
}

void LuaDebugAppendGcObject(
  lua_State* const state,
  Table* const outputTable,
  int& nextIndex,
  GCObject* const object
)
{
  TObject* const slot = luaH_setnum(state, outputTable, ++nextIndex);
  slot->tt = static_cast<int>(object->gch.tt);
  slot->value.p = object;
}

void LuaDebugAppendNumber(
  lua_State* const state,
  Table* const outputTable,
  int& nextIndex,
  const float number
)
{
  TObject* const slot = luaH_setnum(state, outputTable, ++nextIndex);
  slot->tt = LUA_TNUMBER;
  slot->value.n = platform::NanToPc(number);
}

/**
 * Returns (and lazily initializes) the registry weak-key table at numeric
 * key `3` used by Lua debug allocation-size bookkeeping.
 */
Table* LuaDebugGetSizesTable(
  lua_State* const state
)
{
  Table* const registryTable = static_cast<Table*>(state->l_G->_registry.value.p);
  TObject* const sizesSlot = luaH_setnum(state, registryTable, kLuaRegistryAllocationSizesKey);
  if (sizesSlot->tt != LUA_TTABLE) {
    lua_newtable(state);
    lua_newtable(state);
    lua_pushlstring(state, "__mode", 6u);
    lua_pushlstring(state, "k", 1u);
    lua_rawset(state, -3);
    lua_setmetatable(state, -2);
    *sizesSlot = *(state->top - 1);
    LuaTableWritten(registryTable); // Added in our engine implementation: a collection may have run since luaH_setnum
    LuaGcBarrierTable(state, registryTable);
    --state->top;
  }

  return static_cast<Table*>(sizesSlot->value.p);
}

/**
 * Builds and returns a flat debug table with every tracked GC object from
 * root GC lists and interned-string buckets.
 */
int LuaDebugAllObjects(
  lua_State* const state
)
{
  lua_newtable(state);
  auto* const outputTable = static_cast<Table*>((state->top - 1)->value.p);
  int objectIndex = 0;
  lua_setgcthreshold(state, 0);

  global_State* const globalState = state->l_G;
  lua::FinishSweepAfter(globalState); // Added in our engine implementation: lua_GcSweepAfter
  ++globalState->gcTraversalLockDepth;

  for (GCObject* object = globalState->rootgc; object != nullptr; object = object->gch.next) {
    if (object != valtogco(outputTable)) {
      LuaDebugAppendGcObject(state, outputTable, objectIndex, object);
    }
  }

  for (GCObject* object = globalState->rootgc1; object != nullptr; object = object->gch.next) {
    LuaDebugAppendGcObject(state, outputTable, objectIndex, object);
  }

  for (GCObject* object = globalState->rootudata; object != nullptr; object = object->gch.next) {
    LuaDebugAppendGcObject(state, outputTable, objectIndex, object);
  }

  const stringtable& stringTable = globalState->strt;
  if (stringTable.hash != nullptr) {
    for (int bucketWalk = 0; bucketWalk < stringTable.size; ++bucketWalk) {
      for (GCObject* object = stringTable.hash[bucketWalk]; object != nullptr; object = object->gch.next) {
        LuaDebugAppendGcObject(state, outputTable, objectIndex, object);
      }
    }
  }

  --globalState->gcTraversalLockDepth;
  return 1;
}

/**
 * Pushes the debug allocation-info table returned by `lua::getsizes` onto
 * the Lua stack as a raw internal `TObject`.
 */
int LuaDebugAllocInfo(
  lua_State* const state
)
{
  lua_setgcthreshold(state, 0);
  Table* const sizesTable = LuaDebugGetSizesTable(state);

  TObject* const top = state->top;
  top->tt = static_cast<int>(sizesTable->tt);
  top->value.p = sizesTable;
  state->top = top + 1;
  return 1;
}

/**
 * Toggles global allocation tracking gate from boolean arg-1.
 */
int LuaDebugTrackAllocations(
  lua_State* const state
)
{
  if (lua_type(state, 1) != LUA_TBOOLEAN) {
    luaL_argerror(state, 1, "boolean expected");
  }

  state->l_G->allocationTrackingEnabled = static_cast<lu_byte>(lua_toboolean(state, 1));
  return 0;
}

/**
 * Each is the fixed header of the object, with the variable tail added
 * separately below.
 */
constexpr std::size_t kLuaTableFixedBytes = 0x24;    // sizeof(Table)
constexpr std::size_t kLuaCClosureFixedBytes = 0x40; // CClosure, TObject upvalues
constexpr std::size_t kLuaLClosureFixedBytes = 0x1C; // LClosure, UpVal* upvalues
constexpr std::size_t kLuaUdataFixedBytes = 0x10;    // sizeof(Udata)
constexpr std::size_t kLuaThreadFixedBytes = 0x48;   // sizeof(lua_State)

/**
 * Returns aligned byte size for one Lua `TObject` payload by exact runtime
 * type tag rules used by debug allocation helpers.
 */
std::size_t LuaDebugGetTObjectSize(
  const TObject* const object
)
{
  if (object == nullptr) {
    return 0;
  }

  switch (object->tt) {
  case LUA_TSTRING: {
    const auto* const stringObject = static_cast<const TString*>(object->value.p);
    if (stringObject == nullptr) {
      return 0;
    }
    return AlignSizeToEight(stringObject->len + 0x15u);
  }
  case LUA_TTABLE: {
    const auto* const tableObject = static_cast<const Table*>(object->value.p);
    if (tableObject == nullptr) {
      return 0;
    }

    // An empty table shares the global dummy node and owns no hash part.
    const std::size_t hashBytes = tableObject->lsizenode != 0u ? (sizeof(Node) << tableObject->lsizenode) : 0u;
    const std::size_t arrayBytes = static_cast<std::size_t>(tableObject->sizearray) * sizeof(TObject);
    return AlignSizeToEight(hashBytes + arrayBytes + kLuaTableFixedBytes);
  }
  case LUA_CFUNCTION: {
    const auto* const closure = static_cast<const CClosure*>(object->value.p);
    if (closure == nullptr) {
      return 0;
    }
    // A C closure stores its upvalues inline as TObjects.
    return AlignSizeToEight(kLuaCClosureFixedBytes + sizeof(TObject) * closure->nupvalues);
  }
  case LUA_TFUNCTION: {
    const auto* const closure = static_cast<const LClosure*>(object->value.p);
    if (closure == nullptr) {
      return 0;
    }
    // A Lua closure stores pointers to shared UpVals instead.
    return AlignSizeToEight(kLuaLClosureFixedBytes + sizeof(UpVal*) * closure->nupvalues);
  }
  case LUA_TUSERDATA: {
    const auto* const userData = static_cast<const Udata*>(object->value.p);
    if (userData == nullptr) {
      return 0;
    }

    // This fork keeps the payload's RType in `len` rather than a byte
    // count, so the size comes from the descriptor.
    const auto* const payloadType = userData->type;
    if (payloadType == nullptr) {
      return 0;
    }

    return AlignSizeToEight(static_cast<std::size_t>(payloadType->size_) + kLuaUdataFixedBytes);
  }
  case LUA_TTHREAD: {
    const auto* const threadState = static_cast<const lua_State*>(object->value.p);
    if (threadState == nullptr) {
      return 0;
    }

    // The CallInfo array is measured as the span between its ends rather than
    // from size_ci, minus base_ci, plus end_ci.
    const std::size_t stackBytes = static_cast<std::size_t>(threadState->stacksize) * sizeof(TObject);
    const std::size_t callInfoBytes = static_cast<std::size_t>(
      reinterpret_cast<const char*>(threadState->end_ci) - reinterpret_cast<const char*>(threadState->base_ci)
    );
    return AlignSizeToEight(kLuaThreadFixedBytes + stackBytes + callInfoBytes);
  }
  case LUA_TPROTO: {
    const auto* const proto = static_cast<const Proto*>(object->value.p);
    if (proto == nullptr) {
      return 0;
    }

    const std::size_t scalarCount = static_cast<std::size_t>(
      proto->sizeupvalues + proto->sizecode + proto->sizelineinfo + proto->sizep + (proto->sizelocvars * 3) +
      (proto->sizek * 2) + 28
    );
    return AlignSizeToEight(scalarCount * sizeof(std::int32_t));
  }
  case LUA_TUPVALUE:
    return AlignSizeToEight(0x14u);
  default:
    return 0;
  }
}

/**
 * Replaces each stack argument with a number containing its aligned object
 * allocation size and returns the converted argument count.
 */
int LuaDebugAllocatedSize(
  lua_State* const state
)
{
  const int argumentCount = lua_gettop(state);
  for (int argumentIndex = 0; argumentIndex < argumentCount; ++argumentIndex) {
    TObject* const object = &state->base[argumentIndex];
    object->value.n = static_cast<float>(LuaDebugGetTObjectSize(object));
    object->tt = LUA_TNUMBER;
  }
  return argumentCount;
}

/**
 * `debug.profiledata()`: seven values for each function that was called: the function, the seconds from its calls to
 * its returns, in itself, in engine functions and in script functions that it called, the seconds that it waited in a
 * coroutine, and its calls. An empty table without a profile, as always in the shipped game, where nothing recorded
 * one.
 */
int LuaDebugProfileData(
  lua_State* const state
)
{
  lua_newtable(state);
  auto* const outputTable = static_cast<Table*>((state->top - 1)->value.p);

  // Changed in our engine implementation (lua_Profile, LuaProfile.h): the first call begins the profile. The shipped
  // library counted each call in the function all the time, for records that it never showed.
  global_State* const globalState = state->l_G;
  if (lua::profile::IsOn(globalState) != moho::lua_Profile) {
    if (moho::lua_Profile) {
      lua::profile::Start(globalState);
    } else {
      lua::profile::Stop(globalState);
    }
    return 1;
  }
  if (!moho::lua_Profile) {
    return 1;
  }

  lua::FinishSweepAfter(globalState); // Added in our engine implementation: lua_GcSweepAfter
  ++globalState->gcTraversalLockDepth;
  int outputIndex = 0;
  std::unordered_set<const Proto*> shown; // a script function by the first closure of it
  for (GCObject* object = globalState->rootgc; object != nullptr; object = object->gch.next) {
    const GCObject* known = object;
    if (object->gch.tt == LUA_TFUNCTION) {
      if (!shown.insert(object->cl.l.p).second) {
        continue;
      }
      known = valtogco(static_cast<Proto*>(object->cl.l.p));
    } else if (object->gch.tt != LUA_CFUNCTION) {
      continue;
    }
    const lua::profile::SFunction* const function = lua::profile::Find(globalState, known);
    if (function == nullptr) {
      continue;
    }
    LuaDebugAppendGcObject(state, outputTable, outputIndex, object);
    for (const double value :
         {function->clocked,
          function->here,
          function->inEngine,
          function->inScripts,
          function->yielded,
          function->calls}) {
      LuaDebugAppendNumber(state, outputTable, outputIndex, static_cast<float>(value));
    }
  }

  --globalState->gcTraversalLockDepth;
  return 1;
}

/**
 * Handles Lua chunk-call failures by dispatching to global `_ALERT` when it is callable, otherwise prints the pending
 * Lua error text to stderr and drops helper/error stack lanes.
 */
void LuaCallAlert(
  lua_State* const state,
  const int status
)
{
  if (status == 0) {
    return;
  }

  lua_pushstring(state, "_ALERT");
  lua_gettable(state, LUA_GLOBALSINDEX);

  const int alertType = lua_type(state, -1);
  if ((alertType | 1) == LUA_TFUNCTION) {
    lua_insert(state, -2);
    lua_call(state, 1, 0);
    return;
  }

  const char* const alertText = lua_tostring(state, -2);
  std::fprintf(stderr, "%s\n", alertText);
  lua_settop(state, -3);
}

/**
 * Loads one source buffer as a Lua chunk, executes it when load succeeds,
 * then routes any error status through `callalert`.
 */
int lua_dobuffer(
  lua_State* const state,
  const char* const buffer,
  const int size,
  const char* const name
)
{
  int status = ::luaL_loadbuffer(state, buffer, static_cast<size_t>(size), name);
  if (status == 0) {
    status = LuaCallProtected(state, 0, LUA_MULTRET);
  }

  LuaCallAlert(state, status);
  return status;
}

/**
 * Executes one null-terminated source string by forwarding to `lua_dobuffer`. `extern "C"` is load-bearing, not
 * decoration.
 */
extern "C" int lua_dostring(
  lua_State* const state,
  const char* const source
)
{
  return lua_dobuffer(state, source, static_cast<int>(std::strlen(source)), source);
}

/**
 * Returns the byte length of arg-1 string as one Lua number result.
 */
int str_len(
  lua_State* const state
)
{
  size_t textLength = 0u;
  (void)luaL_checklstring(state, 1, &textLength);
  lua_pushnumber(state, static_cast<float>(textLength));
  return 1;
}

/**
 * Lowercases each byte from the first Lua string argument and pushes the
 * transformed buffer result.
 */
int str_lower(
  lua_State* const state
)
{
  size_t textLength = 0u;
  const char* const text = luaL_checklstring(state, 1, &textLength);

  luaL_Buffer buffer{};
  luaL_buffinit(state, &buffer);
  char* const bufferEnd = reinterpret_cast<char*>(&buffer) + sizeof(buffer);
  for (size_t index = 0; index < textLength; ++index) {
    if (buffer.p >= bufferEnd) {
      luaL_prepbuffer(&buffer);
    }
    *buffer.p++ = static_cast<char>(std::tolower(static_cast<unsigned char>(text[index])));
  }

  luaL_pushresult(&buffer);
  return 1;
}

/**
 * Returns the substring slice selected by arg-2 and arg-3, honoring Lua's
 * 1-based negative-index conventions and empty-slice behavior.
 */
int str_sub(
  lua_State* const state
)
{
  size_t textLength = 0u;
  const char* const text = luaL_checklstring(state, 1, &textLength);

  int start = fa::TruncateToInt(luaL_checknumber(state, 2));
  if (start < 0) {
    start += static_cast<int>(textLength) + 1;
  }

  int end = fa::TruncateToInt(luaL_optnumber(state, 3, -1.0f));
  if (end < 0) {
    end += static_cast<int>(textLength) + 1;
  }

  if (start < 1) {
    start = 1;
  }
  if (end > static_cast<int>(textLength)) {
    end = static_cast<int>(textLength);
  }

  if (start > end) {
    lua_pushlstring(state, "", 0u);
  } else {
    lua_pushlstring(state, text + (start - 1), static_cast<size_t>(end - start + 1));
  }
  return 1;
}

/**
 * Uppercases each byte from the first Lua string argument and pushes the
 * transformed buffer result.
 */
int str_upper(
  lua_State* const state
)
{
  size_t textLength = 0u;
  const char* const text = luaL_checklstring(state, 1, &textLength);

  luaL_Buffer buffer{};
  luaL_buffinit(state, &buffer);
  char* const bufferEnd = reinterpret_cast<char*>(&buffer) + sizeof(buffer);
  for (size_t index = 0; index < textLength; ++index) {
    if (buffer.p >= bufferEnd) {
      luaL_prepbuffer(&buffer);
    }
    *buffer.p++ = static_cast<char>(std::toupper(static_cast<unsigned char>(text[index])));
  }

  luaL_pushresult(&buffer);
  return 1;
}
