// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/ScrLuaUserData.h"
#include "moho/script/CScriptObject.h"
#include "CScriptObject.h"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <string>
#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaError.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/Entity.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/WeakPtr.h"
#include "moho/unit/core/UnitWeapon.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/entity/Prop.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/UnitTickStamps.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;

scfa::RType* CScriptObject::sType = nullptr;
scfa::RType* CScriptObject::sPointerType = nullptr;

namespace
{
  constexpr const char* kIsDestroyedName = "IsDestroyed";
  constexpr const char* kIsDestroyedHelpText = "Has the c++ object been destroyed?";
  constexpr const char* kPrintUserName = "print";
  constexpr const char* kPrintUserHelpText = "Print a log message";
  constexpr const char* kLogName = "LOG";
  constexpr const char* kLogHelpText = "Print a log message";
  constexpr const char* kWarnName = "WARN";
  constexpr const char* kWarnHelpText = "Pop up a warning dialog";
  constexpr const char* kSpewName = "SPEW";
  constexpr const char* kSpewHelpText = "Spew to log";
  constexpr const char* kDoscriptName = "doscript";
  constexpr const char* kDoscriptHelpText =
    "doscript(script, [env]) -- run another script. The environment table, if given, will be used for the script's "
    "global variables.";

  [[nodiscard]] LuaPlus::LuaState* ResolveBindingState(
    lua_State* const luaContext
  ) noexcept
  {
    return luaContext ? luaContext->stateUserData : nullptr;
  }

  LuaPlus::LuaObject GetScriptObjectMetatable(
    LuaPlus::LuaState* state
  )
  {
    return CScrLuaMetatableFactory<CScriptObject*>::Instance().Get(state);
  }

  /**
   * Builds `_c_object` userdata lane for one `CScriptObject*` owner slot and
   * applies `CScrLuaMetatableFactory<CScriptObject*>` metatable.
   */
  [[nodiscard]]
  LuaPlus::LuaObject CreateLuaScriptObject(
    LuaPlus::LuaState* const state,
    CScriptObject** const objectSlot
  )
  {
    LuaPlus::LuaObject out;
    if (!state || !objectSlot) {
      return out;
    }

    LuaPlus::LuaObject metatable = GetScriptObjectMetatable(state);
    scfa::RRef objectRef{};
    objectRef = scfa::MakeRRef<moho::CScriptObject*>(objectSlot);
    out.AssignNewUserData(state, objectRef);
    out.SetMetaTable(metatable);
    return out;
  }

  /**
   * Lua truthiness of one script result, as every bool-returning RunScript_* reads it: their inner calls all use
   * `lua_toboolean`, so only nil and `false` are false -- `0`, strings and tables are true.
   */
  [[nodiscard]] bool LuaValueToBool(
    const LuaPlus::LuaObject& value
  ) noexcept
  {
    return static_cast<bool>(value);
  }

  /**
   * A weak link that no longer resolves becomes Lua `nil` -- never an unbound `LuaObject`.
   */
  [[nodiscard]] LuaPlus::LuaObject MakeNilLuaObject(
    const LuaPlus::LuaObject& stateOwner
  )
  {
    LuaPlus::LuaObject nilObject;
    if (LuaPlus::LuaState* const state = stateOwner.GetActiveState(); state != nullptr) {
      nilObject.AssignNil(state);
    }
    return nilObject;
  }

  [[nodiscard]] LuaPlus::LuaObject ResolveUnitLuaObjectFromWeakLink(
    const WeakPtr<Unit>& unitLink,
    const LuaPlus::LuaObject& selfObject
  )
  {
    Unit* const unit = unitLink.GetObjectPtr();
    if (!unit) {
      return MakeNilLuaObject(selfObject);
    }

    LuaPlus::LuaObject unitObject = unit->GetLuaObject();
    if (!unitObject.m_state) {
      return MakeNilLuaObject(selfObject);
    }
    return unitObject;
  }

  [[nodiscard]] LuaPlus::LuaObject ResolveEntityLuaObjectFromWeakLink(
    const WeakPtr<Entity>& entityLink,
    const LuaPlus::LuaObject& selfObject
  )
  {
    const Entity* const entity = entityLink.GetObjectPtr();
    if (!entity) {
      return MakeNilLuaObject(selfObject);
    }

    // The script-side object, not the `_c_object` userdata. Both weak-entity
    // call lanes push `CScriptObject::mLuaObj` --
    // `LuaFunction::Call_ObjectWeakent` and `Call_ObjectWeakentNumString_Num`.
    // `cObject` carries only the bare
    // `CScrLuaMetatableFactory<CScriptObject*>` metatable, which defines no
    // methods at all, so every callback that takes an entity got a handle it
    // could not call anything on: `OnStartReclaim(self, target)` died on
    // `target:GetPosition()` in effectutilitiesgeneric.lua, which aborted the
    // script before `GetReclaimCosts` and failed the whole reclaim task.
    const CScriptObject* const scriptObject = static_cast<const CScriptObject*>(entity);
    if (!scriptObject->mLuaObj.m_state) {
      return MakeNilLuaObject(selfObject);
    }
    return scriptObject->mLuaObj;
  }

  struct WeakEntityUnlinkScope
  {
    explicit WeakEntityUnlinkScope(
      WeakPtr<Entity>& linkRef
    )
      : link(linkRef)
    {}

    ~WeakEntityUnlinkScope()
    {
      link.UnlinkFromOwnerChain();
    }

    WeakPtr<Entity>& link;
  };

  /**
   * Calls one Lua function with `(selfObject, weakEntityLuaObjectOrNil, amount, damageType)`
   * and returns the numeric Lua result while restoring the caller stack top.
   */
  [[nodiscard]] float CallObjectWeakEntityNumStringNum(
    LuaPlus::LuaFunction<LuaPlus::LuaObject>& function,
    LuaPlus::LuaObject selfObject,
    float amount,
    std::string damageType,
    WeakPtr<Entity> weakSource
  )
  {
    WeakEntityUnlinkScope unlinkScope(weakSource);

    lua_State* const activeState = function.GetActiveCState();
    const LuaPlus::LuaStackTopGuard restoreTop(activeState);

    function.PushStack(activeState);
    selfObject.PushStack(activeState);

    const Entity* const sourceEntity = weakSource.GetObjectPtr();
    if (!sourceEntity) {
      lua_pushnil(activeState);
    } else {
      const auto* const sourceScriptObject = static_cast<const CScriptObject*>(sourceEntity);
      if (!sourceScriptObject->mLuaObj.m_state) {
        lua_pushnil(activeState);
      } else {
        const_cast<LuaPlus::LuaObject&>(sourceScriptObject->mLuaObj).PushStack(activeState);
      }
    }

    lua_pushnumber(activeState, static_cast<lua_Number>(amount));
    lua_pushlstring(activeState, damageType.c_str(), static_cast<size_t>(damageType.size()));
    lua_call(activeState, 4, 1);

    return static_cast<float>(lua_tonumber(activeState, -1));
  }

