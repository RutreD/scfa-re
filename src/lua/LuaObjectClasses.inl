// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included there: the LuaState, LuaStackObject and LuaObject methods.

LuaState* LuaState::GetActiveState()
{
  if (!m_state || !m_state->l_G || !m_state->l_G->lstate) {
    return nullptr;
  }
  return m_state->l_G->lstate->stateUserData;
}

lua_State* LuaState::GetActiveCState()
{
  if (!m_state || !m_state->l_G) {
    return nullptr;
  }
  return m_state->l_G->lstate;
}

lua_State* LuaState::GetCState() const
{
  return m_state;
}

LuaObject LuaState::GetGlobals()
{
  if (!m_state) {
    return {};
  }

  return LuaObject(this, LUA_GLOBALSINDEX);
}

const TObject* LuaState::RawGlobalIndexSlot(
  const char* const name,
  const int32_t index
) const
{
  if (m_state == nullptr || name == nullptr || m_state->_gt.tt != LUA_TTABLE) {
    return nullptr;
  }
  const TString* const key = FindInternedString(m_state, name);
  if (key == nullptr) {
    return nullptr;
  }
  const TObject* const table = luaH_getstr(static_cast<Table*>(m_state->_gt.value.p), const_cast<TString*>(key));
  if (table->tt != LUA_TTABLE) {
    return nullptr;
  }
  const TObject* const slot = luaH_getnum(static_cast<Table*>(table->value.p), index);
  return slot->tt == LUA_TNIL ? nullptr : slot;
}

LuaObject LuaState::GetTableSizes()
{
  getsizes(m_state);
  LuaObject sizes(this, -1);
  lua_settop(m_state, -2);
  return sizes;
}

/**
 * Returns the C++ wrapper pointer stored in `lua_State::stateUserData`.
 */
LuaState* LuaState::CastState(
  lua_State* const state
)
{
  return state->stateUserData;
}

LuaObject LuaState::GetGlobal(
  const char* name
)
{
  LuaObject globals = GetGlobals();
  return globals[name ? name : ""];
}

LuaState* LuaState::GetRootState()
{
  return m_rootState;
}

const LuaState* LuaState::GetRootState() const
{
  return m_rootState;
}

const LuaObject* LuaState::GetThreadObject() const
{
  return &m_threadObj;
}

/**
 * Pushes nil to this state's Lua stack and returns a stack-object view for
 * the pushed value.
 */
LuaStackObject LuaState::PushNil()
{
  lua_pushnil(m_state);
  return LuaStackObject(this, lua_gettop(m_state));
}

/**
 * Pushes one numeric value to this state's Lua stack and returns a stack view
 * for the pushed value.
 */
LuaStackObject LuaState::PushNumber(
  const float n
)
{
  lua_pushnumber(m_state, n);
  return LuaStackObject(this, lua_gettop(m_state));
}

LuaStackObject LuaState::Stack(
  const int32_t index
)
{
  return LuaStackObject(this, index);
}

/**
 * Validates stack slot `index` as string/coercible and returns Lua's internal
 * string pointer + optional byte length.
 */
const char* LuaState::CheckString(
  const int32_t index,
  size_t* const lengthOut
)
{
  return luaL_checklstring(m_state, index, lengthOut);
}

/**
 * Validates numeric argument `index` and returns its number lane.
 */
lua_Number LuaState::CheckNumber(
  const int index
)
{
  return luaL_checknumber(m_state, index);
}

/**
 * Returns optional numeric argument `index` or `defaultValue`.
 */
lua_Number LuaState::OptNumber(
  const int index,
  const lua_Number defaultValue
)
{
  return luaL_optnumber(m_state, index, defaultValue);
}

int32_t LuaState::GetTop() const
{
  return m_state ? lua_gettop(m_state) : 0;
}

bool LuaState::IsRootState() const
{
  return m_rootState == this;
}

/**
 * Formats one varargs error string on the Lua stack and raises `lua_error`.
 */
void LuaState::Error(
  LuaState* const state,
  const char* const format,
  ...
)
{
  va_list args;
  va_start(args, format);
  lua_pushvfstring(state->m_state, format, args);
  va_end(args);
  lua_error(state->m_state);
}

LuaStackObject::LuaStackObject(
  LuaState* state,
  const int32_t stackIndex
)
  : m_state(state)
  , m_stackIndex(stackIndex)
{}

/**
 * Pushes one C-string onto the Lua state stack and returns a stack-object
 * view for the pushed slot.
 */
LuaStackObject LuaPlus::PushStringAndCaptureStackObject(
  LuaState* const state,
  const char* const value
)
{
  lua_pushstring(state->m_state, value);
  return LuaStackObject(state, lua_gettop(state->m_state));
}

bool LuaStackObject::IsNil() const
{
  return !m_state || !m_state->GetCState() || lua_type(m_state->GetCState(), m_stackIndex) == LUA_TNIL;
}

/**
 * Copies the stack slot into a LuaObject and raises its type error
 * (LuaObject::TypeError), e.g. "integer expected but got nil".
 */
void LuaStackObject::TypeError(
  const char* const expectedType
) const
{
  const LuaObject value(*this);
  value.TypeError(expectedType);
}

void LuaStackObject::TypeError(
  const char* const expectedType,
  const int32_t
) const
{
  TypeError(expectedType);
}

void LuaStackObject::TypeError(
  LuaStackObject* const self,
  const char* const expectedType
)
{
  if (self != nullptr) {
    self->TypeError(expectedType);
  }
}

/**
 * Returns the string view for the current stack slot, coercing via Lua and
 * raising a type error when conversion fails.
 */
const char* LuaStackObject::GetString() const
{
  const char* const str = lua_tostring(m_state->GetCState(), m_stackIndex);
  if (!str) {
    TypeError("string");
  }
  return str;
}

/**
 * Reads one integer lane from the current Lua stack slot and raises a type
 * error when the slot is not numeric.
 */
int32_t LuaStackObject::GetInteger() const
{
  lua_State* const cState = m_state->GetCState();
  if (lua_type(cState, m_stackIndex) != LUA_TNUMBER) {
    TypeError("integer");
  }
  // Tail call to `__ftol2_sse`, so NaN reads as 0x80000000 -- `WaitTicks(NaN)`
  // is then a negative tick count and ends the thread.
  return fa::TruncateToInt(lua_tonumber(cState, m_stackIndex));
}

/**
 * Validates that the current stack lane is numeric and returns one Lua number
 * payload; raises `TypeError(\"number\")` for non-numeric values.
 */
double LuaStackObject::ToNumber() const
{
  lua_State* const cState = m_state->GetCState();
  if (lua_type(cState, m_stackIndex) != LUA_TNUMBER) {
    TypeError("number");
  }
  return lua_tonumber(cState, m_stackIndex);
}

/**
 * Reads the current stack slot as a Lua boolean, allowing nil as false and
 * raising a type error for other non-boolean values.
 */
bool LuaStackObject::GetBoolean() const
{
  const int type = lua_type(m_state->GetCState(), m_stackIndex);
  if (type != LUA_TBOOLEAN && type != LUA_TNIL) {
    TypeError("boolean");
  }
  return lua_toboolean(m_state->GetCState(), m_stackIndex) != 0;
}

/**
 * Pushes `name`, performs one raw lookup against this stack slot, and returns
 * a stack-object view of the lookup result.
 */
LuaStackObject LuaStackObject::GetByName(
  const char* const name
) const
{
  lua_State* const cState = m_state->GetCState();
  lua_pushstring(cState, name);
  lua_rawget(cState, m_stackIndex);
  return LuaStackObject(m_state, lua_gettop(cState));
}

/**
 * Returns the active Lua wrapper state (`stateUserData`) from this object's
 * bound root C-state lane.
 */
LuaState* LuaObject::GetActiveState() const
{
  // An unbound LuaObject answers null rather than faulting. Every caller in
  // this tree already treats null as "no script state": CScriptObject::
  // FindScript reads this straight into `state` and returns early on null,
  // which only means anything if null is reachable. Unit::Unit reaches it that
  // way -- SetAutoMode -> CallbackStr -> FindScript runs at Unit.cpp:13518,
  // before the unit's own Lua object exists -- and without this the read of
  // `m_state->m_state` faulted on address 0.
  if (m_state == nullptr || m_state->m_state == nullptr) {
    return nullptr;
  }
  return m_state->m_state->l_G->lstate->stateUserData;
}

/**
 * Returns the active C-state pointer through this object's bound root
 * wrapper lane.
 */
lua_State* LuaObject::GetActiveCState() const
{
  return m_state->m_state->l_G->lstate;
}

/**
 * Resolves one serialized-name lookup lane from globals key `"__serialize_object_for_name"` and returns the matching
 * table entry for `key`, or Lua's canonical nil object lane when the globals slot is not a table.
 */
[[maybe_unused, nodiscard]] const TObject* ResolveSerializedObjectNameEntry(
  lua_State* const state,
  TString* const key
)
{
  TString* const serializeMapName = luaS_newlstr(state, "__serialize_object_for_name", 0x1Bu);
  const TObject* const serializeMapObject = luaH_getstr(static_cast<Table*>(state->_gt.value.p), serializeMapName);
  if (serializeMapObject->tt == LUA_TTABLE) {
    return luaH_getstr(static_cast<Table*>(serializeMapObject->value.p), key);
  }

  return &luaO_nilobject;
}

/**
 * Serializes LuaObject state ownership lane and TObject payload.
 */
