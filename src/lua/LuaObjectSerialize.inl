// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included there: LuaState setup and object serialization.

/**
 * Initializes selected standard libraries and script helper globals, then
 * always registers `LOG` and `_ALERT` on the global table.
 */
void LuaState::Init(
  const StandardLibraries initStandardLibrary
)
{
  if (initStandardLibrary != LIB_NONE) {
    lua_State* const state = m_state;
    const int previousTop = lua_gettop(state);

    luaopen_base(state);
    // Ours, not the prebuilt lib's - same reason as LuaOpenIo below. The
    // vendored ltablib was compiled with stock tag numbering, where
    // LUA_TFUNCTION is 6; in this fork 6 is the C-function tag, so its
    // table.sort turned away every Lua comparator with "cfunction expected, got
    // function". FAF's patch of this call also registers table.getsize/empty/
    // unpack/clone - see LuaOpenTable.
    LuaOpenTable(state);
    if (initStandardLibrary == LIB_OSIO) {
      // Ours, not the prebuilt lib's. The vendored liolib walks a lua_State
      // this tree builds and asserts in its debug lua_newuserdata.
      LuaOpenIo(state);
    }
    luaopen_serialize(state);
    // Ours, not the prebuilt lib's - same reason as LuaOpenIo above.
    LuaOpenString(state);
    // Ours, not the prebuilt lib's - same reason as LuaOpenIo above.
    LuaOpenMath(state);
    luaopen_debug(state);
    if (initStandardLibrary == LIB_OSIO) {
      // Ours, not the prebuilt lib's - same reason as LuaOpenIo above.
      LuaOpenLoadLib(state);
    }

    ScriptFunctionsRegister(this);
    if (initStandardLibrary != LIB_OSIO) {
      // Added in our engine implementation: game states read files through the
      // mounted file system only (luaB_loadfile_mounted). The start-up state,
      // which runs the user's own init file with real paths, keeps the stock
      // ones.
      LuaObject globals = GetGlobals();
      globals.Register("loadfile", luaB_loadfile_mounted, 0);
      globals.Register("dofile", luaB_dofile_mounted, 0);
    }
    lua_settop(state, previousTop);
  }

  LuaObject globals = GetGlobals();
  globals.Register("LOG", LS_LOG, 0);

  LuaObject alertGlobals = GetGlobals();
  alertGlobals.Register("_ALERT", LS_LOG, 0);
}

/**
 * Creates one coroutine thread state under the provided root wrapper, captures
 * the pushed thread object into `m_threadObj`, then binds `stateUserData`.
 */
LuaState::LuaState(
  LuaState* const parentState
)
  : m_state(nullptr)
  , m_luaTask(nullptr)
  , m_ownState(0)
  , m_threadObj()
  , m_rootState(parentState ? parentState->m_rootState : nullptr)
  , m_headObject{nullptr, nullptr}
  , m_tailObject{nullptr, nullptr}
{
  Ensure(parentState != nullptr, "parentState");
  Ensure(m_rootState != nullptr, "parentState->m_rootState");
  Ensure(m_rootState->m_state != nullptr, "parentState->m_rootState->m_state");

  m_state = lua_newthread(m_rootState->m_state);
  Ensure(m_state != nullptr, "lua_newthread");

  const LuaStackObject threadStackObject(m_rootState, lua_gettop(m_rootState->m_state));
  m_threadObj = LuaObject(threadStackObject);
  lua_settop(m_rootState->m_state, -2);

  m_state->stateUserData = this;
}

/**
 * Zeroes every binding and default-constructs `m_threadObj`; the argument
 * only selects this overload.
 */
LuaState::LuaState(
  Unbound
)
  : m_state(nullptr)
  , m_luaTask(nullptr)
  , m_ownState(0)
  , m_threadObj()
  , m_rootState(nullptr)
  , m_headObject{nullptr, nullptr}
  , m_tailObject{nullptr, nullptr}
{}

/**
 * Clears root-owned live objects, detaches Lua state userdata, closes owned
 * C-state when required, then lets member destructors run.
 */
LuaState::~LuaState()
{
  if (m_rootState == this) {
    const auto* const tail = reinterpret_cast<const LuaObject*>(&m_tailObject);
    while (m_headObject.m_next != tail) {
      LuaObject* const live = m_headObject.m_next;
      Ensure(live != nullptr, "live");
      live->Reset();
    }
  }

  if (m_state != nullptr) {
    // `l_G->lstate` names the currently-executing thread, and it is the lane
    // every `LuaObject::GetActiveState()` resolves through.
    //
    // Clearing `stateUserData` below while `lstate` still names this thread
    // breaks exactly that, and it does so silently: `GetActiveState()` then
    // answers null for *every* object bound to this state root, not just
    // ones related to the thread being torn down, until the dead thread is
    // finally collected and `luaE_freethread` puts `lstate` back. Measured
    // window: a forked unit-script coroutine tearing down mid-beat left
    // `CScriptObject::FindScript` unable to find any script at all for the
    // next ~400 sim frames, so `RunScriptBool("CheckBuildRestriction")`
    // answered false, `IAiCommandDispatchImpl::DispatchTask` built no task
    // for `UNITCOMMAND_BuildMobile`, and `TaskTick` retired the command --
    // every structure queued on a commander during its warp-in vanished.
    global_State* const globalState = m_state->l_G;
    if (globalState != nullptr && globalState->lstate == m_state) {
      globalState->lstate = globalState->mainthread;
    }

    m_state->stateUserData = nullptr;
    if (m_ownState != 0) {
      lua_close(m_state);
    }
  }
}