  /**
   * Calls one Lua function with `(selfObject, weakEntityLuaObjectOrNil, amount,
   * payloadObject, damageType)` and restores the caller stack top.
   */
  void CallObjectNumObjectStringWeakEntity(
    LuaPlus::LuaFunction<LuaPlus::LuaObject>& function,
    LuaPlus::LuaObject selfObject,
    const float amount,
    LuaPlus::LuaObject payloadObject,
    std::string damageType,
    WeakPtr<Entity> weakSource
  )
  {
    WeakEntityUnlinkScope unlinkScope(weakSource);

    lua_State* const activeState = function.GetActiveCState();
    const LuaPlus::LuaStackTopGuard restoreTop(activeState);

    function.PushStack(activeState);
    selfObject.PushStack(activeState);

    const Entity* const sourceEntity = weakSource.GetObjectPtr();
    if (!sourceEntity) {
      lua_pushnil(activeState);
    } else {
      const auto* const sourceScriptObject = static_cast<const CScriptObject*>(sourceEntity);
      if (!sourceScriptObject->mLuaObj.m_state) {
        lua_pushnil(activeState);
      } else {
        const_cast<LuaPlus::LuaObject&>(sourceScriptObject->mLuaObj).PushStack(activeState);
      }
    }

    lua_pushnumber(activeState, static_cast<lua_Number>(amount));
    payloadObject.PushStack(activeState);
    lua_pushlstring(activeState, damageType.c_str(), static_cast<size_t>(damageType.size()));
    lua_call(activeState, 5, 1);
  }

  /**
   * Applies one byte of print-concat formatting: newline flushes, tab expands to the next 8-column stop, and other
   * control bytes map to a literal tab.
   */
  void AppendConcatByteToLogLine(
    const std::uint8_t byteValue,
    std::string& lineBuffer,
    LuaPlus::LuaState* const state,
    const moho::ScrConcatArgsSink sink
  )
  {
    if (byteValue == '\n') {
      sink(state, lineBuffer.c_str());
      lineBuffer.clear();
      return;
    }

    if (byteValue == '\t') {
      const std::uint8_t sizeLowByte = static_cast<std::uint8_t>(lineBuffer.size());
      const std::size_t spaceCount =
        static_cast<std::size_t>((static_cast<std::uint8_t>(sizeLowByte - 1u) & 0x07u) + 1u);
      lineBuffer.append(spaceCount, ' ');
      return;
    }

    if (byteValue < 0x20u) {
      lineBuffer.push_back('\t');
      return;
    }

    lineBuffer.push_back(static_cast<char>(byteValue));
  }

  /**
   * Prints one concat-produced line to the console output stream.
   */
  void EmitConcatLineToConsole(
    LuaPlus::LuaState* const state,
    const char* const line
  )
  {
    (void)state;
    moho::CON_Printf("%s", line ? line : "");
  }

  /**
   * Resolves the global `tostring` callable for one Lua state and validates
   * it is invokable.
   */
  [[nodiscard]] LuaPlus::LuaObject ResolveToStringGlobalCallable(
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaObject out{};
    if (state == nullptr) {
      return out;
    }

    LuaPlus::LuaObject globals = state->GetGlobals();
    out = globals["tostring"];
    if (!out.IsFunction()) {
      out.TypeError("call");
    }
    return out;
  }

  /**
   * Emits one concat-produced line through info-severity logging.
   */
  void EmitConcatLineToLogf(
    LuaPlus::LuaState* const state,
    const char* const line
  )
  {
    (void)state;
    scfa::Logf("%s", line ? line : "");
  }

  /**
   * Emits one concat-produced line through warn-severity logging.
   */
  void EmitConcatLineToWarnf(
    LuaPlus::LuaState* const state,
    const char* const line
  )
  {
    (void)state;
    scfa::Warnf("%s", line ? line : "");
  }

  /**
   * Emits one concat-produced line through debug-severity logging.
   */
  void EmitConcatLineToDebugf(
    LuaPlus::LuaState* const state,
    const char* const line
  )
  {
    (void)state;
    scfa::Debugf("%s", line ? line : "");
  }

  /**
   * Emits the `OnCharPressed` script-warning lane for one caught C++ exception
   * during `CScriptObject::RunScriptOnCharPressed`.
   */
  void LogOnCharPressedExceptionWarning(
    const WeakPtr<CScriptObject>& weakGuard,
    const std::exception& exceptionObject
  )
  {
    if (CScriptObject* const warningOwner = weakGuard.GetObjectPtr(); warningOwner != nullptr) {
      warningOwner->LogScriptWarning(warningOwner, "OnCharPressed", exceptionObject.what());
    }
  }

} // namespace

/**
 * Initializes weak-link storage; the `InstanceCounter<CScriptObject>` base
 * counts the instance.
 */
CScriptObject::CScriptObject()
{
  weakLinkHead_ = nullptr;
}

/**
 * Initializes base storage then creates/attaches Lua object state.
 */
CScriptObject::CScriptObject(
  const LuaPlus::LuaObject& metaOrFactory,
  const LuaPlus::LuaObject& arg1,
  const LuaPlus::LuaObject& arg2,
  const LuaPlus::LuaObject& arg3
)
  : CScriptObject()
{
  CreateLuaObject(metaOrFactory, arg1, arg2, arg3);
}

/**
 * Clears the Lua `_c_object` back-reference. The bases then run in reverse: `InstanceCounter` takes the instance count
 * back, and the `WeakObject` base drops every weak reference.
 */
CScriptObject::~CScriptObject()
{
  if (cObject.m_state) {
    CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(cObject);
    if (scriptObjectSlot) {
      *scriptObjectSlot = nullptr;
    }
  }
}

scfa::RType* CScriptObject::StaticGetClass()
{
  if (!sType) {
    sType = scfa::LookupRType(typeid(CScriptObject));
  }
  return sType;
}

scfa::RType* CScriptObject::GetPointerType()
{
  scfa::RType* cached = sPointerType;
  if (!cached) {
    cached = scfa::LookupRType(typeid(CScriptObject*));
    sPointerType = cached;
  }
  return cached;
}

void CScriptObject::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  scfa::RRef ownerRef{};
  scfa::RType* luaObjectType = scfa::RTypeOf<LuaPlus::LuaObject>();
  archive->Read(luaObjectType, &cObject, ownerRef);

  luaObjectType = scfa::RTypeOf<LuaPlus::LuaObject>();
  archive->Read(luaObjectType, &mLuaObj, ownerRef);
}

void CScriptObject::MemberSerialize(
  scfa::WriteArchive* const archive
)
{
  scfa::RRef ownerRef{};
  scfa::RType* luaObjectType = scfa::RTypeOf<LuaPlus::LuaObject>();
  archive->Write(luaObjectType, &cObject, ownerRef);

  luaObjectType = scfa::RTypeOf<LuaPlus::LuaObject>();
  archive->Write(luaObjectType, &mLuaObj, ownerRef);
}

/**
 * Default `where` text for script-error warnings: `CScriptObject at %08x` of
 * `this` -- lower-case, zero-padded hex, not `%p`.
 */
fa::string CScriptObject::GetErrorDescription()
{
  return scfa::STR_Printf("CScriptObject at %p", static_cast<const void*>(this));
}