void LuaObject::MemberSerialize(
  scfa::WriteArchive* const archive
)
{
  Ensure(archive != nullptr, "archive");

  archive->WritePointer<LuaPlus::LuaState>(m_state, scfa::TrackedPointerState::Unowned, scfa::RRef{});

  if (m_state != nullptr) {
    scfa::RRef ownerRef{};
    ownerRef = scfa::MakeRRef<lua_State>(m_state->m_state);
    archive->Write(CachedType<TObject>(gLuaTObjectType), &m_object, ownerRef);
  }
}

/**
 * Deserializes LuaObject state ownership lane and TObject payload.
 */
void LuaObject::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  Ensure(archive != nullptr, "archive");

  LuaState* state = nullptr;
  (void)archive->ReadPointer(&state, &ownerRef);
  if (state != nullptr) {
    AssignNil(state);

    scfa::RRef stateOwner{};
    stateOwner = scfa::MakeRRef<lua_State>(m_state->m_state);
    archive->Read(CachedType<TObject>(gLuaTObjectType), &m_object, stateOwner);
    return;
  }

  *this = LuaObject{};
}

/**
 * Binds this object to the root used-object intrusive list from `state` and
 * copies the caller-provided raw payload into `m_object`.
 */
void LuaObject::AddToUsedObjectList(
  LuaState* state,
  TObject* object
)
{
  MOHO_ASSERT_NOT_SIM_WORKER("LuaObject used-object list");
  Ensure(state != nullptr, "state");
  Ensure(state->m_rootState != nullptr, "state->m_rootState");
  Ensure(object != nullptr, "obj");

  LuaState* const root = state->m_rootState;
  m_state = root;
  lua::object_links::LinkInFront(*this, &root->m_headObject.m_next);
  m_object = *object;
}

/**
 * Rebinds this object to the target root list only when the owner root
 * changes, then copies one caller-provided raw `TObject` payload.
 */
void LuaObject::AssignTObject(
  LuaState* state,
  TObject* object
)
{
  Ensure(state != nullptr, "state");
  Ensure(object != nullptr, "obj");

  if (state->m_rootState != m_state) {
    if (m_state != nullptr) {
      lua::object_links::Unlink(*this);
      *reinterpret_cast<std::uint32_t*>(&m_object.tt) = 0u;
    }
    AddToUsedList(state);
  }

  lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
  m_object = *object;
}

/**
 * Binds this object to the root used-object intrusive list from `state`,
 * preserving the current payload lane.
 */
void LuaObject::AddToUsedList(
  LuaState* state
)
{
  MOHO_ASSERT_NOT_SIM_WORKER("LuaObject used-object list");
  Ensure(state != nullptr, "state");
  Ensure(state->m_rootState != nullptr, "state->m_rootState");

  LuaState* const root = state->m_rootState;
  m_state = root;
  lua::object_links::LinkInFront(*this, &root->m_headObject.m_next);
}

/**
 * Rebinds this object to one thread `lua_State` payload and enforces root
 * ownership transition semantics for the intrusive used-object list.
 */
void LuaObject::AssignThread(
  LuaState* const state
)
{
  if (state->m_rootState == state) {
    LuaState* const activeState = state->GetActiveState();
    luaG_runerror(activeState->m_state, "attempt to use main lua state as a thread");
  }

  if (state->m_rootState != m_state) {
    if (m_state != nullptr) {
      lua::object_links::Unlink(*this);
      m_object.tt = LUA_TNIL;
    }
    AddToUsedList(state);
  }

  lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
  m_object.value.p = state->m_state;
  m_object.tt = state->m_state->tt;
}

/**
 * Unlinks this object from the owning state intrusive list (when bound),
 * resets the tagged value to nil, and clears state ownership.
 */
void LuaObject::Reset()
{
  if (!m_state) {
    return;
  }

  MOHO_ASSERT_NOT_SIM_WORKER("LuaObject used-object list");
  if (m_prev && m_next) {
    lua::object_links::Unlink(*this);
  }
  m_object.tt = LUA_TNIL;
  m_state = nullptr;
  m_next = nullptr;
  m_prev = nullptr;
}

/**
 * Applies Lua truthiness rules for this bound object:
 * nil is false, booleans return stored value, everything else is true.
 */
LuaObject::operator bool() const noexcept
{
  if (!m_state) {
    return false;
  }

  if (m_object.tt == LUA_TNIL) {
    return false;
  }

  if (m_object.tt == LUA_TBOOLEAN) {
    return m_object.value.b != 0;
  }

  return true;
}

/**
 * Performs Lua semantic equality on this value and `other` after matching
 * type tags.
 */
bool LuaObject::operator==(
  const LuaObject& other
) const
{
  if (m_object.tt != other.m_object.tt) {
    return false;
  }

  return luaV_equalval(m_state->m_state, &m_object, &other.m_object) != 0;
}

/**
 * Performs Lua semantic less-than comparison between this value and `other`.
 */
bool LuaObject::operator<(
  const LuaObject& other
) const
{
  return luaV_lessthan(m_state->m_state, &m_object, &other.m_object) != 0;
}

/**
 * Returns true only for state-bound objects tagged as nil.
 */
bool LuaObject::IsNil() const noexcept
{
  return m_state != nullptr && m_object.tt == LUA_TNIL;
}

/**
 * Asserts state binding and returns whether this value is a boolean tag.
 */
bool LuaObject::IsBoolean() const
{
  Ensure(m_state != nullptr, "m_state");
  return m_object.tt == LUA_TBOOLEAN;
}

/**
 * Returns whether this value carries a numeric Lua tag.
 */
bool LuaObject::IsNumber() const noexcept
{
  return m_object.tt == LUA_TNUMBER;
}

/**
 * Returns whether this value carries a string Lua tag.
 */
bool LuaObject::IsString() const noexcept
{
  return m_object.tt == LUA_TSTRING;
}

/**
 * Asserts state binding and returns whether this value carries a light-
 * userdata tag.
 */
bool LuaObject::IsLightUserData() const
{
  Ensure(m_state != nullptr, "m_state");
  return m_object.tt == LUA_TLIGHTUSERDATA;
}

/**
 * Returns true for both full userdata and light userdata tags.
 */
bool LuaObject::IsUserData() const noexcept
{
  return m_object.tt == LUA_TUSERDATA || m_object.tt == LUA_TLIGHTUSERDATA;
}

/**
 * Builds the reflection reference a full userdata stands for. Only the full-userdata tag is accepted here - the
 * light-userdata one that `IsUserData` also answers to has no header to read a type out of.
 */
scfa::RRef LuaObject::GetUserData() const
{
  Ensure(m_state != nullptr, "m_state");

  if (m_object.tt != LUA_TUSERDATA) {
    luaG_typeerror(m_state->m_state->l_G->lstate, &m_object, "get as UserData");
  }

  auto* const userdata = static_cast<Udata*>(m_object.value.p);

  scfa::RRef out{};
  out.mObj = userdata->Payload();
  out.mType = userdata->type;
  return out;
}

/**
 * Validates state ownership, then treats both Lua closure and C-function
 * tags as callable by checking `(tt | 1) == LUA_TFUNCTION`.
 */
bool LuaObject::IsFunction() const
{
  if (m_state == nullptr) {
    throw LuaAssertion("m_state");
  }

  return (m_object.tt | 1) == LUA_TFUNCTION;
}

/**
 * Returns true when this value is already numeric or can be converted to one
 * via `luaV_tonumber`.
 */
bool LuaObject::IsConvertibleToInteger() const
{
  Ensure(m_state != nullptr, "m_state");

  TObject numericValue{};
  if (m_object.tt == LUA_TNUMBER) {
    return true;
  }

  return luaV_tonumber(&m_object, &numericValue) != 0;
}

/**
 * Returns true when this value is already numeric or can be converted to one
 * via `luaV_tonumber`.
 */
bool LuaObject::IsConvertibleToNumber() const
{
  Ensure(m_state != nullptr, "m_state");

  TObject numericValue{};
  if (m_object.tt == LUA_TNUMBER) {
    return true;
  }

  return luaV_tonumber(&m_object, &numericValue) != 0;
}

/**
 * Returns true when this value is already string or numeric.
 */
bool LuaObject::IsConvertibleToString() const
{
  Ensure(m_state != nullptr, "m_state");
  return m_object.tt == LUA_TSTRING || m_object.tt == LUA_TNUMBER;
}

/**
 * Raises one Lua type error for the current tagged value on the active thread:
 * `luaG_typeerror(m_state->m_state->l_G->lstate, &m_object, operation)`.
 */
void LuaObject::TypeError(
  const char* const operation
) const
{
  luaG_typeerror(GetActiveCState(), &m_object, operation != nullptr ? operation : "value");
}

/**
 * Returns this object's raw Lua type tag.
 */
int LuaObject::Type() const
{
  Ensure(m_state != nullptr, "m_state");
  return m_object.tt;
}

/**
 * Returns `"no value"` for `LUA_TNONE`; otherwise returns Lua's typename for
 * this object's current type tag.
 */
const char* LuaObject::TypeName() const
{
  Ensure(m_state != nullptr, "m_state");

  const int type = m_object.tt;
  if (type == LUA_TNONE) {
    return "no value";
  }
  return luaT_typenames[type];
}

/**
 * Interns `key` and writes `object` into this table through `luaV_settable`. It stays off the Lua stack, so no
 * collection can start here: a string value made by `SetString` is on no stack yet, and a collection would free it.
 */