/**
 * Binds this wrapper to an existing C `lua_State`, sets root thread/sentinel
 * ownership for main-thread lanes, and updates `stateUserData`.
 */
void LuaState::SetState(
  lua_State* const state
)
{
  if (m_state != nullptr || m_rootState != nullptr) {
    throw LuaAssertion("m_rootState==NULL && m_state==NULL");
  }

  if (state->stateUserData != nullptr) {
    throw LuaAssertion("NULL == L->stateUserData");
  }

  lua_State* const mainThread = state->l_G->mainthread;
  if (mainThread == state) {
    m_rootState = this;
    m_state = state;
    m_ownState = 1;
    m_headObject.m_prev = nullptr;
    m_headObject.m_next = reinterpret_cast<LuaObject*>(&m_tailObject);
    m_tailObject.m_prev = (&m_headObject.m_next);
    m_tailObject.m_next = nullptr;
    m_state->l_G->userGCFunction = &LuaPlusGCFunction;
    m_state->stateUserData = this;
    return;
  }

  m_rootState = mainThread->stateUserData;
  if (m_rootState == nullptr) {
    throw LuaAssertion("m_rootState");
  }

  m_state = state;
  m_threadObj.AssignThread(this);
  m_state->stateUserData = this;
}

/**
 * Resolves optional object-name indirection from global table
 * `"__serialize_name_for_object"` and returns a TString pointer when present.
 */
[[nodiscard]] const TObject* ResolveSerializedObjectNameEntry(lua_State* state, TString* key);

[[nodiscard]] TString* ResolveSerializedNameForLuaObject(
  lua_State* const state,
  const Value value
)
{
  TString* const serializeMapName = luaS_newlstr(state, "__serialize_name_for_object", 0x1Bu);
  const TObject* const serializeMapObject = luaH_getstr(static_cast<Table*>(state->_gt.value.p), serializeMapName);
  if (serializeMapObject->tt != LUA_TTABLE) {
    return nullptr;
  }

  const auto* const gcObject = static_cast<const GCObject*>(value.p);
  if (gcObject == nullptr) {
    return nullptr;
  }

  TObject lookupKey{};
  lookupKey.tt = static_cast<int>(gcObject->gch.tt);
  lookupKey.value = value;

  const TObject* const lookupResult = luaH_get(static_cast<Table*>(serializeMapObject->value.p), &lookupKey);
  if (lookupResult->tt == LUA_TNIL) {
    return nullptr;
  }

  if (lookupResult->tt != LUA_TSTRING) {
    throw scfa::SerializationError("__serialize_name_for_object tables can only contain string values");
  }

  return static_cast<TString*>(lookupResult->value.p);
}

/**
 * Serializes one tagged Lua value lane with optional named-object indirection
 * and type-specific payload dispatch.
 */
void TObject::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  // Added in our engine implementation (issue #577): a C closure that stands for another value is
  // written as that value.
  if (tt == LUA_CFUNCTION && gLuaSaveCClosureAs != nullptr) {
    TObject other{};
    if (gLuaSaveCClosureAs(static_cast<const CClosure*>(value.p), other)) {
      other.MemberSerialize(archive, 0, ownerRef);
      return;
    }
  }

  if (tt > LUA_TSTRING) {
    lua_State* const ownerState = ownerRef.TryUpcastLuaThreadState();
    if (
      TString* const serializedName = ResolveSerializedNameForLuaObject(ownerState, value); serializedName != nullptr
    ) {
      archive->WriteInt(-2);
      archive->WriteTString(serializedName, ownerRef);
      return;
    }
  }

  archive->WriteInt(tt);
  switch (tt) {
  case LUA_TBOOLEAN:
    archive->WriteInt(value.b);
    return;
  case LUA_TLIGHTUSERDATA:
    throw scfa::SerializationError("light userdata can't go in archives");
  case LUA_TNUMBER:
    archive->WriteValue(&value, 0);
    return;
  case LUA_TSTRING:
    archive->WriteTString(static_cast<TString*>(value.p), ownerRef);
    return;
  case LUA_TTABLE:
    archive->WriteTTable(static_cast<Table*>(value.p), ownerRef);
    return;
  case LUA_CFUNCTION:
    archive->WriteCFunction(static_cast<CClosure*>(value.p), ownerRef);
    return;
  case LUA_TFUNCTION:
    archive->WriteFunction(static_cast<LClosure*>(value.p), ownerRef);
    return;
  case LUA_TUSERDATA:
    archive->WriteUserdata(static_cast<Udata*>(value.p), ownerRef);
    return;
  case LUA_TTHREAD:
    archive->WriteTThread(static_cast<lua_State*>(value.p), ownerRef);
    return;
  default:
    return;
  }
}