void CScriptObject::CreateLuaObject(
  const LuaPlus::LuaObject& metaOrFactory,
  const LuaPlus::LuaObject& arg1,
  const LuaPlus::LuaObject& arg2,
  const LuaPlus::LuaObject& arg3
)
{
  // `GetActiveState()` is a different accessor - it walks
  // m_state->m_state->l_G->lstate->stateUserData with no null checks - so
  // asking it first crashed on every unbound factory object. Callers pass one
  // routinely: `UnitWeapon` hands `CScriptEvent` a default-constructed
  // LuaObject.
  LuaPlus::LuaState* const state = metaOrFactory.m_state;
  if (!state) {
    return;
  }

  lua_State* lstate = state->GetCState();
  const int stackTop = lua_gettop(lstate);
  // Added in our engine implementation: the class's own script can delete this object, as one that ends an order does.
  const WeakPtr<CScriptObject> weakGuard(this);

  // Fixed in our engine implementation (#533): running out of Lua memory here is fatal. Every
  // VM shares one heap, so nothing else could continue either. The base description, because
  // an entity under construction has no blueprint yet.
  const auto dieOutOfMemory = [this] {
    scfa::Die("Out of Lua memory while creating the script object of %s", CScriptObject::GetErrorDescription().c_str());
  };

  try {
    LuaPlus::LuaObject callObject;
    metaOrFactory.PushStack(lstate);
    if (lua_getmetatable(lstate, -1) != 0) {
      lua_pushstring(lstate, "__call");
      lua_gettable(lstate, -2);
      callObject = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, -1));
    }
    lua_settop(lstate, stackTop);

    LuaPlus::LuaObject created;
    if (callObject.IsNil()) {
      created.AssignNewTable(state, 0, 1);
      created.SetMetaTable(metaOrFactory);
    } else {
      callObject.PushStack(lstate);
      const int funcTop = lua_gettop(lstate);

      metaOrFactory.PushStack(lstate);
      if (arg1.m_state) {
        const_cast<LuaPlus::LuaObject&>(arg1).PushStack(lstate);
      }
      if (arg2.m_state) {
        const_cast<LuaPlus::LuaObject&>(arg2).PushStack(lstate);
      }
      if (arg3.m_state) {
        const_cast<LuaPlus::LuaObject&>(arg3).PushStack(lstate);
      }

      const int nargs = lua_gettop(lstate) - funcTop;
      const int status = LuaCallProtected(lstate, nargs, 1);
      if (status == LUA_ERRMEM) {
        dieOutOfMemory();
      }
      if (status != 0) {
        const LuaPlus::LuaStackObject err(state, -1);
        scfa::Warnf("Fault in lua: %s", err.GetString());
        lua_settop(lstate, stackTop);
        return;
      }

      created = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, -1));
      lua_settop(lstate, stackTop);
      if (weakGuard.GetObjectPtr() == nullptr) {
        return;
      }
    }

    SetLuaObject(created);
  } catch (const lua_MemError&) {
    // The table, metatable, argument pushes and binding allocate outside the protected call.
    dieOutOfMemory();
  }
}

void CScriptObject::SetLuaObject(
  const LuaPlus::LuaObject& obj
)
{
  // The object's own bound state, not `GetActiveState()`. `GetActiveState` is a
  // different accessor that walks
  // `m_state->m_state->l_G->lstate->stateUserData`, so asking it first faulted
  // on exactly the unbound object this null test exists to reject -- which is
  // how an entity whose script factory returned nil turned into a crash inside
  // its own constructor.
  LuaPlus::LuaState* const state = obj.m_state;
  if (!state || obj.IsNil()) {
    return;
  }

  mLuaObj = obj;
  CScriptObject* objectSlot = this;
  LuaPlus::LuaObject created = CreateLuaScriptObject(state, &objectSlot);
  cObject = created;
  mLuaObj.SetObject("_c_object", cObject);
}

void CScriptObject::LogScriptWarning(
  CScriptObject* obj,
  const char* which,
  const char* message
)
{
  const char* where = "<deleted object>";
  fa::string description;
  if (obj) {
    description = obj->GetErrorDescription();
    where = description.c_str();
  }

  scfa::Warnf("Failed to run %s script in %s: %s", which ? which : "<unknown>", where, message ? message : "");
  if (IsSimThread()) {
    scfa::diag::NoteSimLuaError(
      message
    ); // Added in our engine implementation: SCFA_DUMP_ON_SIM_LUA_ERROR (default off)
  }
}

/**
 * See the declaration.
 */
bool CScriptObject::RunScriptBool(
  const char* const name,
  const LuaPlus::LuaObject& arg
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  const auto resolveWarningTarget = [&weakGuard]() -> CScriptObject* {
    return weakGuard.GetObjectPtr();
  };

  LuaPlus::LuaObject script;
  FindScript(&script, name);
  if (!script) {
    return false;
  }

  try {
    LuaPlus::LuaFunction<bool> callback(script);
    return callback(mLuaObj, arg);
  } catch (const std::exception& exception) {
    LogScriptWarning(resolveWarningTarget(), name ? name : "<unknown>", exception.what() ? exception.what() : "");
  } catch (...) {
    LogScriptWarning(resolveWarningTarget(), name ? name : "<unknown>", "unknown exception");
  }

  return false;
}

LuaPlus::LuaObject CScriptObject::FindScript(
  LuaPlus::LuaObject* dest,
  const char* name
)
{
  if (!dest) {
    return {};
  }

  *dest = LuaPlus::LuaObject{};

  LuaPlus::LuaState* state = mLuaObj.GetActiveState();
  if (!state) {
    return *dest;
  }

  lua_State* lstate = state->GetCState();
  const int stackTop = lua_gettop(lstate);

  mLuaObj.PushStack(lstate);
  lua_pushstring(lstate, name ? name : "");
  lua_gettable(lstate, -2);

  *dest = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, -1));
  lua_settop(lstate, stackTop);
  return *dest;
}

bool CScriptObject::RunScriptMultiRet(
  const char* funcName,
  scfa::core::FastVector<LuaPlus::LuaObject>& out,
  LuaPlus::LuaObject arg1,
  LuaPlus::LuaObject arg2,
  LuaPlus::LuaObject arg3,
  LuaPlus::LuaObject arg4,
  LuaPlus::LuaObject arg5
)
{
  out.Clear();

  LuaPlus::LuaState* state = mLuaObj.GetActiveState();
  if (!state) {
    return false;
  }

  lua_State* lstate = state->GetCState();
  const int stackTop = lua_gettop(lstate);

  mLuaObj.PushStack(lstate);
  const int tableIndex = lua_gettop(lstate);
  lua_pushstring(lstate, funcName ? funcName : "");
  lua_gettable(lstate, -2);
  if (lua_isnil(lstate, -1)) {
    lua_settop(lstate, stackTop);
    return false;
  }

  const int funcTop = lua_gettop(lstate);
  mLuaObj.PushStack(lstate);
  if (arg1.m_state) {
    arg1.PushStack(lstate);
  }
  if (arg2.m_state) {
    arg2.PushStack(lstate);
  }
  if (arg3.m_state) {
    arg3.PushStack(lstate);
  }
  if (arg4.m_state) {
    arg4.PushStack(lstate);
  }
  if (arg5.m_state) {
    arg5.PushStack(lstate);
  }

  const int nargs = lua_gettop(lstate) - funcTop;
  if (LuaCallProtected(lstate, nargs, LUA_MULTRET) != 0) {
    const LuaPlus::LuaStackObject err(state, -1);
    LogScriptWarning(this, funcName ? funcName : "<unknown>", err.GetString());
    out.Clear();
    lua_settop(lstate, stackTop);
    return false;
  }

  const int retCount = lua_gettop(lstate) - tableIndex;
  if (retCount > 0) {
    out.Reserve(static_cast<size_t>(retCount));
    for (int i = -retCount; i <= -1; ++i) {
      LuaPlus::LuaObject value{LuaPlus::LuaStackObject(state, i)};
      out.PushBack(value);
    }
  }

  lua_settop(lstate, stackTop);
  return true;
}