void LuaObject::SetTableHelper(
  const char* key,
  TObject* object
)
{
  Ensure(m_state != nullptr, "m_state");
  Ensure(key != nullptr, "key");
  Ensure(object != nullptr, "obj");

  lua_State* lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  TString* const interned = luaS_newlstr(lstate, key, std::strlen(key));
  TObject keyObject{};
  keyObject.tt = interned->tt;
  keyObject.value.p = interned;
  luaV_settable(lstate, &m_object, &keyObject, object);
}

/**
 * Builds one numeric-key TValue and writes `valueSlot` into this object's
 * table lane using `luaV_settable`.
 */
void LuaObject::SetTableHelperRaw(
  const int32_t index,
  const StkId valueSlot
)
{
  Ensure(m_state != nullptr, "m_state");
  Ensure(valueSlot != nullptr, "valueSlot");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  TObject key{};
  key.tt = LUA_TNUMBER;
  key.value.n = static_cast<float>(index);
  luaV_settable(lstate, &m_object, &key, valueSlot);
}

/**
 * Writes one table entry by Lua-object key through `luaV_settable` using one
 * caller-provided value slot.
 */
void LuaObject::SetTableHelperRaw(
  const LuaObject& key,
  const StkId valueSlot
)
{
  lua_State* const lstate = GetActiveCState();
  luaV_settable(lstate, &m_object, const_cast<TObject*>(&key.m_object), valueSlot);
}

void LuaObject::SetTableHelper(
  const int32_t index,
  TObject* object
)
{
  SetTableHelperRaw(index, object);
}

/**
 * Writes Lua array-length metadata (`n`) for this table object.
 */
void LuaObject::SetN(
  const int32_t n
)
{
  Ensure(m_state != nullptr, "m_state");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  const int oldTop = lua_gettop(lstate);
  PushStack(lstate);
  luaL_setn(lstate, -1, n);
  lua_settop(lstate, oldTop);
}

/**
 * Validates that both objects share the same Lua global-state root, pushes this object's raw `TObject` payload onto
 * `state->top`, extends stack space when needed, then advances the stack top by one slot.
 */
StkId LuaObject::PushStack(
  lua_State* state
) const
{
  if (state == nullptr || m_state == nullptr || m_state->m_state == nullptr) {
    throw LuaAssertion("m_state->m_state->l_G == state->l_G");
  }
  if (state->l_G != m_state->m_state->l_G) {
    throw LuaAssertion("m_state->m_state->l_G == state->l_G");
  }

  return PushRawLuaObjectToStack(&m_object, state);
}

/**
 * That one guards on the two objects sharing a `global_State` and nothing more, so this forwarder must not add a
 * stricter test: demanding the same *root* LuaState rejects pushes between the sim and UI roots.
 */
StkId LuaObject::PushStack(
  LuaState* state
) const
{
  Ensure(state != nullptr, "state");
  return PushStack(state->GetCState());
}

void LuaObject::AssignNewTable(
  LuaState* state,
  const int32_t nArray,
  const uint32_t lnHash
)
{
  RebindToState(*this, state);

  lua_State* lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  // Binary path creates a table directly via luaH_new using requested array/hash sizing.
  const int hashBits = luaO_log2(lnHash);
  Table* const table = luaH_new(lstate, nArray, hashBits + 1);
  Ensure(table != nullptr, "luaH_new returned null");
  lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
  m_object.tt = table->tt;
  m_object.value.p = table;
}

/**
 * Rebinds this object to `state` root ownership lane when needed, then stores
 * one integer payload converted to Lua number format.
 */
void LuaObject::AssignInteger(
  LuaState* state,
  const int32_t value
)
{
  if (state->m_rootState != m_state) {
    if (m_state != nullptr) {
      lua::object_links::Unlink(*this);
      m_object.tt = LUA_TNIL;
    }
    AddToUsedList(state);
  }

  lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
  m_object.value.n = static_cast<float>(value);
  m_object.tt = LUA_TNUMBER;
}

/**
 * Rebinds this object to `state` root ownership (when needed) and stores one
 * numeric payload lane.
 */
void LuaObject::AssignNumber(
  LuaState* state,
  const double number
)
{
  RebindToState(*this, state);
  lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
  m_object.value.n = platform::NanToPc(static_cast<float>(number));
  m_object.tt = LUA_TNUMBER;
}

/**
 * Rebinds this object to `state` and sets its payload to nil. The unlink from
 * the previous state's used-object chain lives in RebindToState.
 */
void LuaObject::AssignNil(
  LuaState* state
)
{
  RebindToState(*this, state);
  lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
  m_object.tt = LUA_TNIL;
  m_object.value.p = nullptr;
}

/**
 * Rebinds this object to one state-root lane when needed, then stores one
 * boolean payload lane (`LUA_TBOOLEAN`).
 */
void LuaObject::AssignBoolean(
  LuaState* state,
  const bool value
)
{
  if (state->m_rootState != m_state) {
    if (m_state != nullptr) {
      lua::object_links::Unlink(*this);
      *reinterpret_cast<std::uint32_t*>(&m_object.tt) = 0u;
    }
    AddToUsedList(state);
  }

  lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
  m_object.value.b = value ? 1u : 0u;
  *reinterpret_cast<std::uint32_t*>(&m_object.tt) = LUA_TBOOLEAN;
}

/**
 * Rebinds this object to one state-root lane when needed, then stores one
 * interned string payload or marks this object as `LUA_TNIL` for null input.
 */
void LuaObject::AssignString(
  LuaState* state,
  const char* value
)
{
  RebindToState(*this, state);
  if (value == nullptr) {
    lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
    m_object.tt = LUA_TNIL;
    return;
  }

  Ensure(state != nullptr, "state");
  lua_State* const lstate = state->m_state;
  Ensure(lstate != nullptr, "state->m_state");

  TString* const interned = luaS_newlstr(lstate, value, std::strlen(value));
  lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
  m_object.tt = interned->tt;
  m_object.value.p = interned;
}

void LuaObject::AssignLightUserData(
  LuaState* state,
  void* value
)
{
  RebindToState(*this, state);
  lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
  m_object.tt = LUA_TLIGHTUSERDATA;
  SetLightPointer(m_object.value, value);
}

/**
 * Rebinds this object to `state` root ownership, allocates one default-
 * constructed userdata payload for `type`, and stores it as object payload.
 */
scfa::RRef LuaObject::AssignNewUserData(
  LuaState* state,
  const scfa::RType* type
)
{
  RebindToState(*this, state);
  Ensure(state != nullptr, "state");
  Ensure(type != nullptr, "type");

  lua_State* const lstate = state->m_state;
  Ensure(lstate != nullptr, "state->m_state");

  Udata* const userdata = luaS_newudata(lstate, const_cast<scfa::RType*>(type));
  lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
  m_object.tt = static_cast<int>(userdata->tt);
  m_object.value.p = userdata;
  return BuildRefFromUserdata(userdata);
}

/**
 * Rebinds this object to `state` root ownership, then materializes one
 * reflected userdata lane from `value` and stores it as object payload.
 */
scfa::RRef LuaObject::AssignNewUserData(
  LuaState* state,
  const scfa::RRef& value
)
{
  RebindToState(*this, state);
  Ensure(state != nullptr, "state");
  lua_State* const lstate = state->m_state;
  Ensure(lstate != nullptr, "state->m_state");

  Udata* const userdata = CreateRefUserdata(lstate, const_cast<scfa::RRef*>(&value));
  lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
  m_object.tt = static_cast<int>(userdata->tt);
  m_object.value.p = userdata;
  return BuildRefFromUserdata(userdata);
}

/**
 * Writes one table entry by integer index using a string-or-nil payload.
 */
void LuaObject::SetString(
  const int32_t index,
  const char* value
)
{
  Ensure(m_state != nullptr, "m_state");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  TObject valueObject{};
  if (value != nullptr) {
    TString* const interned = luaS_newlstr(lstate, value, std::strlen(value));
    valueObject.tt = interned->tt;
    valueObject.value.p = interned;
  } else {
    valueObject.tt = LUA_TNIL;
    valueObject.value.p = nullptr;
  }

  TObject keyObject{};
  keyObject.value.n = static_cast<float>(index);
  keyObject.tt = LUA_TNUMBER;
  luaV_settable(lstate, &m_object, &keyObject, &valueObject);
}

/**
 * Writes one table entry by string key using a string-or-nil payload.
 */
void LuaObject::SetString(
  const char* key,
  const char* value
)
{
  Ensure(m_state != nullptr, "m_state");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  TObject valueObject{};
  if (value != nullptr) {
    TString* const interned = luaS_newlstr(lstate, value, std::strlen(value));
    valueObject.tt = interned->tt;
    valueObject.value.p = interned;
  } else {
    valueObject.tt = LUA_TNIL;
    valueObject.value.p = nullptr;
  }

  SetTableHelper(key, &valueObject);
}

/**
 * Writes one table entry by LuaObject key using a string-or-nil payload after
 * enforcing shared-state ownership with `key`.
 */
void LuaObject::SetString(
  const LuaObject& key,
  const char* value
)
{
  Ensure(m_state == key.m_state, "key.m_state == m_state");

  lua_State* const lstate = GetActiveCState();

  TObject valueObject{};
  if (value != nullptr) {
    TString* const interned = luaS_newlstr(lstate, value, std::strlen(value));
    valueObject.tt = interned->tt;
    valueObject.value.p = interned;
  } else {
    valueObject.tt = LUA_TNIL;
  }

  SetTableHelperRaw(key, &valueObject);
}

/**
 * Writes one light-userdata payload into this table by string key.
 */