/**
 * Deserializes one tagged Lua value lane with named-object lookup support and
 * type-specific payload dispatch.
 */
void TObject::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  int typeCode = LUA_TNIL;
  archive->ReadInt(&typeCode);
  switch (typeCode) {
  case -2: {
    lua_State* const ownerState = ownerRef.TryUpcastLuaThreadState();
    TString* serializedName = nullptr;
    (void)archive->ReadPointer(&serializedName, &ownerRef);

    const TObject* const resolvedObject = ResolveSerializedObjectNameEntry(ownerState, serializedName);
    if (resolvedObject->tt == LUA_TNIL) {
      throw scfa::SerializationError("No script object of that name");
    }

    *this = *resolvedObject;
    return;
  }

  case LUA_TNONE:
  case LUA_TNIL:
    tt = typeCode;
    value.p = nullptr;
    return;

  case LUA_TBOOLEAN: {
    int boolValue = 0;
    archive->ReadInt(&boolValue);
    tt = LUA_TBOOLEAN;
    value.b = boolValue;
    return;
  }

  case LUA_TLIGHTUSERDATA:
    throw scfa::SerializationError("light userdata can't go in archives");

  case LUA_TNUMBER: {
    float numberValue = 0.0f;
    archive->ReadFloat(&numberValue);
    tt = LUA_TNUMBER;
    value.n = platform::NanToPc(numberValue); // the archive gave it as the engine holds one
    return;
  }

  case LUA_TSTRING: {
    TString* stringValue = nullptr;
    (void)archive->ReadPointer(&stringValue, &ownerRef);
    tt = LUA_TSTRING;
    value.p = stringValue;
    return;
  }

  case LUA_TTABLE: {
    Table* tableValue = nullptr;
    (void)archive->ReadPointer(&tableValue, &ownerRef);
    tt = LUA_TTABLE;
    value.p = tableValue;
    return;
  }

  case LUA_CFUNCTION:
    throw scfa::SerializationError("C functions are stored by name, not by value");

  case LUA_TFUNCTION: {
    LClosure* functionValue = nullptr;
    (void)archive->ReadPointer(&functionValue, &ownerRef);
    tt = LUA_TFUNCTION;
    value.p = functionValue;
    return;
  }

  case LUA_TUSERDATA: {
    Udata* userdataValue = nullptr;
    (void)archive->ReadPointer(&userdataValue, &ownerRef);
    tt = LUA_TUSERDATA;
    value.p = userdataValue;
    return;
  }

  case LUA_TTHREAD: {
    lua_State* threadValue = nullptr;
    (void)archive->ReadPointer(&threadValue, &ownerRef);
    tt = LUA_TTHREAD;
    value.p = threadValue;
    return;
  }

  default:
    throw scfa::SerializationError("Lua value has unknown type code");
  }
}

/**
 * Serializes one closure's proto pointer, global-object lane, and upvalue
 * pointer array lanes.
 */
void LClosure::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  archive->WritePointer<Proto>(p, scfa::TrackedPointerState::Unowned, ownerRef);

  archive->Write(CachedType<TObject>(gLuaTObjectType), &g, ownerRef);

  for (std::uint8_t upvalueIndex = 0; upvalueIndex < nupvalues; ++upvalueIndex) {
    archive->WritePointer<UpVal>(upvals[upvalueIndex], scfa::TrackedPointerState::Unowned, ownerRef);
  }
}

/**
 * Serializes proto scalar metadata, constants/code/nested-proto lanes, and
 * debug name/source pointer lanes.
 */
void Proto::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  archive->WriteInt(sizeupvalues);
  archive->WriteInt(sizek);
  archive->WriteInt(sizecode);
  archive->WriteInt(sizelineinfo);
  archive->WriteInt(sizep);
  archive->WriteInt(sizelocvars);
  archive->WriteInt(lineDefined);
  archive->WriteUByte(nups);
  archive->WriteUByte(numparams);
  archive->WriteUByte(is_vararg);
  archive->WriteUByte(maxstacksize);

  for (int index = 0; index < sizek; ++index) {
    archive->Write(CachedType<TObject>(gLuaTObjectType), &k[index], ownerRef);
  }

  std::vector<Instruction> plain(static_cast<std::size_t>(sizecode));
  std::transform(code, code + sizecode, plain.begin(), lua::joined_ops::Plain); // lua_JoinedOps
  archive->WriteBytes(plain.data(), sizeof(Instruction) * plain.size());

  for (int index = 0; index < sizep; ++index) {
    archive->WritePointer<Proto>(p[index], scfa::TrackedPointerState::Unowned, ownerRef);
  }

  for (int index = 0; index < sizelineinfo; ++index) {
    archive->WriteInt(lineinfo[index]);
  }

  for (int index = 0; index < sizelocvars; ++index) {
    archive->WritePointer<TString>(locvars[index].varname, scfa::TrackedPointerState::Unowned, ownerRef);
    archive->WriteInt(locvars[index].startpc);
    archive->WriteInt(locvars[index].endpc);
  }

  for (int index = 0; index < nups; ++index) {
    archive->WritePointer<TString>(upvalues[index], scfa::TrackedPointerState::Unowned, ownerRef);
  }

  archive->WritePointer<TString>(source, scfa::TrackedPointerState::Unowned, ownerRef);
}