int CScriptObject::TaskTick()
{
  LuaPlus::LuaObject taskTickCallback;
  FindScript(&taskTickCallback, "TaskTick");
  if (!taskTickCallback) {
    return -1; // the task ends: 0 would run it again at once, without end
  }

  LuaPlus::LuaFunction<int> taskTick{taskTickCallback};
  return taskTick(mLuaObj);
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_IsDestroyedL`.
 */
int moho::cfunc_IsDestroyed(
  lua_State* const luaContext
)
{
  return cfunc_IsDestroyedL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global core-lane Lua binder for `IsDestroyed`.
 */
moho::CScrLuaInitForm* moho::func_IsDestroyed_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), kIsDestroyedName, &moho::cfunc_IsDestroyed, nullptr, "<global>", kIsDestroyedHelpText
  );
  return &binder;
}

/**
 * Returns whether one Lua `_c_object` payload is missing or already nulled.
 */
int moho::cfunc_IsDestroyedL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kIsDestroyedHelpText);

  const LuaPlus::LuaObject scriptObjectArg(LuaPlus::LuaStackObject(state, 1));
  CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(scriptObjectArg);
  const bool isDestroyed = (scriptObjectSlot == nullptr) || (*scriptObjectSlot == nullptr);
  lua_pushboolean(rawState, isDestroyed ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Startup thunk that forwards registration to `func_IsDestroyed_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_IsDestroyed_LuaFuncDef()
{
  return func_IsDestroyed_LuaFuncDef();
}

/**
 * Concatenates Lua args through `tostring`, applies print-control formatting,
 * and emits line fragments through the supplied sink.
 */
void moho::SCR_ConcatArgsAndCall(
  LuaPlus::LuaState* const state,
  const std::uint8_t delimiterControlCode,
  const ScrConcatArgsSink sink
)
{
  if (!state || !state->m_state || !sink) {
    return;
  }

  LuaPlus::LuaObject toStringObject = ResolveToStringGlobalCallable(state);
  LuaPlus::LuaFunction<LuaPlus::LuaObject> toStringCallable(toStringObject);

  lua_State* const rawState = state->m_state;
  const int argumentCount = lua_gettop(rawState);
  std::string lineBuffer;

  for (int argumentIndex = 1; argumentIndex <= argumentCount; ++argumentIndex) {
    if (argumentIndex != 1) {
      AppendConcatByteToLogLine(delimiterControlCode, lineBuffer, state, sink);
    }

    const char* argumentText = nullptr;
    std::string argumentTextStorage;
    if (lua_isstring(rawState, argumentIndex) != 0) {
      argumentText = lua_tostring(rawState, argumentIndex);
      if (!argumentText) {
        LuaPlus::LuaStackObject stackArgument(state, argumentIndex);
        LuaPlus::LuaStackObject::TypeError(&stackArgument, "string");
      }
    } else {
      LuaPlus::LuaStackObject stackArgument(state, argumentIndex);
      const LuaPlus::LuaObject argumentObject(stackArgument);
      const LuaPlus::LuaObject textObject = toStringCallable.Call_Object_Obj(argumentObject);
      argumentText = textObject.GetString();
      if (argumentText != nullptr) {
        argumentTextStorage.assign(argumentText);
        argumentText = argumentTextStorage.c_str();
      }
      if (!argumentText) {
        LuaPlus::LuaStackObject::TypeError(&stackArgument, "string");
      }
    }

    for (const std::uint8_t* cursor = reinterpret_cast<const std::uint8_t*>(argumentText); *cursor != '\0'; ++cursor) {
      AppendConcatByteToLogLine(*cursor, lineBuffer, state, sink);
    }
  }

  if (!lineBuffer.empty()) {
    sink(state, lineBuffer.c_str());
  }
}

/**
 * Unwraps raw Lua callback context and emits concatenated args to console.
 */
int moho::cfunc_printUser(
  lua_State* const luaContext
)
{
  SCR_ConcatArgsAndCall(ResolveBindingState(luaContext), '\t', &EmitConcatLineToConsole);
  return 0;
}

/**
 * Publishes the user-lane global Lua binder for `print`.
 */
moho::CScrLuaInitForm* moho::func_printUser_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), kPrintUserName, &moho::cfunc_printUser, nullptr, "<global>", kPrintUserHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and emits concatenated args to `scfa::Logf`.
 */
int moho::cfunc_LOG(
  lua_State* const luaContext
)
{
  SCR_ConcatArgsAndCall(ResolveBindingState(luaContext), 0u, &EmitConcatLineToLogf);
  return 0;
}

/**
 * Publishes the core-lane global Lua binder for `LOG`.
 */
moho::CScrLuaInitForm* moho::func_LOG_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), kLogName, &moho::cfunc_LOG, nullptr, "<global>", kLogHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and emits concatenated args to `scfa::Warnf`.
 */
int moho::cfunc_WARN(
  lua_State* const luaContext
)
{
  SCR_ConcatArgsAndCall(ResolveBindingState(luaContext), 0u, &EmitConcatLineToWarnf);
  return 0;
}

/**
 * Publishes the core-lane global Lua binder for `WARN`.
 */
moho::CScrLuaInitForm* moho::func_WARN_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), kWarnName, &moho::cfunc_WARN, nullptr, "<global>", kWarnHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and emits concatenated args to `scfa::Debugf`.
 */
int moho::cfunc_SPEW(
  lua_State* const luaContext
)
{
  SCR_ConcatArgsAndCall(ResolveBindingState(luaContext), 0u, &EmitConcatLineToDebugf);
  return 0;
}

/**
 * Publishes the core-lane global Lua binder for `SPEW`.
 */
moho::CScrLuaInitForm* moho::func_SPEW_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), kSpewName, &moho::cfunc_SPEW, nullptr, "<global>", kSpewHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_doscriptL`.
 */
int moho::cfunc_doscript(
  lua_State* const luaContext
)
{
  return cfunc_doscriptL(ResolveBindingState(luaContext));
}

/**
 * Publishes the core-lane global Lua binder for `doscript`.
 */
moho::CScrLuaInitForm* moho::func_doscript_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), kDoscriptName, &moho::cfunc_doscript, nullptr, "<global>", kDoscriptHelpText
  );
  return &binder;
}

/**
 * Validates `(script, [envTable])`, then dispatches to `func_LuaDoScript`.
 */
int moho::cfunc_doscriptL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  const int argumentCount = lua_gettop(rawState);
  if (argumentCount < 1 || argumentCount > 2) {
    LuaPlus::LuaState::Error(
      state, "%s\n  accepts %d to %d arguments, but received %d", kDoscriptHelpText, 1, 2, argumentCount
    );
  }

  lua_settop(rawState, 2);
  if (lua_isstring(rawState, 1) == 0) {
    LuaPlus::LuaStackObject scriptArgument(state, 1);
    LuaPlus::LuaStackObject::TypeError(&scriptArgument, "string");
  }

  const int environmentType = lua_type(rawState, 2);
  if (environmentType != LUA_TNIL && environmentType != LUA_TTABLE) {
    LuaPlus::LuaStackObject environmentArgument(state, 2);
    LuaPlus::LuaStackObject::TypeError(&environmentArgument, "table");
  }

  LuaPlus::LuaStackObject scriptArgument(state, 1);
  const char* const scriptPath = lua_tostring(rawState, 1);
  if (scriptPath == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&scriptArgument, "string");
  }

  LuaPlus::LuaObject environmentObject{};
  LuaPlus::LuaObject* environmentPtr = nullptr;
  if (environmentType == LUA_TTABLE) {
    environmentObject = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 2));
    environmentPtr = &environmentObject;
  }

  func_LuaDoScript(state, scriptPath, environmentPtr);
  return 0;
}

/**
 * Startup thunk that forwards registration to `func_printUser_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_printUser_LuaFuncDef()
{
  return func_printUser_LuaFuncDef();
}