void LuaObject::SetLightUserData(
  const char* const key,
  void* const value
)
{
  Ensure(m_state != nullptr, "m_state");

  TObject object{};
  object.tt = LUA_TLIGHTUSERDATA;
  SetLightPointer(object.value, value);
  SetTableHelper(key, &object);
}

/**
 * Writes one light-userdata payload into this table by integer key.
 */
void LuaObject::SetLightUserData(
  const int32_t index,
  void* const value
)
{
  Ensure(m_state != nullptr, "m_state");

  lua_State* const lstate = GetActiveCState();

  TObject val{};
  SetLightPointer(val.value, value);
  val.tt = LUA_TLIGHTUSERDATA;

  TObject key{};
  key.value.n = static_cast<float>(index);
  key.tt = LUA_TNUMBER;

  luaV_settable(lstate, &m_object, &key, &val);
}

/**
 * Writes one light-userdata payload into this table by LuaObject key after
 * validating shared-state ownership with `key`.
 */
void LuaObject::SetLightUserData(
  const LuaObject& key,
  void* const value
)
{
  Ensure(m_state == key.m_state, "key.m_state == m_state");

  TObject val{};
  SetLightPointer(val.value, value);
  val.tt = LUA_TLIGHTUSERDATA;

  SetTableHelperRaw(key, &val);
}

/**
 * Writes a nil payload to one table entry addressed by string key.
 */
void LuaObject::SetNil(
  const char* const key
)
{
  Ensure(m_state != nullptr, "m_state");

  TObject nilObject{};
  nilObject.tt = LUA_TNIL;
  nilObject.value.p = nullptr;
  SetTableHelper(key, &nilObject);
}

/**
 * Writes a nil payload to one table entry addressed by integer key.
 */
void LuaObject::SetNil(
  const int32_t index
)
{
  Ensure(m_state != nullptr, "m_state");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  TObject keyObject{};
  keyObject.tt = LUA_TNUMBER;
  keyObject.value.n = static_cast<float>(index);

  TObject nilObject{};
  nilObject.tt = LUA_TNIL;
  nilObject.value.p = nullptr;

  luaV_settable(lstate, &m_object, &keyObject, &nilObject);
}

/**
 * Writes one nil payload to this table by LuaObject key after validating
 * shared-state ownership with `key`.
 */
void LuaObject::SetNil(
  const LuaObject& key
)
{
  Ensure(m_state == key.m_state, "key.m_state == m_state");

  TObject nilObject{};
  nilObject.tt = LUA_TNIL;
  nilObject.value.p = nullptr;

  SetTableHelperRaw(key, &nilObject);
}

/**
 * Writes one table entry by string key using a numeric payload.
 */
void LuaObject::SetNumber(
  const char* key,
  const float value
)
{
  Ensure(m_state != nullptr, "m_state");

  TObject object;
  object.tt = LUA_TNUMBER;
  object.value.n = platform::NanToPc(value);
  SetTableHelper(key, &object);
}

/**
 * Writes one table entry by integer key using a numeric payload.
 */
void LuaObject::SetNumber(
  const int32_t index,
  const float value
)
{
  Ensure(m_state != nullptr, "m_state");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  // Added in our engine implementation (lua_QuickTables): luaV_settable for a value that the array part holds.
  if (m_object.tt == LUA_TTABLE && moho::lua_QuickTables) {
    Table* const table = static_cast<Table*>(m_object.value.p);
    if (index >= 1 && index <= table->sizearray && table->array[index - 1].tt != LUA_TNIL) {
      table->flags = 0;
      LuaSetWholeNumber(&table->array[index - 1], platform::NanToPc(value));
      LuaTableWritten(table);
      LuaGcBarrierTable(lstate, table);
      return;
    }
  }

  TObject val{};
  val.tt = LUA_TNUMBER;
  val.value.n = platform::NanToPc(value);

  TObject key{};
  key.tt = LUA_TNUMBER;
  key.value.n = static_cast<float>(index);

  luaV_settable(lstate, &m_object, &key, &val);
}

/**
 * Writes one table entry by LuaObject key using a numeric payload after
 * validating shared-state ownership with `key`.
 */
void LuaObject::SetNumber(
  const LuaObject& key,
  const float value
)
{
  Ensure(m_state == key.m_state, "key.m_state == m_state");

  TObject val{};
  val.tt = LUA_TNUMBER;
  val.value.n = platform::NanToPc(value);

  SetTableHelperRaw(key, &val);
}

/**
 * Writes one table entry by integer key using an integer payload.
 */
void LuaObject::SetInteger(
  const int32_t index,
  const int32_t value
)
{
  Ensure(m_state != nullptr, "m_state");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  TObject val{};
  val.tt = LUA_TNUMBER;
  val.value.n = static_cast<float>(value);

  TObject key{};
  key.tt = LUA_TNUMBER;
  key.value.n = static_cast<float>(index);

  luaV_settable(lstate, &m_object, &key, &val);
}

/**
 * Writes one table entry by string key using an integer payload lane.
 */
void LuaObject::SetInteger(
  const char* key,
  const int32_t value
)
{
  Ensure(m_state != nullptr, "m_state");

  TObject object{};
  object.tt = LUA_TNUMBER;
  object.value.n = static_cast<float>(value);
  SetTableHelper(key, &object);
}

/**
 * Writes one table entry by LuaObject key using an integer payload lane after
 * validating shared-state ownership with `key`.
 */
void LuaObject::SetInteger(
  const LuaObject& key,
  const int32_t value
)
{
  Ensure(m_state == key.m_state, "key.m_state == m_state");

  TObject val{};
  val.tt = LUA_TNUMBER;
  val.value.n = static_cast<float>(value);

  SetTableHelperRaw(key, &val);
}

/**
 * Writes one boolean payload into this table by string key.
 */
void LuaObject::SetBoolean(
  const char* key,
  const bool value
)
{
  Ensure(m_state != nullptr, "m_state");

  TObject object{};
  object.tt = LUA_TBOOLEAN;
  object.value.b = value ? 1 : 0;
  SetTableHelper(key, &object);
}

/**
 * Writes one boolean payload into this table by integer key.
 */
void LuaObject::SetBoolean(
  const int32_t index,
  const bool value
)
{
  Ensure(m_state != nullptr, "m_state");

  lua_State* const lstate = GetActiveCState();

  TObject val{};
  val.value.b = value ? 1 : 0;
  val.tt = LUA_TBOOLEAN;

  TObject key{};
  key.value.n = static_cast<float>(index);
  key.tt = LUA_TNUMBER;

  luaV_settable(lstate, &m_object, &key, &val);
}

/**
 * Writes one boolean payload into this table by LuaObject key after
 * validating shared-state ownership with `key`.
 */
void LuaObject::SetBoolean(
  const LuaObject& key,
  const bool value
)
{
  Ensure(m_state == key.m_state, "key.m_state == m_state");

  TObject val{};
  val.value.b = value ? 1 : 0;
  val.tt = LUA_TBOOLEAN;

  SetTableHelperRaw(key, &val);
}

/**
 * Writes one table field by string key after enforcing shared-state ownership
 * with the source Lua object value.
 */
void LuaObject::SetObject(
  const char* key,
  const LuaObject& value
)
{
  Ensure(m_state == value.m_state, "value.m_state == m_state");
  SetTableHelper(key, const_cast<TObject*>(&value.m_object));
}

void LuaObject::SetObject(
  const char* key,
  LuaObject* value
)
{
  if (value) {
    SetObject(key, *value);
    return;
  }

  TObject nilValue;
  SetTableHelper(key, &nilValue);
}

/**
 * Writes one table entry by LuaObject key/value lanes after validating shared
 * state ownership.
 */
void LuaObject::SetObject(
  const LuaObject& key,
  const LuaObject& value
)
{
  Ensure(m_state == key.m_state, "key.m_state == m_state");
  Ensure(m_state == value.m_state, "value.m_state == m_state");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  SetTableHelperRaw(key, const_cast<TObject*>(&value.m_object));
}

/**
 * Writes one object value into this table by integer key after enforcing
 * shared Lua-state ownership with `value`.
 */
void LuaObject::SetObject(
  const int32_t index,
  const LuaObject& value
)
{
  Ensure(m_state == value.m_state, "value.m_state == m_state");
  SetTableHelper(index, const_cast<TObject*>(&value.m_object));
}

void LuaObject::SetObject(
  const int32_t index,
  LuaObject* value
)
{
  if (value) {
    SetObject(index, *value);
    return;
  }

  TObject nilValue;
  SetTableHelper(index, &nilValue);
}

namespace
{
  /**
   * Assigns one metatable object to a tagged Lua value: table/userdata instances store direct metatable pointers while
   * all other tag lanes update `global_State::_defaultmetatypes[tt]`.
   */
  void AssignMetatableByTaggedValueType(
    lua_State* const state,
    LuaPlus::TObject* const object,
    GCObject* const metatableObject
  )
  {
    if (object->tt == LUA_TTABLE) {
      static_cast<Table*>(object->value.p)->metatable = &metatableObject->h;
      // Added in our engine implementation: lua_GlobalCache
      global_reads::NoteChanged(state->l_G, static_cast<Table*>(object->value.p));
      LuaTableWritten(static_cast<Table*>(object->value.p)); // Added in our engine implementation: lua_GcCleanLists
      LuaGcBarrierTable(state, static_cast<Table*>(object->value.p)); // Added in our engine implementation
      return;
    }

    if (object->tt == LUA_TUSERDATA) {
      static_cast<Udata*>(object->value.p)->metatable = &metatableObject->h;
      // Added in our engine implementation: lua_GcUpdate's hook, and Lua 5.1's luaC_objbarrier on the userdata.
      gc_update::NoteUserdataWritten(state->l_G, static_cast<GCObject*>(object->value.p));
      LuaGcBarrierObject(state, static_cast<GCObject*>(object->value.p), metatableObject);
      return;
    }

    TObject& slot = state->l_G->_defaultmetatypes[object->tt];
    slot.tt = static_cast<int>(metatableObject->gch.tt);
    slot.value.p = metatableObject;
  }
} // namespace