/**
 * Deserializes proto scalar metadata, constants/code/nested-proto lanes, and
 * debug name/source pointer lanes, then validates bytecode consistency.
 */
void Proto::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  lua_State* const ownerState = ownerRef.TryUpcastLuaThreadState();
  Ensure(ownerState != nullptr, "ownerState");

  archive->ReadInt(&sizeupvalues);
  archive->ReadInt(&sizek);
  archive->ReadInt(&sizecode);
  archive->ReadInt(&sizelineinfo);
  archive->ReadInt(&sizep);
  archive->ReadInt(&sizelocvars);
  archive->ReadInt(&lineDefined);
  archive->ReadUByte(&nups);
  archive->ReadUByte(&numparams);
  archive->ReadUByte(&is_vararg);
  archive->ReadUByte(&maxstacksize);
  for (const int size : {sizek, sizecode, sizelineinfo, sizep, sizelocvars}) {
    archive->CheckCount(size);
  }
  // The names are allocated for `nups` below; a function without debug names has a size of 0.
  if (sizeupvalues != 0 && sizeupvalues != nups) {
    throw scfa::SerializationError("State check did not pass: a function names the upvalues it has");
  }

  const scfa::RRef& owner = ownerRef;
  scfa::RType* const tObjectType = CachedType<TObject>(gLuaTObjectType);

  k = luaM_newvector<TObject>(ownerState, static_cast<lu_mem>(sizek));
  for (int index = 0; index < sizek; ++index) {
    archive->Read(tObjectType, &k[index], owner);
  }

  code = luaM_newvector<Instruction>(ownerState, static_cast<lu_mem>(sizecode));
  archive->ReadBytes(code, sizeof(Instruction) * static_cast<std::size_t>(sizecode));

  p = luaM_newvector<Proto*>(ownerState, static_cast<lu_mem>(sizep));
  for (int index = 0; index < sizep; ++index) {
    archive->ReadPointer(&p[index], &ownerRef);
  }

  lineinfo = luaM_newvector<int>(ownerState, static_cast<lu_mem>(sizelineinfo));
  for (int index = 0; index < sizelineinfo; ++index) {
    archive->ReadInt(&lineinfo[index]);
  }

  locvars = luaM_newvector<LocVar>(ownerState, static_cast<lu_mem>(sizelocvars));
  for (int index = 0; index < sizelocvars; ++index) {
    archive->ReadPointer(&locvars[index].varname, &ownerRef);
    archive->ReadInt(&locvars[index].startpc);
    archive->ReadInt(&locvars[index].endpc);
  }

  upvalues = luaM_newvector<TString*>(ownerState, static_cast<lu_mem>(nups));
  for (int index = 0; index < nups; ++index) {
    archive->ReadPointer(&upvalues[index], &ownerRef);
  }

  archive->ReadPointer(&source, &ownerRef);
  if (!luaG_checkcode(this)) {
    throw scfa::SerializationError("State check did not pass: luaG_checkcode(&value)");
  }
  lua::joined_ops::Join(this);
}

/**
 * Serializes table metatable pointer lane, dense array payload lanes, and
 * non-empty hash key/value lanes.
 */