/**
 * Startup thunk that forwards registration to `func_LOG_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_LOG_LuaFuncDef()
{
  return func_LOG_LuaFuncDef();
}

/**
 * Startup thunk that forwards registration to `func_WARN_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_WARN_LuaFuncDef()
{
  return func_WARN_LuaFuncDef();
}

/**
 * Startup thunk that forwards registration to `func_SPEW_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_SPEW_LuaFuncDef()
{
  return func_SPEW_LuaFuncDef();
}

/**
 * Startup thunk that forwards registration to `func_doscript_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_doscript_LuaFuncDef()
{
  return func_doscript_LuaFuncDef();
}

namespace
{
  /**
   * Runs this file's registration thunks at static-init time - each has its own
   * entry in the CRT initialiser array.
   *
   * Without this they were defined and never called, so the binders they build
   * never linked themselves into the "core" set and none of these functions
   * existed in any Lua state. That is why /lua/globalInit.lua could load and
   * still accomplish nothing: every `doscript` line in it called a nil, so
   * /lua/system/import.lua never ran and import() stayed the engine stub.
   */
  struct ScriptObjectLuaFunctionBootstrap
  {
    ScriptObjectLuaFunctionBootstrap()
    {
      (void)moho::register_IsDestroyed_LuaFuncDef();
      (void)moho::register_printUser_LuaFuncDef();
      (void)moho::register_LOG_LuaFuncDef();
      (void)moho::register_WARN_LuaFuncDef();
      (void)moho::register_SPEW_LuaFuncDef();
      (void)moho::register_doscript_LuaFuncDef();
    }
  };

  const ScriptObjectLuaFunctionBootstrap gScriptObjectLuaFunctionBootstrap{};
} // namespace

void CScriptObject::CallbackStr(
  const char* callback
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, callback);
  if (!script) {
    return;
  }

  LuaPlus::LuaState* state = mLuaObj.GetActiveState();
  if (!state) {
    return;
  }

  lua_State* lstate = state->GetCState();
  const int stackTop = lua_gettop(lstate);

  try {
    script.PushStack(lstate);
    mLuaObj.PushStack(lstate);

    lua_call(lstate, 1, 1);
    lua_settop(lstate, stackTop);
  } catch (const std::exception& ex) {
    lua_settop(lstate, stackTop);
    LogScriptWarning(weakGuard.GetObjectPtr(), callback ? callback : "<unknown>", ex.what());
  } catch (...) {
    lua_settop(lstate, stackTop);
    LogScriptWarning(weakGuard.GetObjectPtr(), callback ? callback : "<unknown>", "unknown exception");
  }
}

void CScriptObject::CallbackStr(
  const char* callback,
  const char** arg0
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, callback);
  if (!script) {
    return;
  }

  LuaPlus::LuaState* state = mLuaObj.GetActiveState();
  if (!state) {
    return;
  }

  lua_State* lstate = state->GetCState();
  const int stackTop = lua_gettop(lstate);

  try {
    script.PushStack(lstate);
    mLuaObj.PushStack(lstate);
    lua_pushstring(lstate, (arg0 && *arg0) ? *arg0 : nullptr);

    lua_call(lstate, 2, 1);
    lua_settop(lstate, stackTop);
  } catch (const std::exception& ex) {
    lua_settop(lstate, stackTop);
    LogScriptWarning(weakGuard.GetObjectPtr(), callback ? callback : "<unknown>", ex.what());
  } catch (...) {
    lua_settop(lstate, stackTop);
    LogScriptWarning(weakGuard.GetObjectPtr(), callback ? callback : "<unknown>", "unknown exception");
  }
}

void CScriptObject::CallbackStr(
  const char* callback,
  const char** arg0,
  const char** arg1
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, callback);
  if (!script) {
    return;
  }

  LuaPlus::LuaState* state = mLuaObj.GetActiveState();
  if (!state) {
    return;
  }

  lua_State* lstate = state->GetCState();
  const int stackTop = lua_gettop(lstate);

  try {
    script.PushStack(lstate);
    mLuaObj.PushStack(lstate);
    lua_pushstring(lstate, (arg0 && *arg0) ? *arg0 : nullptr);
    lua_pushstring(lstate, (arg1 && *arg1) ? *arg1 : nullptr);

    lua_call(lstate, 3, 1);
    lua_settop(lstate, stackTop);
  } catch (const std::exception& ex) {
    lua_settop(lstate, stackTop);
    LogScriptWarning(weakGuard.GetObjectPtr(), callback ? callback : "<unknown>", ex.what());
  } catch (...) {
    lua_settop(lstate, stackTop);
    LogScriptWarning(weakGuard.GetObjectPtr(), callback ? callback : "<unknown>", "unknown exception");
  }
}

void CScriptObject::CallbackInt(
  const char* callback,
  const int value
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, callback);
  if (!script) {
    return;
  }

  LuaPlus::LuaState* state = mLuaObj.GetActiveState();
  if (!state) {
    return;
  }

  lua_State* lstate = state->GetCState();
  const int stackTop = lua_gettop(lstate);

  try {
    script.PushStack(lstate);
    mLuaObj.PushStack(lstate);
    lua_pushnumber(lstate, static_cast<lua_Number>(value));

    lua_call(lstate, 2, 1);
    lua_settop(lstate, stackTop);
  } catch (const std::exception& ex) {
    lua_settop(lstate, stackTop);
    LogScriptWarning(weakGuard.GetObjectPtr(), callback ? callback : "<unknown>", ex.what());
  } catch (...) {
    lua_settop(lstate, stackTop);
    LogScriptWarning(weakGuard.GetObjectPtr(), callback ? callback : "<unknown>", "unknown exception");
  }
}