/**
 * Validates that both objects share one Lua state and applies `valueObj` as
 * this object's runtime metatable.
 */
void LuaObject::SetMetaTable(
  const LuaObject& valueObj
)
{
  Ensure(m_state && m_state == valueObj.m_state, "m_state && valueObj.m_state == m_state");

  AssignMetatableByTaggedValueType(m_state->GetCState(), &m_object, static_cast<GCObject*>(valueObj.m_object.value.p));
}

/**
 * Fetches this object's runtime metatable and returns it as a bound LuaObject.
 */
LuaObject LuaObject::GetMetaTable() const
{
  Ensure(m_state != nullptr, "m_state");

  Table* const metatable = luaT_getmetatable(m_state->m_state, &m_object);

  LuaObject out(m_state);
  out.m_object.value.p = metatable;
  out.m_object.tt = metatable->tt;
  return out;
}

/**
 * Creates one new Lua table and stores it in this table at string key `key`.
 */
LuaObject LuaObject::CreateTable(
  const char* const key,
  const int32_t narray,
  const int32_t lnhash
)
{
  Ensure(m_state != nullptr, "m_state");
  Ensure(key != nullptr, "key");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  LuaObject out(m_state);
  Table* const table = luaH_new(lstate, narray, lnhash);
  out.m_object.value.p = table;
  out.m_object.tt = table->tt;
  SetTableHelper(key, &out.m_object);
  return out;
}

/**
 * Creates one new Lua table and stores it in this table at integer key
 * `index`.
 */
LuaObject LuaObject::CreateTable(
  const int32_t index,
  const int32_t narray,
  const int32_t lnhash
)
{
  Ensure(m_state != nullptr, "m_state");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  LuaObject out(m_state);
  Table* const table = luaH_new(lstate, narray, lnhash);
  out.m_object.value.p = table;
  out.m_object.tt = table->tt;

  TObject keyObject{};
  keyObject.tt = LUA_TNUMBER;
  keyObject.value.n = static_cast<float>(index);
  luaV_settable(lstate, &m_object, &keyObject, &out.m_object);
  return out;
}

/**
 * Creates one new Lua table and stores it in this table under LuaObject key
 * `key`.
 */
LuaObject LuaObject::CreateTable(
  const LuaObject& key,
  const int32_t narray,
  const int32_t lnhash
)
{
  Ensure(m_state != nullptr, "m_state");
  Ensure(m_state == key.m_state, "key.m_state == m_state");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  LuaObject out(m_state);
  Table* const table = luaH_new(lstate, narray, lnhash);
  out.m_object.tt = table->tt;
  out.m_object.value.p = table;

  SetTableHelperRaw(key, &out.m_object);
  return out;
}

/**
 * Reopen the same unnamed namespace that houses LuaCall and the three frame
 * primitives so we can build a typed `table.method()` driver on top of them
 * without duplicating their layout.
 */
namespace
{
  /**
   * Intent-first typed frame wrapper used by LuaObject::Insert / Remove / Sort.
   */
  void RunLuaTableMethodCallFrame(
    LuaState* const activeState,
    LuaObject& methodFunction,
    LuaObject* const arg0 = nullptr,
    const bool pushNumericArg = false,
    const lua_Number numericArg = 0.0,
    LuaObject* const arg2 = nullptr
  )
  {
    (void)activeState;

    LuaCall frame{};
    (void)ConstructLuaCallFrame(&frame, &methodFunction);

    if (arg0 != nullptr) {
      (void)PushLuaObjectArgumentToCallFrame(&frame, arg0);
    }

    if (pushNumericArg) {
      // `lua_pushnumber(state->m_state, (float)key)` -- the number goes on the
      // FRAME's thread, the same one every other argument and `lua_call` use,
      // never on the caller's wrapper.
      lua_pushnumber(frame.m_state->m_state, numericArg);
      ++frame.m_numArgs;
    }

    if (arg2 != nullptr) {
      (void)PushLuaObjectArgumentToCallFrame(&frame, arg2);
    }

    LuaStackObject result(activeState, 0);
    const int multret = LUA_MULTRET;
    (void)InvokeLuaCallFrame(&frame, &result, &multret);
  }
} // namespace

/**
 * Runs `table.insert(this, key, obj)` by constructing one Lua call-frame view over the resolved `table.insert`
 * function, pushing `this`, the numeric key, and the value `obj` as arguments onto it, invoking the frame.
 */
void LuaObject::Insert(
  const int32_t key,
  const LuaObject& obj
) const
{
  if (m_state != obj.m_state) {
    throw LuaAssertion("obj.m_state == m_state");
  }

  LuaState* const activeState = m_state->GetActiveState();
  lua_State* const lstate = activeState->m_state;
  const int oldTop = lua_gettop(lstate);

  {
    LuaObject tableObject = activeState->GetGlobal("table");
    LuaObject insertFunction = tableObject["insert"];

    LuaObject thisCopy(*this);
    LuaObject objCopy(obj);
    RunLuaTableMethodCallFrame(activeState, insertFunction, &thisCopy, true, static_cast<lua_Number>(key), &objCopy);
  }

  lua_settop(lstate, oldTop);
}

/**
 * Runs `table.insert(this, obj)` (no explicit index -- appends at the end) by constructing one Lua call-frame view over
 * the resolved `table.insert` function, pushing `this` and the value `obj` as arguments onto it, invoking the frame.
 */
void LuaObject::Insert(
  const LuaObject& obj
) const
{
  if (m_state != obj.m_state) {
    throw LuaAssertion("obj.m_state == m_state");
  }

  LuaState* const activeState = m_state->GetActiveState();
  lua_State* const lstate = activeState->m_state;
  const int oldTop = lua_gettop(lstate);

  {
    LuaObject tableObject = activeState->GetGlobal("table");
    LuaObject insertFunction = tableObject["insert"];

    LuaObject thisCopy(*this);
    LuaObject objCopy(obj);
    RunLuaTableMethodCallFrame(activeState, insertFunction, &thisCopy, false, 0.0, &objCopy);
  }

  lua_settop(lstate, oldTop);
}

/**
 * Runs `table.remove(this, index)` by constructing one Lua call-frame view over `table.remove`, pushing `this` and the
 * numeric index as arguments, invoking the frame, and restoring the original Lua stack top.
 */
void LuaObject::Remove(
  const int32_t index
) const
{
  LuaState* const activeState = m_state->GetActiveState();
  lua_State* const lstate = activeState->m_state;
  const int oldTop = lua_gettop(lstate);

  {
    LuaObject tableObject = activeState->GetGlobal("table");
    LuaObject removeFunction = tableObject["remove"];

    LuaObject thisCopy(*this);
    RunLuaTableMethodCallFrame(activeState, removeFunction, &thisCopy, true, static_cast<lua_Number>(index), nullptr);
  }

  lua_settop(lstate, oldTop);
}

/**
 * Runs `table.sort(this)` by constructing one Lua call-frame view over `table.sort`, pushing `this` as the single
 * argument, invoking the frame, and restoring the original Lua stack top.
 */
void LuaObject::Sort() const
{
  LuaState* const activeState = m_state->GetActiveState();
  lua_State* const lstate = activeState->m_state;
  const int oldTop = lua_gettop(lstate);

  {
    LuaObject tableObject = activeState->GetGlobal("table");
    LuaObject sortFunction = tableObject["sort"];

    LuaObject thisCopy(*this);
    RunLuaTableMethodCallFrame(activeState, sortFunction, &thisCopy, false, 0.0, nullptr);
  }

  lua_settop(lstate, oldTop);
}

/**
 * Reads one entry out of this object's own tagged value by numeric key. The lookup runs straight through
 * `luaV_gettable` on `m_object` - the sibling of `GetByObject`.
 */
LuaObject LuaObject::GetByIndex(
  const int32_t index
) const
{
  Ensure(m_state != nullptr, "m_state");

  lua_State* const lstate = GetActiveCState();

  TObject key{};
  key.value.n = static_cast<lua_Number>(index);
  key.tt = LUA_TNUMBER;

  const TObject* const rawValue = luaV_gettable(lstate, &m_object, &key, 0);
  return LuaObject(m_state, const_cast<TObject*>(rawValue));
}

/**
 * Looks up this table using a LuaObject key and returns the raw slot value.
 */
LuaObject LuaObject::GetByObject(
  const LuaObject& key
) const
{
  Ensure(m_state == key.m_state, "key.m_state == m_state");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  const TObject* const rawValue = luaV_gettable(lstate, &m_object, &key.m_object, 0);
  LuaObject out;
  out.AddToUsedObjectList(m_state, const_cast<TObject*>(rawValue));
  return out;
}

/**
 * Looks up this table using one `LuaStackObject` key lane and returns the
 * resolved raw slot value as a bound LuaObject.
 */