void Table::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  archive->WritePointer<Table>(metatable, scfa::TrackedPointerState::Unowned, ownerRef);

  const int hashNodeCount = 1 << lsizenode;

  // Added in our engine implementation (replay keyframes): which slot a colliding key got depends on
  // what was inserted before it, and `next` walks the slots, so a table rebuilt by insertion can
  // iterate in another order; freed slots still count as taken until a rehash, so it also rehashes at
  // another time. A keyframe keeps the slots. A key hashed by address has no fixed slot in any other
  // process, so such a table is rebuilt by insertion, and lockstep cannot depend on its order anyway.
  if (moho::gSimExactArchive.load(std::memory_order_relaxed)) {
    bool hashedByAddress = false;
    for (int hashIndex = 0; hashIndex < hashNodeCount; ++hashIndex) {
      const Node& slot = node[hashIndex];
      const int keyType = slot.KeyTag();
      hashedByAddress = hashedByAddress ||
        (slot.i_val.tt != LUA_TNIL && keyType != LUA_TBOOLEAN && keyType != LUA_TNUMBER && keyType != LUA_TSTRING);
    }
    archive->WriteBool(hashedByAddress);

    // A slot with a nil value keeps its key, and that key may already be collected: nothing can
    // be read through it. A string still alive is kept, because assigning that key again reuses
    // the slot. The strings alive are the string table's, gathered once per save.
    thread_local std::uint32_t tLiveStringsSave = 0u;
    thread_local std::unordered_set<const void*> tLiveStrings;
    const std::uint32_t currentSave = moho::gSimExactSaveCount.load(std::memory_order_relaxed);
    if (tLiveStringsSave != currentSave) {
      tLiveStringsSave = currentSave;
      tLiveStrings.clear();
      const global_State* const globalState = ownerRef.TryUpcastLuaThreadState()->l_G;
      for (int bucket = 0; bucket < globalState->strt.size; ++bucket) {
        for (const GCObject* string = globalState->strt.hash[bucket]; string != nullptr; string = string->gch.next) {
          tLiveStrings.insert(string);
        }
      }
    }

    if (!hashedByAddress) {
      scfa::RType* const exactType = CachedType<TObject>(gLuaTObjectType);
      archive->WriteInt(static_cast<int>(firstfree - node));
      for (int arrayIndex = 0; arrayIndex < sizearray; ++arrayIndex) {
        archive->Write(exactType, &array[arrayIndex], ownerRef);
      }
      for (int hashIndex = 0; hashIndex < hashNodeCount; ++hashIndex) {
        const Node& slot = node[hashIndex];
        if (slot.KeyIs(LUA_TNIL)) {
          archive->WriteUByte(0u);
          continue;
        }

        const int keyType = slot.KeyTag();
        const bool keyReadable = slot.i_val.tt != LUA_TNIL || keyType == LUA_TBOOLEAN || keyType == LUA_TNUMBER ||
          (keyType == LUA_TSTRING && tLiveStrings.contains(slot.KeyValue().p));
        if (!keyReadable) {
          archive->WriteUByte(2u); // a dead key: takes its slot, holds nothing
        } else {
          archive->WriteUByte(1u);
          TObject key = slot.Key();
          archive->Write(exactType, &key, ownerRef);
          archive->Write(exactType, &slot.i_val, ownerRef);
        }
        archive->WriteInt(slot.Next() != nullptr ? static_cast<int>(slot.Next() - node) : -1);
      }
      return;
    }
  }

  int nonEmptyHashCount = 0;
  for (int hashIndex = 0; hashIndex < hashNodeCount; ++hashIndex) {
    if (node[hashIndex].i_val.tt != LUA_TNIL) {
      ++nonEmptyHashCount;
    }
  }
  archive->WriteInt(nonEmptyHashCount);

  scfa::RType* const tObjectType = CachedType<TObject>(gLuaTObjectType);
  for (int arrayIndex = 0; arrayIndex < sizearray; ++arrayIndex) {
    archive->Write(tObjectType, &array[arrayIndex], ownerRef);
  }

  for (int hashIndex = 0; hashIndex < hashNodeCount; ++hashIndex) {
    const Node& slot = node[hashIndex];
    if (slot.i_val.tt == LUA_TNIL) {
      continue;
    }

    const TObject slotKey = slot.Key();
    archive->Write(tObjectType, &slotKey, ownerRef);
    archive->Write(tObjectType, &slot.i_val, ownerRef);
  }
}

/**
 * Deserializes table metatable pointer lane, dense-array element lanes, and
 * hashed key/value lanes under owner GC traversal lock.
 */