void CScriptObject::LuaPCall(
  const char* scriptName,
  const char* const* args,
  LuaPlus::LuaObject* obj
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  LuaPlus::LuaState* state = mLuaObj.GetActiveState();
  if (!state) {
    return;
  }

  lua_State* lstate = state->GetCState();
  const int stackTop = lua_gettop(lstate);

  try {
    script.PushStack(lstate);
    mLuaObj.PushStack(lstate);
    lua_pushstring(lstate, (args && *args) ? *args : nullptr);
    LuaPush(lstate, obj);

    lua_call(lstate, 3, 1);
    lua_settop(lstate, stackTop);
  } catch (const std::exception& ex) {
    lua_settop(lstate, stackTop);
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    lua_settop(lstate, stackTop);
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

void CScriptObject::RunScriptInt(
  const char* const scriptName,
  const int intValue
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, intValue);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

void CScriptObject::RunScriptUnit(
  const char* const scriptName,
  Unit* const unit
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, unit);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

bool CScriptObject::RunScriptBool(
  const char* const scriptName
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return false;
  }

  try {
    LuaPlus::LuaFunction<LuaPlus::LuaObject> fn{script};
    const LuaPlus::LuaObject result = fn(mLuaObj);
    return LuaValueToBool(result);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }

  return false;
}

/**
 * Reads `self[key]` as a number. A Lua error is caught (lua_RuntimeError), reported through LogScriptWarning, and the
 * value reads as 0 (continuation `xorps xmm0, xmm0`).
 */
float CScriptObject::GetLuaValue(
  const char* const key
) const
{
  try {
    lua_State* const lstate = mLuaObj.GetActiveState()->GetCState();
    const int stackTop = lua_gettop(lstate);
    const LuaPlus::LuaObject value = mLuaObj.GetByName(key);
    const_cast<LuaPlus::LuaObject&>(value).PushStack(lstate);
    const float out = static_cast<float>(lua_tonumber(lstate, -1));
    lua_settop(lstate, stackTop);
    return out;
  } catch (const lua_RuntimeError& error) {
    LogScriptWarning(const_cast<CScriptObject*>(this), key, error.what());
  }
  return 0.0f;
}

/**
 * Writes `self[key] = value`; a Lua error is caught (lua_RuntimeError) and
 * reported through LogScriptWarning.
 */
void CScriptObject::SetLuaValue(
  const char* const key,
  const float value
)
{
  try {
    (void)mLuaObj.GetActiveState();
    mLuaObj.SetNumber(key, value);
  } catch (const lua_RuntimeError& error) {
    LogScriptWarning(this, key, error.what());
  }
}

void CScriptObject::RunScriptWeakUnit(
  const char* const scriptName,
  const WeakPtr<Unit>& unitLink
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    const LuaPlus::LuaObject unitObject = ResolveUnitLuaObjectFromWeakLink(unitLink, mLuaObj);
    fn(mLuaObj, unitObject);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

void CScriptObject::RunScriptWeakEntity(
  const char* const scriptName,
  const WeakPtr<Entity>& entityLink
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    const LuaPlus::LuaObject entityObject = ResolveEntityLuaObjectFromWeakLink(entityLink, mLuaObj);
    fn(mLuaObj, entityObject);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

void CScriptObject::CallString(
  const char* const scriptName,
  const std::string& stringValue
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    std::string valueCopy = stringValue;
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, valueCopy);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

void CScriptObject::RunScriptStringNum3(
  const char* const scriptName,
  const char* const text,
  const float a,
  const float b,
  const float c
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, text ? text : "", a, b, c);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

namespace
{
  /**
   * A null unit is passed to Lua as `nil` rather than being skipped, so the
   * script always sees three arguments.
   */
  void CallLuaFunctionObjectStringUnit(
    const LuaPlus::LuaFunction<void>& fn,
    LuaPlus::LuaObject self,
    const char* const text,
    Unit* const unit
  )
  {
    lua_State* const state = fn.GetActiveCState();
    const LuaPlus::LuaStackTopGuard restoreTop(state);

    fn.PushStack(state);
    self.PushStack(state);
    lua_pushstring(state, text);
    if (unit != nullptr) {
      unit->mLuaObj.PushStack(state);
    } else {
      lua_pushnil(state);
    }

    lua_call(state, 3, 1);
  }
} // namespace

/**
 * Under the callback weak guard, resolves the named script and, when present,
 * calls it as `fn(self, text, unit)`.
 */
void CScriptObject::RunScriptStringUnit(
  const char* const scriptName,
  const char* const text,
  Unit* const unit
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    CallLuaFunctionObjectStringUnit(fn, mLuaObj, text ? text : "", unit);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

void CScriptObject::RunScriptEntity(
  const char* const scriptName,
  Entity* const entityArg
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    const LuaPlus::LuaObject entityObject = (entityArg != nullptr) ? entityArg->mLuaObj : MakeNilLuaObject(mLuaObj);
    fn(mLuaObj, entityObject);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

void CScriptObject::RunScriptNum2(
  const char* const scriptName,
  const float a,
  const float b
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, a, b);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

void CScriptObject::RunScriptWithBool(
  const char* const scriptName,
  const bool value
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, value);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

void CScriptObject::RunScriptObjectString(
  const char* const scriptName,
  const LuaPlus::LuaObject& objectArg,
  const char* const text
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, objectArg, text ? text : "");
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

void CScriptObject::RunScriptNum(
  const char* const scriptName,
  const float value
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, value);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

void CScriptObject::RunScriptStringNum(
  const char* const scriptName,
  const char* const text,
  const float value
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, text ? text : "", value);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

bool CScriptObject::RunScriptStringBool(
  const char* const scriptName,
  const std::string& value
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return false;
  }

  try {
    std::string valueCopy = value;
    LuaPlus::LuaFunction<LuaPlus::LuaObject> fn{script};
    const LuaPlus::LuaObject result = fn(mLuaObj, valueCopy);
    return LuaValueToBool(result);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }

  return false;
}

void CScriptObject::RunScriptIntObject(
  const char* const scriptName,
  const int intValue,
  const LuaPlus::LuaObject& objectArg
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, intValue, objectArg);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }
}

bool CScriptObject::RunScriptOnCharPressed(
  const int keyCode
)
{
  constexpr const char* kOnCharPressed = "OnCharPressed";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnCharPressed);
  if (!script) {
    return false;
  }

  try {
    LuaPlus::LuaFunction<LuaPlus::LuaObject> fn{script};
    const LuaPlus::LuaObject result = fn(mLuaObj, keyCode);
    return LuaValueToBool(result);
  } catch (const std::exception& ex) {
    LogOnCharPressedExceptionWarning(weakGuard, ex);
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnCharPressed, "unknown exception");
  }

  return false;
}

void CScriptObject::OnSpawnPreBuiltUnits()
{
  CallbackStr("OnSpawnPreBuiltUnits");
}

LuaPlus::LuaObject CScriptObject::RunScriptCreateWreckageProp(
  const float reclaimFraction
)
{
  constexpr const char* kCreateWreckageProp = "CreateWreckageProp";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kCreateWreckageProp);
  if (!script) {
    return {};
  }

  try {
    LuaPlus::LuaFunction<LuaPlus::LuaObject> fn{script};
    return fn(mLuaObj, reclaimFraction);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kCreateWreckageProp, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kCreateWreckageProp, "unknown exception");
  }

  return {};
}

void CScriptObject::RunScriptOnAdjacentTo(
  Unit* const sourceUnit,
  Unit* const adjacentUnit
)
{
  constexpr const char* kOnAdjacentTo = "OnAdjacentTo";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnAdjacentTo);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, sourceUnit, adjacentUnit);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnAdjacentTo, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnAdjacentTo, "unknown exception");
  }
}

LuaPlus::LuaObject CScriptObject::GetWeaponClass(
  const LuaPlus::LuaObject& weaponBlueprintClass
)
{
  constexpr const char* kGetWeaponClass = "GetWeaponClass";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kGetWeaponClass);
  if (!script) {
    return {};
  }

  try {
    LuaPlus::LuaFunction<LuaPlus::LuaObject> fn{script};
    return fn(mLuaObj, weaponBlueprintClass);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kGetWeaponClass, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kGetWeaponClass, "unknown exception");
  }

  return {};
}

bool CScriptObject::RunScriptUnitBool(
  const char* const scriptName,
  Unit* const unitArg
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, scriptName);
  if (!script) {
    return false;
  }

  try {
    LuaPlus::LuaFunction<LuaPlus::LuaObject> fn{script};
    const LuaPlus::LuaObject result = fn(mLuaObj, unitArg);
    return LuaValueToBool(result);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), scriptName ? scriptName : "<unknown>", "unknown exception");
  }

  return false;
}

void CScriptObject::LuaCall(
  const char* fileName,
  LuaPlus::LuaObject* obj
)
{
  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, fileName);
  if (!script) {
    return;
  }

  LuaPlus::LuaState* state = mLuaObj.GetActiveState();
  if (!state) {
    return;
  }

  lua_State* lstate = state->GetCState();
  const int stackTop = lua_gettop(lstate);

  try {
    script.PushStack(lstate);
    mLuaObj.PushStack(lstate);
    LuaPush(lstate, obj);

    lua_call(lstate, 2, 1);
    lua_settop(lstate, stackTop);
  } catch (const std::exception& ex) {
    lua_settop(lstate, stackTop);
    LogScriptWarning(weakGuard.GetObjectPtr(), fileName ? fileName : "<unknown>", ex.what());
  } catch (...) {
    lua_settop(lstate, stackTop);
    LogScriptWarning(weakGuard.GetObjectPtr(), fileName ? fileName : "<unknown>", "unknown exception");
  }
}

void CScriptObject::RunScriptUnitOnDamage(
  Unit* const sourceUnit,
  const int amount,
  const bool canTakeDamageFlag
)
{
  constexpr const char* kOnDamage = "OnDamage";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnDamage);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, sourceUnit, amount, canTakeDamageFlag, "Damage");
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnDamage, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnDamage, "unknown exception");
  }
}

/**
 * Invokes script callback `OnStopBuild(self, reason, unitObject)` when present.
 */