LuaObject LuaObject::GetByObject(
  const LuaStackObject& obj
) const
{
  Ensure(m_state == obj.m_state->m_rootState, "obj.m_state->m_rootState == m_state");

  lua_State* const lstate = GetActiveCState();
  TObject* const keyObject = luaA_index(lstate, obj.m_stackIndex);
  const TObject* const rawValue = luaV_gettable(lstate, &m_object, keyObject, 0);
  return LuaObject(m_state, const_cast<TObject*>(rawValue));
}

/**
 * Forwards straight to operator[](const char*), which reads the table slot with luaH_get. The lookup is therefore raw:
 * no __index metamethod runs.
 */
LuaObject LuaObject::GetByName(
  const char* name
) const
{
  return (*this)[name];
}

namespace
{
  /**
   * Whether `size` bytes are the same; 8 to 16 of them, as `_c_object` has, take two reads.
   */
  [[nodiscard]] bool SameTextOf(
    const char* const a,
    const char* const b,
    const std::size_t size
  ) noexcept
  {
    if (size - 8u > 8u) {
      return std::memcmp(a, b, size) == 0;
    }
    std::uint64_t first[2];
    std::uint64_t last[2];
    std::memcpy(&first[0], a, 8u);
    std::memcpy(&first[1], b, 8u);
    std::memcpy(&last[0], a + size - 8u, 8u);
    std::memcpy(&last[1], b + size - 8u, 8u);
    return ((first[0] ^ first[1]) | (last[0] ^ last[1])) == 0u;
  }
} // namespace

/**
 * Added in our engine implementation (lua_FastBindings), see the declaration:
 * `operator[](const char*)` without the result object.
 */
const TObject* LuaObject::RawSlotByName(
  const char* const name
) const
{
  Ensure(m_state != nullptr, "m_state");
  Ensure(name != nullptr, "name");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  if (m_object.tt != LUA_TTABLE) {
    luaG_typeerror(lstate, &m_object, "index");
  }
  return RawSlotByName(lstate, static_cast<Table*>(m_object.value.p), name);
}

/**
 * Added in our engine implementation, see the declaration.
 */
const TObject* LuaObject::RawSlotByName(
  lua_State* const lstate,
  Table* const table,
  const char* const name
)
{
  // The string that this thread found last for the same name. Where the table has it as a key it is a live string, and
  // its text tells whether its memory was used again; else it is looked for by its text as before.
  static thread_local struct
  {
    const char* name = nullptr;
    const TString* string = nullptr;
    std::uint32_t word = 0;
    std::uint32_t hash = 0;
    std::size_t length = 0;
  } last;
  if (last.name == name && moho::lua_NameRecords) {
    const Node* node = &table->node[last.hash & ((1u << table->lsizenode) - 1u)];
    do {
      if (
        node->KeyIs(LUA_TSTRING) && static_cast<std::uint32_t>(node->KeyValue().b) == last.word &&
        node->i_val.tt != LUA_TNIL
      ) {
        if (last.string->len == last.length && SameTextOf(last.string->str, name, last.length + 1u)) {
          return &node->i_val;
        }
        break;
      }
      node = node->Next();
    } while (node != nullptr);
  }

  const TString* const internedKey = FindInternedString(lstate, name);
  if (internedKey == nullptr) {
    return nullptr;
  }
  last = {
    name, internedKey, LuaPointerWord(internedKey), static_cast<std::uint32_t>(internedKey->hash), std::strlen(name)
  };
  return luaH_getstr(table, const_cast<TString*>(internedKey));
}

/**
 * Validates table indexing, resolves an already-interned string key from the
 * VM string table, and returns the raw table slot value.
 */
LuaObject LuaObject::operator[](
  const char* const name
) const
{
  Ensure(m_state != nullptr, "m_state");
  Ensure(name != nullptr, "name");

  lua_State* const lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  if (m_object.tt != LUA_TTABLE) {
    luaG_typeerror(lstate, &m_object, "index");
  }

  const TString* const internedKey = FindInternedString(lstate, name);
  if (internedKey == nullptr) {
    LuaObject nilValue;
    nilValue.AddToUsedList(m_state);
    nilValue.m_object.tt = LUA_TNIL;
    return nilValue;
  }

  TObject keyObject;
  keyObject.tt = internedKey->tt;
  keyObject.value.p = const_cast<TString*>(internedKey);

  const TObject* const rawValue = luaH_get(static_cast<Table*>(m_object.value.p), &keyObject);
  Ensure(rawValue != nullptr, "obj");

  LuaObject result;
  result.AddToUsedObjectList(m_state, const_cast<TObject*>(rawValue));
  return result;
}

/**
 * Validates state + table type for LuaObject-key indexing, then fetches the
 * raw keyed slot directly from Lua's table storage.
 */
LuaObject LuaObject::operator[](
  const LuaObject& key
) const
{
  if (m_state != key.m_state) {
    throw LuaAssertion("obj.m_state == m_state");
  }

  lua_State* const lstate = GetActiveCState();
  if (m_object.tt != LUA_TTABLE) {
    luaG_typeerror(lstate, &m_object, "index");
  }

  const TObject* const rawValue = luaH_get(static_cast<Table*>(m_object.value.p), &key.m_object);
  LuaObject result;
  result.AddToUsedObjectList(m_state, const_cast<TObject*>(rawValue));
  return result;
}

/**
 * Validates state + table type for integer indexing, then fetches the raw
 * numeric-key slot directly from Lua's table storage.
 */
LuaObject LuaObject::operator[](
  const int32_t index
) const
{
  if (!m_state) {
    throw LuaAssertion("m_state");
  }

  lua_State* const lstate = GetActiveCState();
  if (m_object.tt != LUA_TTABLE) {
    luaG_typeerror(lstate, &m_object, "index");
    if (m_object.tt != LUA_TTABLE) {
      throw LuaAssertion("LUA_TTABLE == (((o)->tt))");
    }
  }

  const TObject* const rawValue = luaH_getnum(static_cast<Table*>(m_object.value.p), index);
  LuaObject result;
  result.AddToUsedObjectList(m_state, const_cast<TObject*>(rawValue));
  return result;
}

/**
 * Validates root-state compatibility for LuaStackObject-key indexing, then
 * resolves the stack key and fetches the raw keyed table slot.
 */
LuaObject LuaObject::operator[](
  const LuaStackObject& key
) const
{
  const LuaState* const rootState = m_state;
  const LuaState* const keyRootState = (key.m_state != nullptr) ? key.m_state->m_rootState : nullptr;
  if (rootState != keyRootState) {
    throw LuaAssertion("obj.m_state->m_rootState == m_state");
  }

  lua_State* const lstate = GetActiveCState();
  if (m_object.tt != LUA_TTABLE) {
    luaG_typeerror(lstate, &m_object, "index");
  }

  TObject* const stackKey = luaA_index(lstate, key.m_stackIndex);
  const TObject* const rawValue = luaH_get(static_cast<Table*>(m_object.value.p), stackKey);
  LuaObject result;
  result.AddToUsedObjectList(m_state, const_cast<TObject*>(rawValue));
  return result;
}

/**
 * Traverses a dotted path and alternates string-key vs numeric-index lookup
 * based on each segment's parse result.
 */
LuaObject LuaObject::Lookup(
  const char* const path
) const
{
  if (path == nullptr || *path == '\0') {
    return *this;
  }

  auto tryParseIndex = [](const char* const text, int32_t* const outIndex) -> bool {
    if (text == nullptr || *text == '\0' || outIndex == nullptr) {
      return false;
    }

    char* parseEnd = nullptr;
    const double parsedValue = platform::ReadNumber(text, &parseEnd);
    if (parseEnd == text || parseEnd == nullptr || *parseEnd != '\0') {
      return false;
    }

    const double minValue = static_cast<double>(std::numeric_limits<int32_t>::min());
    const double maxValue = static_cast<double>(std::numeric_limits<int32_t>::max());
    if (parsedValue < minValue || parsedValue > maxValue) {
      return false;
    }

    *outIndex = static_cast<int32_t>(parsedValue);
    return true;
  };

  LuaObject current = *this;
  std::string mutablePath(path);
  char* segment = mutablePath.data();
  char* dot = std::strchr(segment, '.');

  while (dot != nullptr) {
    *dot = '\0';
    if (*segment == '\0') {
      return {};
    }

    int32_t numericIndex = 0;
    current = tryParseIndex(segment, &numericIndex) ? current[numericIndex] : current[segment];
    if (current.IsNil()) {
      return current;
    }

    segment = dot + 1;
    dot = std::strchr(segment, '.');
  }

  if (*segment == '\0') {
    return {};
  }

  int32_t numericIndex = 0;
  return tryParseIndex(segment, &numericIndex) ? current[numericIndex] : current[segment];
}

namespace
{
  /**
   * Added in our engine implementation: a length read walks the value as a table, so anything else is a Lua error
   * here instead of a read through a pointer that isn't one.
   */
  void RequireTableForLength(
    lua_State* const lstate,
    const TObject& value
  )
  {
    if (value.tt != LUA_TTABLE) {
      luaG_typeerror(lstate, &value, "get length of");
    }
  }
} // namespace

int32_t LuaObject::GetN() const
{
  Ensure(m_state != nullptr, "m_state");

  lua_State* lstate = GetActiveCState();
  Ensure(lstate != nullptr, "active lua state");

  RequireTableForLength(lstate, m_object);

  const int oldTop = lua_gettop(lstate);
  const_cast<LuaObject*>(this)->PushStack(lstate);
#if defined(lua_rawlen)
  const int32_t count = static_cast<int32_t>(lua_rawlen(lstate, -1));
#elifdef lua_objlen
  const int32_t count = static_cast<int32_t>(lua_objlen(lstate, -1));
#else
  const int32_t count = luaL_getn(lstate, -1);
#endif
  lua_settop(lstate, oldTop);
  return count;
}