void Table::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  lua_State* const ownerState = ownerRef.TryUpcastLuaThreadState();
  Ensure(ownerState != nullptr, "ownerState");
  Ensure(ownerState->l_G != nullptr, "ownerState->l_G");

  struct GlobalStateLockGuard
  {
    global_State* state;
    explicit GlobalStateLockGuard(
      global_State* const inState
    )
      : state(inState)
    {
      ++state->gcTraversalLockDepth;
    }
    ~GlobalStateLockGuard()
    {
      --state->gcTraversalLockDepth;
    }
  } lockGuard(ownerState->l_G);

  Table* loadedMetatable = metatable;
  (void)archive->ReadPointer(&loadedMetatable, &ownerRef);
  metatable = loadedMetatable;
  global_reads::Forget(ownerState->l_G); // Added in our engine implementation: lua_GlobalCache
  LuaTableWritten(
    this
  ); // Added in our engine implementation (lua_GcCleanLists): the exact restore below bypasses luaH_set
  LuaGcBarrierTable(ownerState, this); // Added in our engine implementation: and the incremental collector's barrier

  scfa::RType* const tObjectType = CachedType<TObject>(gLuaTObjectType);

  // Added in our engine implementation (replay keyframes): the slots as they were,
  // see MemberSerialize.
  if (moho::gSimExactArchive.load(std::memory_order_relaxed)) {
    bool hashedByAddress = false;
    archive->ReadBool(&hashedByAddress);
    if (!hashedByAddress) {
      // A new table says it has no tag methods; luaH_set clears that, and these writes bypass it.
      flags = 0;
      int firstFreeIndex = 0;
      archive->ReadInt(&firstFreeIndex);
      for (int arrayIndex = 0; arrayIndex < sizearray; ++arrayIndex) {
        archive->Read(tObjectType, &array[arrayIndex], ownerRef);
      }

      const int hashNodeCount = 1 << lsizenode;
      if (firstFreeIndex < 0 || firstFreeIndex >= hashNodeCount) {
        throw scfa::SerializationError("State check did not pass: 0 <= firstfree && firstfree < node count");
      }
      for (int hashIndex = 0; hashIndex < hashNodeCount; ++hashIndex) {
        lu_byte slotState = 0u;
        archive->ReadUByte(&slotState);
        if (slotState == 0u) {
          continue;
        }
        if (lsizenode == 0u) {
          // The one slot of a table without a hash part is shared by all of them.
          throw scfa::SerializationError("State check did not pass: a table without a hash part has no keys");
        }

        Node& slot = node[hashIndex];
        if (slotState == 1u) {
          TObject key{};
          archive->Read(tObjectType, &key, ownerRef);
          slot.SetKey(key);
          archive->Read(tObjectType, &slot.i_val, ownerRef);
        } else {
          slot.SetKeyTag(LUA_TNONE);
          slot.i_val.tt = LUA_TNIL;
        }

        int nextIndex = -1;
        archive->ReadInt(&nextIndex);
        if (nextIndex >= hashNodeCount) {
          throw scfa::SerializationError("State check did not pass: next < node count");
        }
        slot.SetNext(nextIndex >= 0 ? &node[nextIndex] : nullptr);
      }
      firstfree = &node[firstFreeIndex];
      return;
    }
  }

  int hashEntryCount = 0;
  archive->ReadInt(&hashEntryCount);

  for (int arrayIndex = 1; arrayIndex <= sizearray; ++arrayIndex) {
    TObject* const destinationSlot = luaH_setnum(ownerState, this, arrayIndex);
    archive->Read(tObjectType, destinationSlot, ownerRef);
  }

  for (int hashIndex = 0; hashIndex < hashEntryCount; ++hashIndex) {
    TObject key{};
    archive->Read(tObjectType, &key, ownerRef);
    TObject* const destinationSlot = luaH_set(ownerState, this, &key);
    archive->Read(tObjectType, destinationSlot, ownerRef);
  }
}

/**
 * Uses the owner Lua-thread lane as serialization context, writes userdata metatable pointer as unowned tracked
 * reference, then serializes userdata payload through the stored runtime `RType`.
 */
void Udata::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  lua_State* const ownerState = ownerRef.TryUpcastLuaThreadState();
  Ensure(ownerState != nullptr, "ownerState");
  Ensure(ownerState->l_G != nullptr, "ownerState->l_G");

  struct GlobalStateLockGuard
  {
    global_State* state;
    explicit GlobalStateLockGuard(
      global_State* const inState
    )
      : state(inState)
    {
      ++state->gcTraversalLockDepth;
    }
    ~GlobalStateLockGuard()
    {
      --state->gcTraversalLockDepth;
    }
  } lockGuard(ownerState->l_G);

  archive->WritePointer<Table>(metatable, scfa::TrackedPointerState::Unowned, ownerRef);

  scfa::RType* const payloadType = type;
  const void* const payload = Payload();
  archive->Write(payloadType, payload, ownerRef);
}

/**
 * Deserializes userdata metatable pointer lane and typed payload bytes using
 * one owning Lua thread traversal lock lane from `ownerRef`.
 */
void Udata::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  lua_State* const ownerState = ownerRef.TryUpcastLuaThreadState();
  Ensure(ownerState != nullptr, "ownerState");
  Ensure(ownerState->l_G != nullptr, "ownerState->l_G");

  struct GlobalStateLockGuard
  {
    global_State* state;
    explicit GlobalStateLockGuard(
      global_State* const inState
    )
      : state(inState)
    {
      ++state->gcTraversalLockDepth;
    }
    ~GlobalStateLockGuard()
    {
      --state->gcTraversalLockDepth;
    }
  } lockGuard(ownerState->l_G);

  (void)archive->ReadPointer(&metatable, &ownerRef);
  LuaGcBarrierObject(ownerState, valtogco(this), valtogco(metatable)); // Added in our engine implementation
  gc_update::NoteUserdataWritten(ownerState->l_G, valtogco(this));     // Added in our engine implementation
  scfa::RType* const payloadType = type;
  void* const payload = Payload();
  archive->Read(payloadType, payload, ownerRef);
}