void CScriptObject::OnStopBuild(
  const WeakPtr<Unit>& unitLink,
  const std::string& reason
)
{
  constexpr const char* kOnStopBuild = "OnStopBuild";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnStopBuild);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    const LuaPlus::LuaObject unitObject = ResolveUnitLuaObjectFromWeakLink(unitLink, mLuaObj);
    // The unit goes second and the reason third, matching `OnStartBuild` just
    // below. `Call_ObjectStringWeakunit`'s name describes its own C++ parameter
    // order, then `self`, then the weak unit's Lua object (`mLuaObj`)
    // (`lua_pushnil` when the link is dead), and only then `lua_pushlstring`
    // for the reason, before `lua_call`.
    fn(mLuaObj, unitObject, reason);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnStopBuild, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnStopBuild, "unknown exception");
  }
}

/**
 * Invokes `OnStartBuild(self, focusUnit, buildAction)` callback when present.
 */
void CScriptObject::RunScriptOnStartBuild(
  Unit* const focusUnit,
  const std::string& buildAction
)
{
  constexpr const char* kOnStartBuild = "OnStartBuild";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnStartBuild);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, focusUnit, buildAction);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnStartBuild, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnStartBuild, "unknown exception");
  }
}

/**
 * Invokes `OnBuildProgress(self, sourceUnit, previousProgress, currentProgress)` callback when present.
 */
void CScriptObject::RunScriptOnBuildProgress(
  const WeakPtr<Unit>& sourceUnitLink,
  const float previousProgress,
  const float currentProgress
)
{
  constexpr const char* kOnBuildProgress = "OnBuildProgress";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnBuildProgress);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    const LuaPlus::LuaObject sourceUnitObject = ResolveUnitLuaObjectFromWeakLink(sourceUnitLink, mLuaObj);
    fn(mLuaObj, sourceUnitObject, previousProgress, currentProgress);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnBuildProgress, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnBuildProgress, "unknown exception");
  }
}

/**
 * Invokes `OnIntelChange(self, blip, intelSenseName, gained)` callback when present.
 */
void CScriptObject::RunScriptOnIntelChange(
  ReconBlip* const blip,
  const std::string& intelSenseName,
  const bool gained
)
{
  constexpr const char* kOnIntelChange = "OnIntelChange";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnIntelChange);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    // The blip must cross as its Lua object, exactly like every other entity
    // crossing into Lua. Pushing the raw `ReconBlip*` handed Lua a nil, so
    // every `OnIntelChange(self, blip, ...)` callback that dared touch the blip
    // (jammermanagerbraincomponent.lua's `blip:GetSource()`) died with "attempt
    // to call method 'GetSource' (a nil value)" - 200+ logged exceptions per
    // session, and the jammer reset logic never ran.
    const LuaPlus::LuaObject blipObject = blip->mLuaObj;
    fn(mLuaObj, blipObject, intelSenseName, gained);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnIntelChange, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnIntelChange, "unknown exception");
  }
}

/**
 * Invokes `OnGetDamageAbsorption(self, sourceEntity, amount, damageType)` and
 * returns the numeric script result (or 0.0 on failure/missing callback).
 */
float CScriptObject::RunScriptOnGetDamageAbsorption(
  const WeakPtr<Entity>& sourceLink,
  const float amount,
  const std::string& damageType
)
{
  constexpr const char* kOnGetDamageAbsorption = "OnGetDamageAbsorption";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnGetDamageAbsorption);
  if (!script) {
    return 0.0f;
  }

  try {
    WeakPtr<Entity> guardedSource{};
    guardedSource.ResetFromObject(sourceLink.GetObjectPtr());

    std::string damageTypeCopy = damageType;
    LuaPlus::LuaObject selfObject(mLuaObj);
    LuaPlus::LuaFunction<LuaPlus::LuaObject> fn{script};
    return CallObjectWeakEntityNumStringNum(fn, selfObject, amount, damageTypeCopy, guardedSource);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnGetDamageAbsorption, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnGetDamageAbsorption, "unknown exception");
  }

  return 0.0f;
}

/**
 * Invokes `OnDamage(self, amount, payload, damageType, sourceEntity)` callback.
 */
void CScriptObject::RunScriptEntityOnDamage(
  const WeakPtr<Entity>& sourceLink,
  const float amount,
  const LuaPlus::LuaObject& payload,
  const std::string& damageType
)
{
  constexpr const char* kOnDamage = "OnDamage";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnDamage);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<LuaPlus::LuaObject> fn{script};
    LuaPlus::LuaObject selfObject(mLuaObj);
    LuaPlus::LuaObject payloadObject(payload);
    std::string damageTypeCopy = damageType;
    WeakPtr<Entity> weakSource{};
    weakSource.ResetFromObject(sourceLink.GetObjectPtr());
    CallObjectNumObjectStringWeakEntity(fn, selfObject, amount, payloadObject, damageTypeCopy, weakSource);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnDamage, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnDamage, "unknown exception");
  }
}

/**
 * Invokes `OnCollision(self, otherObject, a, b, c, d)` callback when present.
 */
void CScriptObject::RunScriptOnCollision(
  Unit* const otherUnit,
  const float collisionParamA,
  const float collisionParamB,
  const float collisionParamC,
  const float collisionParamD
)
{
  constexpr const char* kOnCollision = "OnCollision";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnCollision);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, otherUnit, collisionParamA, collisionParamB, collisionParamC, collisionParamD);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnCollision, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnCollision, "unknown exception");
  }
}

/**
 * Invokes `OnBeingBuiltProgress(self, sourceUnit, progress, buildRate)` callback when present.
 */
void CScriptObject::RunScriptOnBeingBuiltProgress(
  Unit* const sourceUnit,
  const float progress,
  const float buildRate
)
{
  constexpr const char* kOnBeingBuiltProgress = "OnBeingBuiltProgress";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnBeingBuiltProgress);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, sourceUnit, progress, buildRate);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnBeingBuiltProgress, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnBeingBuiltProgress, "unknown exception");
  }
}

/**
 * Invokes `OnStartTransportBeamUp(self, transport, attachBone)` callback when present. The call helper pushes self, the
 * weak-linked unit's Lua object (nil when the link is dead) and then the bone number.
 */
void CScriptObject::StartTransportBeamUp(
  const WeakPtr<Unit>& sourceUnitLink,
  const int attachBone
)
{
  constexpr const char* kOnStartTransportBeamUp = "OnStartTransportBeamUp";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnStartTransportBeamUp);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    const LuaPlus::LuaObject sourceUnitObject = ResolveUnitLuaObjectFromWeakLink(sourceUnitLink, mLuaObj);
    fn(mLuaObj, sourceUnitObject, attachBone);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnStartTransportBeamUp, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnStartTransportBeamUp, "unknown exception");
  }
}

/**
 * Invokes `OnTeleportUnit(self, argA, argB, argC)` callback when present.
 */
void CScriptObject::RunScriptOnTeleportUnit(
  const LuaPlus::LuaObject& argA,
  const LuaPlus::LuaObject& argB,
  const LuaPlus::LuaObject& argC
)
{
  constexpr const char* kOnTeleportUnit = "OnTeleportUnit";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnTeleportUnit);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, argA, argB, argC);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnTeleportUnit, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnTeleportUnit, "unknown exception");
  }
}

/**
 * Invokes `OnKilled(self, sourceEntity, reason, value)` callback for unit-owned scripts.
 */
void CScriptObject::RunScriptUnitOnKilled(
  Entity* const sourceEntity,
  const char* const reason,
  const float value
)
{
  constexpr const char* kOnKilled = "OnKilled";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnKilled);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, sourceEntity, reason, value);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnKilled, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnKilled, "unknown exception");
  }
}

/**
 * Invokes `OnTerrainTypeChange(self, oldTerrain, newTerrain)` callback when present.
 */