/**
 * Pushes this object to the active Lua stack, reads Lua table length via
 * `lua_getn`, then restores stack top and returns that element count.
 * Changed in our engine implementation: an `n` that is no length (negative, infinite) is 0, because callers size
 * arrays.
 */
int32_t LuaObject::GetCount() const
{
  Ensure(m_state != nullptr, "m_state");

  LuaState* const activeState = GetActiveState();
  Ensure(activeState != nullptr, "active state");
  Ensure(activeState->m_state != nullptr, "active lua state");
  RequireTableForLength(activeState->m_state, m_object);

  const int oldTop = lua_gettop(activeState->m_state);
  const_cast<LuaObject*>(this)->PushStack(activeState);
  const int stackIndex = lua_gettop(activeState->m_state);
  const int32_t count = std::max(static_cast<int32_t>(lua_getn(activeState->m_state, stackIndex)), 0);
  lua_settop(activeState->m_state, oldTop);
  return count;
}

/**
 * Iterates all table entries and returns the number of key/value pairs.
 */
int32_t LuaObject::GetTableCount() const
{
  int32_t count = 0;
  LuaTableIterator iter(*this, 1);
  while (!iter.m_isDone) {
    ++count;
    iter.Next();
  }
  return count;
}

/**
 * Creates one C closure with `tagMethod` upvalues from the Lua root-state
 * stack, then assigns it into this table object under `key`.
 */
void LuaObject::Register(
  const char* const key,
  CFunction const value,
  const int32_t tagMethod
)
{
  Ensure(m_state != nullptr, "m_state");
  Ensure(m_state->m_state != nullptr, "lua state");
  Ensure(m_state->m_state->l_G != nullptr, "lua global state");
  Ensure(key != nullptr, "key");
  Ensure(value != nullptr, "value");

  lua_State* const closureState = m_state->m_state->l_G->lstate;
  Ensure(closureState != nullptr, "closure state");

  Closure* const closure = luaF_newCclosure(closureState, tagMethod);
  LuaSetCFunction(closure->c, value);
  closureState->top -= tagMethod;

  for (int upvalueIndex = tagMethod - 1; upvalueIndex >= 0; --upvalueIndex) {
    closure->c.upvalue[upvalueIndex] = closureState->top[upvalueIndex];
    closureState->top[upvalueIndex].tt = 0;
  }

  TObject closureObject{};
  closureObject.value.p = closure;
  closureObject.tt = static_cast<int>(closure->c.tt);
  SetTableHelper(key, &closureObject);
}

namespace
{
  /**
   * Wire tags of the SCR byte-stream format, written by LuaObject::ToByteStream.
   */
  constexpr int8_t kScrTagNumber = 0;
  constexpr int8_t kScrTagString = 1;
  constexpr int8_t kScrTagNil = 2;
  constexpr int8_t kScrTagBoolean = 3;
  constexpr int8_t kScrTagTableBegin = 4;
  constexpr int8_t kScrTagTableEnd = 5;

  /**
   * Deepest table nesting the decoder rebuilds. Each nested table is one
   * recursion, and a 64 KB lobby message or sim callback holds 65535
   * table-begin tags, enough to overflow any thread's stack. Nothing the
   * engine or the game's Lua sends nests within an order of magnitude of it.
   * Tables below this depth are skipped, not refused: FAF's lobby relays what
   * a player sent a few levels deeper (a joiner's player options end up in
   * the host's Launch message), so refusing would let one player's deep table
   * stop everyone else's launch.
   */
  constexpr int kScrMaxTableDepth = 256;

  /**
   * The stream comes off the network (lobby data, sim callbacks, chat), so a malformed one is the sender's fault: it
   * fails the decode like a short read (BinaryReader::PrematureEOF) does, and the caller drops it.
   */
  [[noreturn]] void ThrowMalformedScrStream(
    const char* const reason
  )
  {
    throw std::runtime_error(std::string("Malformed lua byte stream: ") + reason);
  }

  bool ReadScrValue(LuaObject& out, LuaState* state, const scfa::BinaryReader* reader, int tablesLeft);
} // namespace

/**
 * Deserializes one tagged Lua payload from a binary stream and recursively rebuilds nested table key/value pairs.
 */
void LuaObject::SCR_FromByteStream(
  LuaObject& out,
  LuaState* state,
  const scfa::BinaryReader* reader
)
{
  Ensure(state != nullptr, "state");
  Ensure(reader != nullptr, "reader");

  ReadScrValue(out, state, reader, kScrMaxTableDepth);
}

/**
 * Added in our engine implementation: see the declaration. The stream was written by ToByteStream in this process,
 * which recursed as deep as this decode will, so the nesting cap guards nothing here.
 */
void LuaObject::SCR_FromLocalByteStream(
  LuaObject& out,
  LuaState* state,
  const scfa::BinaryReader* reader
)
{
  Ensure(state != nullptr, "state");
  Ensure(reader != nullptr, "reader");

  ReadScrValue(out, state, reader, std::numeric_limits<int>::max());
}

namespace
{
  /**
   * Consumes the rest of a table whose begin tag has been read, nested
   * tables included, with a counter instead of recursion.
   */
  void SkipScrTable(
    const scfa::BinaryReader* const reader
  )
  {
    std::size_t openTables = 1;
    while (openTables != 0) {
      int8_t luaType = 0;
      reader->ReadExact(luaType);
      switch (luaType) {
      case kScrTagNumber: {
        float number = 0.0f;
        reader->ReadExact(number);
        break;
      }
      case kScrTagString: {
        fa::string string;
        reader->ReadString(&string);
        break;
      }
      case kScrTagBoolean: {
        int8_t byteValue = 0;
        reader->ReadExact(byteValue);
        break;
      }
      case kScrTagTableBegin:
        ++openTables;
        break;
      case kScrTagTableEnd:
        --openTables;
        break;
      default:
        break;
      }
    }
  }

  /**
   * The body of SCR_FromByteStream, one tagged value at a time; `tablesLeft` is how many more levels of table nesting
   * may be opened. Returns false for a table past that depth, which is skipped instead.
   */
  bool ReadScrValue(
    LuaObject& out,
    LuaState* const state,
    const scfa::BinaryReader* const reader,
    const int tablesLeft
  )
  {
    LuaObject result;
    int8_t luaType = 0;
    reader->ReadExact(luaType);

    switch (luaType) {
    case kScrTagNumber: {
      float number = 0.0f;
      reader->ReadExact(number);
      result.AssignNumber(state, number);
      break;
    }
    case kScrTagString: {
      fa::string string;
      reader->ReadString(&string);
      result.AssignString(state, string.c_str());
      break;
    }
    case kScrTagNil:
      result.AssignNil(state);
      break;
    case kScrTagBoolean: {
      int8_t byteValue = 0;
      reader->ReadExact(byteValue);
      result.AssignBoolean(state, byteValue != 0);
      break;
    }
    case kScrTagTableBegin: {
      if (tablesLeft <= 0) {
        SkipScrTable(reader);
        return false;
      }
      result.AssignNewTable(state, 0, 0);

      // Peek the next tag through Stream::CheckByte: it reads one byte and
      // rewinds the read window by one. Reaching for the virtual unget
      // directly instead skips that rewind, and MemBufferStream's override
      // throws unconditionally - which made every table fail to load.
      scfa::Stream& stream = *const_cast<scfa::Stream*>(reader->stream());
      while (stream.CheckByte() != kScrTagTableEnd) {
        LuaObject key;
        const bool haveKey = ReadScrValue(key, state, reader, tablesLeft - 1);
        if (haveKey && key.IsNil()) {
          ThrowMalformedScrStream("nil table key");
        }
        // A NaN key makes luaH_set raise a Lua error, which unwinds with
        // the error message still pushed on the Lua stack.
        if (haveKey && key.IsNumber() && key.GetNumber() != key.GetNumber()) {
          ThrowMalformedScrStream("NaN table key");
        }

        LuaObject value;
        const bool haveValue = ReadScrValue(value, state, reader, tablesLeft - 1);
        if (haveValue && value.IsNil()) {
          ThrowMalformedScrStream("nil table value");
        }

        // An entry with a key or value nested too deeply is left out.
        if (haveKey && haveValue) {
          result.SetObject(key, value);
        }
      }

      // Consume the end-of-table tag the peek left in place.
      (void)reader->ReadChar();
      break;
    }
    case kScrTagTableEnd:
      scfa::Warnf("Failed to deserialize lua object: an unexpected end-of-table marker found.");
      result.AssignNil(state);
      break;
    default:
      scfa::Warnf("Unknown lua data cannot be deserialized.");
      result.AssignNil(state);
      break;
    }

    out = result;
    return true;
  }
} // namespace

/**
 * Validates this object has a bound state, raises Lua's type-error lane for
 * non-nil/non-boolean values, and returns Lua truthiness for boolean lanes.
 */
bool LuaObject::GetBoolean() const
{
  if (!m_state) {
    throw LuaAssertion("m_state");
  }

  lua_State* const lstate = GetActiveCState();
  if (m_object.tt != LUA_TNIL && m_object.tt != LUA_TBOOLEAN) {
    luaG_typeerror(lstate, &m_object, "get as boolean");
  }

  return m_object.tt != LUA_TNIL && (m_object.tt != LUA_TBOOLEAN || m_object.value.b != 0);
}