/**
 * Deserializes prototype/global-object/upvalue pointer lanes for one Lua
 * closure object.
 */
void LClosure::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  archive->ReadPointer(&p, &ownerRef);
  if (p == nullptr || p->nups != nupvalues) {
    throw scfa::SerializationError("State check did not pass: a closure has the upvalues its function uses");
  }
  archive->Read(CachedType<TObject>(gLuaTObjectType), &g, ownerRef);

  UpVal** upvalueLane = upvals;
  for (std::uint8_t upvalueIndex = 0; upvalueIndex < nupvalues; ++upvalueIndex, ++upvalueLane) {
    archive->ReadPointer(upvalueLane, &ownerRef);
    if (*upvalueLane == nullptr) {
      throw scfa::SerializationError("State check did not pass: a closure's upvalue is there");
    }
  }
}

namespace
{
  /**
   * Unlinks one `UpVal` from the global state's `rootgc` chain and clears its
   * `next` link. A corrupt archive can name one that is not there.
   */
  void UnlinkUpvalueFromRootList(
    lua_State* const state,
    GCObject* const upvalue
  )
  {
    GCObject** link = &state->l_G->rootgc;
    while (*link != upvalue) {
      if (*link == nullptr) {
        throw scfa::SerializationError("State check did not pass: u");
      }
      link = &(*link)->gch.next;
    }
    if (lua::igc::IsOn(state->l_G)) {
      lua::igc::BeforeUnlink(state, link, upvalue); // Added in our engine implementation: an incremental sweep's place
    }
    *link = upvalue->gch.next;
    upvalue->gch.next = nullptr;
    sweep_shadow::RootListChanged(); // Added in our engine implementation: lua_GcSweepSkipLive's copy no longer matches
  }
} // namespace

/**
 * Restores one Lua thread stack/callframe/global/upvalue lane set from a
 * serialized archive payload.
 */
void lua_State::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  int stackSize = 0;
  int topIndex = 0;
  int baseIndex = 0;
  archive->ReadInt(&stackSize);
  archive->ReadInt(&baseIndex);
  archive->ReadInt(&topIndex);

  if (baseIndex < 0 || baseIndex > topIndex || topIndex > stackSize) {
    throw scfa::SerializationError("State check did not pass: 0 <= ibase && ibase <= itop && itop <= stacksize");
  }
  constexpr int kMaxStackSlots = 1 << 24;
  if (stackSize > kMaxStackSlots) {
    throw scfa::SerializationError("State check did not pass: stacksize is a stack's");
  }

  luaD_reallocstack(this, stackSize);

  scfa::RType* const tObjectType = CachedType<TObject>(gLuaTObjectType);
  for (int stackIndex = 0; stackIndex < topIndex; ++stackIndex) {
    archive->Read(tObjectType, &stack[stackIndex], ownerRef);
  }

  TObject* const stackBase = stack;
  base = &stackBase[baseIndex];
  top = &stackBase[topIndex];

  std::uint16_t callInfoCapacity = 0u;
  archive->ReadUShort(&callInfoCapacity);
  luaD_reallocCI(this, static_cast<int>(callInfoCapacity));

  std::uint16_t currentCallInfoIndex = 0u;
  archive->ReadUShort(&currentCallInfoIndex);
  if (currentCallInfoIndex >= callInfoCapacity) {
    throw scfa::SerializationError("State check did not pass: ici < size_ci");
  }

  ci = &base_ci[currentCallInfoIndex];

  for (std::uint16_t callInfoIndex = 0; callInfoIndex <= currentCallInfoIndex; ++callInfoIndex) {
    CallInfo* const callInfo = base_ci + callInfoIndex;

    int ciBaseByteOffset = 0;
    int ciTopByteOffset = 0;
    archive->ReadInt(&ciBaseByteOffset);
    archive->ReadInt(&ciTopByteOffset);

    if (ciBaseByteOffset < 0) {
      throw scfa::SerializationError("State check did not pass: 0 <= cibase");
    }
    if (ciBaseByteOffset > ciTopByteOffset) {
      throw scfa::SerializationError("State check did not pass: cibase <= citop");
    }
    if (ciTopByteOffset > static_cast<int>(sizeof(TObject) * static_cast<std::size_t>(stacksize))) {
      throw scfa::SerializationError("State check did not pass: citop <= (int)(value.stacksize*sizeof(TObject))");
    }

    if (
      ciBaseByteOffset % static_cast<int>(sizeof(TObject)) != 0 ||
      ciTopByteOffset % static_cast<int>(sizeof(TObject)) != 0
    ) {
      throw scfa::SerializationError("State check did not pass: cibase and citop are stack slots");
    }

    auto* const stackBytes = reinterpret_cast<std::uint8_t*>(stack);
    callInfo->base = reinterpret_cast<TObject*>(stackBytes + ciBaseByteOffset);
    callInfo->top = reinterpret_cast<TObject*>(stackBytes + ciTopByteOffset);

    archive->ReadInt(&callInfo->state);
    archive->ReadInt(&callInfo->tailcalls);

    if (callInfo->state < 3) {
      int savedProgramCounterIndex = 0;
      archive->ReadInt(&savedProgramCounterIndex);

      if (ciBaseByteOffset == 0) {
        throw scfa::SerializationError("State check did not pass: a call's function is below its base");
      }
      const TObject* const functionSlot = callInfo->base - 1;
      const auto* const closure = static_cast<const Closure*>(functionSlot->value.p);
      if (
        functionSlot->tt != LUA_TFUNCTION || closure == nullptr || closure->l.p == nullptr ||
        savedProgramCounterIndex < 0 || savedProgramCounterIndex > closure->l.p->sizecode
      ) {
        throw scfa::SerializationError("State check did not pass: a call goes on inside its function");
      }
      const Instruction* const codeBase = closure->l.p->code;
      callInfo->savedpc = codeBase + savedProgramCounterIndex;
    } else {
      callInfo->savedpc = nullptr;
    }
  }

  archive->Read(tObjectType, &_gt, ownerRef);

  int upvalueLastStackIndex = topIndex;
  GCObject** openUpvalueInsert = &openupval;

  int upvalueStackIndex = -1;
  archive->ReadInt(&upvalueStackIndex);
  while (upvalueStackIndex != -1) {
    if (upvalueStackIndex < 0 || upvalueStackIndex >= upvalueLastStackIndex) {
      throw scfa::SerializationError("State check did not pass: 0 <= stackindex && stackindex < upval_last_stackindex");
    }

    UpVal* upvalue = nullptr;
    archive->ReadPointer(&upvalue, &ownerRef);
    if (upvalue == nullptr) {
      throw scfa::SerializationError("State check did not pass: u");
    }
    if (upvalue->v != &upvalue->value) {
      throw scfa::SerializationError("State check did not pass: u->v == &u->value");
    }

    auto* const upvalueObject = valtogco(upvalue);
    UnlinkUpvalueFromRootList(this, upvalueObject);

    upvalue->v = &stack[upvalueStackIndex];
    upvalue->marked = lua::igc::NewObjectMark(l_G, 1u); // Added in our engine implementation: as luaF_findupval's
    *openUpvalueInsert = upvalueObject;
    openUpvalueInsert = &upvalueObject->gch.next;

    upvalueLastStackIndex = upvalueStackIndex;
    archive->ReadInt(&upvalueStackIndex);
  }
}