void CScriptObject::RunScriptOnTerrainTypeChange(
  const LuaPlus::LuaObject& oldTerrain,
  const LuaPlus::LuaObject& newTerrain
)
{
  constexpr const char* kOnTerrainTypeChange = "OnTerrainTypeChange";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnTerrainTypeChange);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    fn(mLuaObj, oldTerrain, newTerrain);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnTerrainTypeChange, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnTerrainTypeChange, "unknown exception");
  }
}

/**
 * Invokes `OnStopBeingBuilt(self, sourceUnit, layerName)` callback when present.
 */
void CScriptObject::RunScriptOnStopBeingBuilt(
  const WeakPtr<Unit>& sourceUnitLink,
  const char* const layerName
)
{
  constexpr const char* kOnStopBeingBuilt = "OnStopBeingBuilt";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnStopBeingBuilt);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    const LuaPlus::LuaObject sourceUnitObject = ResolveUnitLuaObjectFromWeakLink(sourceUnitLink, mLuaObj);
    fn(mLuaObj, sourceUnitObject, layerName ? layerName : "");
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnStopBeingBuilt, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnStopBeingBuilt, "unknown exception");
  }
}

/**
 * Invokes `OnCollisionCheckWeapon(self, weapon)` and returns Lua-bool result.
 */
bool CScriptObject::RunScriptOnCollisionCheckWeapon(
  UnitWeapon* const weapon
)
{
  constexpr const char* kOnCollisionCheckWeapon = "OnCollisionCheckWeapon";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnCollisionCheckWeapon);
  if (!script) {
    return false;
  }

  try {
    LuaPlus::LuaFunction<LuaPlus::LuaObject> fn{script};
    const LuaPlus::LuaObject result = fn(mLuaObj, weapon);
    return LuaValueToBool(result);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnCollisionCheckWeapon, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnCollisionCheckWeapon, "unknown exception");
  }

  return false;
}

/**
 * Invokes `OnKilled(self, instigator, reason, value)` for a prop's script.
 */
void CScriptObject::RunScriptPropOnKilled(
  Entity* const instigator,
  const char* const reason,
  const float value
)
{
  constexpr const char* kOnKilled = "OnKilled";

  const WeakPtr<CScriptObject> weakGuard(this);

  LuaPlus::LuaObject script;
  FindScript(&script, kOnKilled);
  if (!script) {
    return;
  }

  try {
    LuaPlus::LuaFunction<void> fn{script};
    const LuaPlus::LuaObject instigatorObject =
      (instigator != nullptr) ? instigator->mLuaObj : MakeNilLuaObject(mLuaObj);
    fn(mLuaObj, instigatorObject, reason, value);
  } catch (const std::exception& ex) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnKilled, ex.what());
  } catch (...) {
    LogScriptWarning(weakGuard.GetObjectPtr(), kOnKilled, "unknown exception");
  }
}

void CScriptObject::RunScriptObj(
  LuaPlus::LuaObject& out,
  const char* name
)
{
  out = LuaPlus::LuaObject{};

  scfa::core::FastVector<LuaPlus::LuaObject> returns;
  if (!RunScriptMultiRet(
        name,
        returns,
        LuaPlus::LuaObject{},
        LuaPlus::LuaObject{},
        LuaPlus::LuaObject{},
        LuaPlus::LuaObject{},
        LuaPlus::LuaObject{}
      )) {
    return;
  }

  if (!returns.Empty()) {
    out = returns[0];
  }
}

namespace moho
{
  struct CScriptObjectSerializer : scfa::SerSaveLoadHelper<CScriptObject>
  {};
} // namespace moho

namespace
{
  moho::CScriptObjectSerializer gCScriptObjectSerializer;
} // namespace

namespace moho
{
  /**
   * Added in our engine implementation: the Lua-to-engine object lookups
   * (`SCR_ScriptObjectSlot`) read `_c_object` straight from the table slot, and `REF_UpcastPtr`
   * keeps each thread's answers per pair of types. Live; the same object comes back, and
   * nothing is allocated in Lua either way.
   */
  bool lua_FastBindings = true;
  TConVar<bool> gTConVar_lua_FastBindings(
    "lua_FastBindings",
    "Find the engine object behind a Lua object without temporary Lua references, and remember type casts (same "
    "results).",
    &lua_FastBindings
  );

  struct LuaFastBindingsUpcastLink
  {
    LuaFastBindingsUpcastLink() noexcept
    {
      scfa::REF_UpcastCacheEnabled = &lua_FastBindings;
    }
  };
  const LuaFastBindingsUpcastLink gLuaFastBindingsUpcastLink;

  /**
   * Added in our engine implementation: a state or enum name an engine call parses from Lua (`IsUnitState`,
   * `SCR_GetEnum`) comes from each thread's memo of recent names instead of a scan of every option. Live; same value.
   */
  bool lua_FastEnumNames = true;
  TConVar<bool> gTConVar_lua_FastEnumNames(
    "lua_FastEnumNames",
    "Remember the value each enum name parsed to, per thread (same values).",
    &lua_FastEnumNames
  );

  struct LuaFastEnumNamesLink
  {
    LuaFastEnumNamesLink() noexcept
    {
      scfa::REF_EnumNameCacheEnabled = &lua_FastEnumNames;
    }
  };
  const LuaFastEnumNamesLink gLuaFastEnumNamesLink;
} // namespace moho

namespace
{
  /**
   * Every engine call from a script gets its units, props, weapons, navigators and attackers here, so one call covers
   * them (sim_UnitTicksAhead). What has a lookup of its own (economy events, categories, sounds) changes no such tick.
   */
  [[nodiscard]] moho::CScriptObject** HandedToScript(
    moho::CScriptObject** const slot
  ) noexcept
  {
    moho::UNIT_NoteScriptObject(slot);
    return slot;
  }
} // namespace

moho::CScriptObject** moho::SCR_ScriptObjectSlot(
  const LuaPlus::LuaObject& object
)
{
  if (lua_FastBindings) {
    // The steps below without their LuaObject copies: a table's `_c_object` slot by the same raw
    // read, then the userdata's ref. Light userdata takes the steps below, which raise on it.
    const auto* payloadValue = &object.m_object;
    if (payloadValue->tt == LUA_TTABLE) {
      if (object.GetActiveState() == nullptr) {
        return nullptr;
      }
      payloadValue = object.RawSlotByName("_c_object");
      if (payloadValue == nullptr) {
        return nullptr;
      }
    }
    // An unbound object's own userdata takes the steps below too (GetUserData checks the state).
    if (payloadValue->tt == LUA_TUSERDATA && (payloadValue != &object.m_object || object.m_state != nullptr)) {
      auto* const userdata = static_cast<Udata*>(payloadValue->value.p);
      scfa::RRef userDataRef{};
      userDataRef.mObj = userdata->Payload();
      userDataRef.mType = userdata->type;
      if (!userDataRef.mObj) {
        return nullptr;
      }
      const scfa::RRef upcast = scfa::REF_UpcastPtr(userDataRef, CScriptObject::GetPointerType());
      return HandedToScript(static_cast<CScriptObject**>(upcast.mObj));
    }
    if (payloadValue->tt != LUA_TLIGHTUSERDATA && payloadValue->tt != LUA_TUSERDATA) {
      return nullptr;
    }
  }

  LuaPlus::LuaObject payload(object);
  if (payload.IsTable()) {
    payload = moho::SCR_GetLuaTableField(payload.GetActiveState(), payload, "_c_object");
  }

  if (!payload.IsUserData()) {
    return nullptr;
  }

  const scfa::RRef userDataRef = moho::SCR_UserDataRef(payload);
  if (!userDataRef.mObj) {
    return nullptr;
  }

  const scfa::RRef upcast = scfa::REF_UpcastPtr(userDataRef, CScriptObject::GetPointerType());
  return HandedToScript(static_cast<CScriptObject**>(upcast.mObj));
}