/**
 * Validates this object has a bound state, raises Lua's type-error lane for
 * non-string values, and returns the underlying interned string buffer.
 */
const char* LuaObject::GetString() const
{
  if (!m_state) {
    throw LuaAssertion("m_state");
  }

  lua_State* const lstate = GetActiveCState();
  if (m_object.tt != LUA_TSTRING) {
    luaG_typeerror(lstate, &m_object, "get as string");
  }

  const auto* ts = static_cast<const TString*>(m_object.value.p);
  return ts->str;
}

/**
 * Returns current string length when already string, otherwise tries Lua's
 * number-to-string conversion and returns resulting length on success.
 */
int32_t LuaObject::ToStrLen()
{
  if (m_object.tt == LUA_TSTRING) {
    const auto* const text = static_cast<const TString*>(m_object.value.p);
    return static_cast<int32_t>(text->len);
  }

  lua::object_links::BeforeNewValue(*this); // Added in our engine implementation
  if (luaV_tostring(m_state->m_state, &m_object) != 0) {
    const auto* const text = static_cast<const TString*>(m_object.value.p);
    return static_cast<int32_t>(text->len);
  }

  return 0;
}

/**
 * Returns one integer truncation of this value when numeric/coercible,
 * otherwise returns `0`.
 */
int32_t LuaObject::ToInteger() const
{
  TObject parsed{}; // holds the number when this value is a text
  const TObject* const number = luaV_tonumber(&m_object, &parsed);
  return number != nullptr ? fa::TruncateToInt(number->value.n) : 0;
}

/**
 * Returns numeric payload when already numeric, otherwise attempts Lua numeric
 * coercion and returns `0` on conversion failure.
 */
double LuaObject::ToNumber() const
{
  TObject parsed{}; // holds the number when this value is a text
  const TObject* const number = luaV_tonumber(&m_object, &parsed);
  return number != nullptr ? static_cast<double>(platform::NanFromPc(number->value.n)) : 0.0;
}

/**
 * Returns the current interned string buffer when this object is already a string, otherwise attempts in-place Lua
 * coercion via `luaV_tostring` and returns `nullptr` when conversion fails.
 */
const char* LuaObject::ToString() const
{
  if (m_object.tt == LUA_TSTRING) {
    return static_cast<const GCObject*>(m_object.value.p)->ts.str;
  }

  lua::object_links::BeforeNewValue(const_cast<LuaObject&>(*this)); // Added in our engine implementation
  TObject* const object = const_cast<TObject*>(&m_object);
  if (luaV_tostring(m_state->m_state, object) != 0) {
    return static_cast<const GCObject*>(object->value.p)->ts.str;
  }

  return nullptr;
}

/**
 * Asserts state binding, enforces numeric type, and returns numeric payload.
 */
double LuaObject::GetNumber() const
{
  Ensure(m_state != nullptr, "m_state");
  if (m_object.tt != LUA_TNUMBER) {
    luaG_typeerror(m_state->m_state->l_G->lstate, &m_object, "get as number");
  }
  return static_cast<double>(platform::NanFromPc(m_object.value.n));
}

/**
 * Asserts state binding, enforces numeric type, and returns int-truncated payload.
 */
int32_t LuaObject::GetInteger() const
{
  Ensure(m_state != nullptr, "m_state");
  if (m_object.tt != LUA_TNUMBER) {
    luaG_typeerror(m_state->m_state->l_G->lstate, &m_object, "get as int");
  }
  return fa::TruncateToInt(m_object.value.n);
}

namespace
{
  /**
   * Deepest table nesting the encoder writes; past it an entry is left out.
   * Each level is one recursion on the calling thread (the sim's for Sync),
   * and a table that contains itself would otherwise recurse until the stack
   * ran out. Well above anything real: remote data arrives capped at 256
   * levels (kScrMaxTableDepth) and the sim adds a few on top.
   */
  constexpr std::size_t kScrMaxEncodeDepth = 1024;

  /**
   * Values the SCR format carries inside a table.
   */
  [[nodiscard]] bool IsScrEncodable(
    const LuaObject& value
  ) noexcept
  {
    return value.IsBoolean() || value.IsNumber() || value.IsString() || value.IsTable();
  }

  bool WriteScrValue(LuaObject& value, scfa::Stream& stream, std::vector<const void*>& openTables);
} // namespace

/**
 * Encodes one LuaObject value into the SCR tagged stream format and recursively serializes table keys/values while
 * warning on userdata/unsupported lanes.
 */
bool LuaObject::ToByteStream(
  scfa::Stream& stream
)
{
  std::vector<const void*> openTables;
  return WriteScrValue(*this, stream, openTables);
}

namespace
{
  /**
   * The body of LuaObject::ToByteStream; `openTables` holds the tables
   * enclosing `value`, outermost first.
   */
  bool WriteScrValue(
    LuaObject& value,
    scfa::Stream& stream,
    std::vector<const void*>& openTables
  )
  {
    char typeTag;
    bool success = true;

    const auto skipEntry = [&openTables](const LuaObject& entry) {
      if (!IsScrEncodable(entry)) {
        scfa::Warnf(
          entry.IsUserData() ? "Lua user data cannot be serialized." : "Unsupported lua value cannot be serialized."
        );
        return true;
      }
      if (entry.IsTable()) {
        const void* const table = entry.m_object.value.p;
        if (std::find(openTables.begin(), openTables.end(), table) != openTables.end()) {
          scfa::Warnf("Attempt to serialize a lua table that contains itself.");
          return true;
        }
        if (openTables.size() >= kScrMaxEncodeDepth) {
          scfa::Warnf(
            "Attempt to serialize lua tables nested more than %u deep.", static_cast<unsigned>(kScrMaxEncodeDepth)
          );
          return true;
        }
      }
      return false;
    };

    if (!value.m_state || value.IsNil()) {
      typeTag = 2;
      if (stream.mWriteEnd != stream.mWriteHead) {
        *stream.mWriteHead = typeTag;
        ++stream.mWriteHead;
      } else {
        stream.VirtWrite(&typeTag, 1);
      }
      return true;
    }

    if (value.IsBoolean()) {
      typeTag = 3;
      if (stream.mWriteEnd != stream.mWriteHead) {
        *stream.mWriteHead = typeTag;
        ++stream.mWriteHead;
      } else {
        stream.VirtWrite(&typeTag, 1);
      }

      const bool boolValue = value.GetBoolean();
      typeTag = boolValue ? 1 : 0;
      if (stream.mWriteEnd != stream.mWriteHead) {
        *stream.mWriteHead = typeTag;
        ++stream.mWriteHead;
      } else {
        stream.VirtWrite(&typeTag, 1);
      }
      return true;
    }

    if (value.IsNumber()) {
      typeTag = 0;
      stream.Write(typeTag);
      const float number = platform::NanToPc(static_cast<float>(value.GetNumber()));
      stream.Write(number);
      return true;
    }

    if (value.IsString()) {
      typeTag = 1;
      stream.Write(typeTag);
      const char* str = value.GetString();
      stream.Write(str ? str : "");
      return true;
    }

    if (value.IsTable()) {
      typeTag = 4;
      stream.Write(typeTag);

      openTables.push_back(value.m_object.value.p);
      LuaTableIterator iter(value, 1);
      while (!iter.m_isDone) {
        LuaObject entryKey = iter.GetKey();
        LuaObject entryValue = iter.GetValue();
        if (skipEntry(entryKey) || skipEntry(entryValue)) {
          success = false;
        } else {
          if (!WriteScrValue(entryKey, stream, openTables)) {
            success = false;
          }
          if (!WriteScrValue(entryValue, stream, openTables)) {
            success = false;
          }
        }

        iter.Next();
      }
      openTables.pop_back();

      typeTag = 5;
      stream.Write(typeTag);
      return success;
    }

    if (value.IsUserData()) {
      scfa::Warnf("Lua user data cannot be serialized.");
      typeTag = 2;
      stream.Write(typeTag);
      return false;
    }

    scfa::Warnf("Unsupported lua value cannot be serialized.");
    typeTag = 2;
    stream.Write(typeTag);
    return false;
  }
} // namespace

namespace scfa
{
} // namespace scfa

struct TableSerializer : scfa::SerSaveLoadHelper<Table>
{};

namespace
{
  TableSerializer gTableSerializer;
} // namespace

struct LClosureSerializer : scfa::SerSaveLoadHelper<LClosure>
{};

namespace
{
  LClosureSerializer gLClosureSerializer;
} // namespace

struct ProtoSerializer : scfa::SerSaveLoadHelper<Proto>
{};

namespace
{
  ProtoSerializer gProtoSerializer;
} // namespace

/**
 * `scfa::SerSaveLoadHelper<lua_State>`.
 */
struct lua_StateSerializer : scfa::SerSaveLoadHelper<lua_State>
{};

namespace
{
  lua_StateSerializer glua_StateSerializer;
} // namespace

struct TObjectSerializer : scfa::SerSaveLoadHelper<TObject>
{};

namespace
{
  TObjectSerializer gTObjectSerializer;
} // namespace

struct UdataSerializer : scfa::SerSaveLoadHelper<Udata>
{};

namespace
{
  UdataSerializer gUdataSerializer;
} // namespace

namespace LuaPlus
{
  struct LuaObjectSerializer : scfa::SerSaveLoadHelper<LuaObject>
  {};
} // namespace LuaPlus

namespace
{
  LuaPlus::LuaObjectSerializer gLuaObjectSerializer;
} // namespace