/**
 * Serializes raw lua_State stack/callframe/global/upvalue lanes for archive
 * persistence.
 */
void lua_State::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  TObject* const stackBase = stack;
  const int baseIndex = static_cast<int>(base - stackBase);
  const int topIndex = static_cast<int>(top - stackBase);

  archive->WriteInt(stacksize);
  archive->WriteInt(baseIndex);
  archive->WriteInt(topIndex);

  scfa::RType* const tObjectType = CachedType<TObject>(gLuaTObjectType);
  for (int index = 0; index < topIndex; ++index) {
    archive->Write(tObjectType, &stackBase[index], ownerRef);
  }

  archive->WriteUShort(size_ci);
  const std::uint16_t currentCallInfoIndex = static_cast<std::uint16_t>(ci - base_ci);
  archive->WriteUShort(currentCallInfoIndex);

  for (std::uint16_t callInfoIndex = 0; callInfoIndex <= currentCallInfoIndex; ++callInfoIndex) {
    CallInfo* const callInfo = base_ci + callInfoIndex;

    const int callInfoBaseByteOffset = static_cast<int>(
      reinterpret_cast<const std::uint8_t*>(callInfo->base) - reinterpret_cast<const std::uint8_t*>(stackBase)
    );
    const int callInfoTopByteOffset = static_cast<int>(
      reinterpret_cast<const std::uint8_t*>(callInfo->top) - reinterpret_cast<const std::uint8_t*>(stackBase)
    );

    archive->WriteInt(callInfoBaseByteOffset);
    archive->WriteInt(callInfoTopByteOffset);
    archive->WriteInt(callInfo->state);
    archive->WriteInt(callInfo->tailcalls);

    if (callInfo->state < 3) {
      const TObject* const functionSlot = callInfo->base - 1;
      const auto* const closure = static_cast<const Closure*>(functionSlot->value.p);
      const Instruction* const codeBase = closure->l.p->code;
      archive->WriteInt(static_cast<int>(callInfo->savedpc - codeBase));
    }
  }

  archive->Write(tObjectType, &_gt, ownerRef);

  for (GCObject* openUpval = openupval; openUpval != nullptr; openUpval = openUpval->gch.next) {
    UpVal* const upvalue = &openUpval->uv;
    archive->WriteInt(static_cast<int>(upvalue->v - stackBase));

    archive->WritePointer<UpVal>(upvalue, scfa::TrackedPointerState::Unowned, ownerRef);
  }

  archive->WriteInt(-1);
}
