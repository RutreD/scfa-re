// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/NonCopyable.h"
#include "lua/LuaCallGate.h"
#include "lua/LuaObject.h"
#include "moho/containers/TDatList.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/misc/WeakObject.h"
#include "platform/Platform.h"
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>

namespace moho
{
  template <class T>
  struct WeakPtr;

  class CScrLuaInitForm;
  class Entity;
  class Prop;
  class ReconBlip;
  class Unit;
  class UnitWeapon;

  class MOHO_EMPTY_BASES CScriptObject :
    public scfa::RObject,
    public WeakObject,
    public scfa::NonCopyable,
    public InstanceCounter<CScriptObject>
  {
  protected:
    /**
     * Initializes base CScriptObject storage without binding a Lua object yet.
     */
    CScriptObject();

    /**
     * Initializes base storage and immediately binds script-side Lua object metadata.
     */
    CScriptObject(
      const LuaPlus::LuaObject& metaOrFactory,
      const LuaPlus::LuaObject& arg1,
      const LuaPlus::LuaObject& arg2,
      const LuaPlus::LuaObject& arg3
    );

  public:
    static scfa::RType* sType;
    static scfa::RType* sPointerType;

    [[nodiscard]]
    static scfa::RType* StaticGetClass();

    [[nodiscard]]
    virtual scfa::RType* GetClass() const = 0;

    virtual scfa::RRef GetDerivedObjectRef() = 0;

    virtual ~CScriptObject();

    virtual fa::string GetErrorDescription();

    void CreateLuaObject(
      const LuaPlus::LuaObject&,
      const LuaPlus::LuaObject&,
      const LuaPlus::LuaObject&,
      const LuaPlus::LuaObject&
    );

    void SetLuaObject(const LuaPlus::LuaObject& obj);

    static void LogScriptWarning(CScriptObject*, const char*, const char*);

    LuaPlus::LuaObject FindScript(LuaPlus::LuaObject* dest, const char* name);

    /**
     * Invokes one script callback as `(self, arg)` through `LuaFunction<bool>` and answers what it returned. A callback
     * this object does not define answers `false`.
     */
    bool RunScriptBool(const char* name, const LuaPlus::LuaObject& arg);

    bool RunScriptMultiRet(
      const char* funcName,
      scfa::core::FastVector<LuaPlus::LuaObject>& out,
      LuaPlus::LuaObject arg1,
      LuaPlus::LuaObject arg2,
      LuaPlus::LuaObject arg3,
      LuaPlus::LuaObject arg4,
      LuaPlus::LuaObject arg5
    );

    /**
     * Calls script callback `TaskTick(self)` and returns integer result.
     */
    [[nodiscard]]
    int TaskTick();

    /**
     * Lazily resolves and caches reflected pointer type descriptor for `CScriptObject*`.
     */
    [[nodiscard]] static scfa::RType* GetPointerType();

    /**
     * Loads `cObject` and `mLuaObj` lanes from archive using LuaObject reflected type.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves `cObject` and `mLuaObj` lanes into archive using LuaObject reflected type.
     */
    void MemberSerialize(scfa::WriteArchive* archive);

    /**
     * @param callback
     */
    void CallbackStr(const char* callback);

    /**
     * @param callback
     * @param arg0
     */
    void CallbackStr(const char* callback, const char** arg0);

    /**
     * @param callback
     * @param arg0
     * @param arg1
     */
    void CallbackStr(const char* callback, const char** arg0, const char** arg1);

    /**
     * Calls script callback with a single integer argument.
     */
    void CallbackInt(const char* callback, int value);

    /**
     * The whole lookup-and-call runs inside a weak-link guard, installed before `FindScript`, so a callback that
     * destroys this object is observable to the weak-pointer machinery instead of leaving a dangling link.
     */
    template <class... Ts>
    LuaPlus::LuaObject RunScript(
      const char* name,
      Ts... args
    )
    {
      const WeakPtr<CScriptObject> weakGuard(this);

      LuaPlus::LuaObject script;
      FindScript(&script, name);
      if (!script) {
        return {};
      }

      try {
        const LuaPlus::LuaObject self(mLuaObj);
        LuaPlus::LuaFunction<LuaPlus::LuaObject> fn{script};
        return fn(self, args...);
      } catch (const std::exception& ex) {
        LogScriptWarning(weakGuard.GetObjectPtr(), name ? name : "<unknown>", ex.what());
      } catch (...) {
        LogScriptWarning(weakGuard.GetObjectPtr(), name ? name : "<unknown>", "unknown exception");
      }
      return {};
    }

    /**
     * Added in our engine implementation: whether `RunScript(name)` would change nothing (`LUA_MethodDoesNothing`).
     */
    [[nodiscard]] bool ScriptDoesNothing(
      const char* const name
    ) const
    {
      return LUA_MethodDoesNothing(mLuaObj, name);
    }

    /**
     * @param scriptName
     * @param args
     * @param obj
     */
    void LuaPCall(const char* scriptName, const char* const* args, LuaPlus::LuaObject* obj);

    /**
     * Invokes one script callback with `(self, intValue)` when present.
     */
    void RunScriptInt(const char* scriptName, int intValue);

    /**
     * Invokes one script callback with `(self, unit)` when present.
     */
    void RunScriptUnit(const char* scriptName, Unit* unit);

    /**
     * Invokes one script callback with `(self)` and returns Lua bool result.
     */
    [[nodiscard]] bool RunScriptBool(const char* scriptName);

    /**
     * Reads one numeric field from the script object table by key.
     */
    [[nodiscard]] float GetLuaValue(const char* key) const;

    /**
     * Writes one numeric field into the script object table by key.
     */
    void SetLuaValue(const char* key, float value);

    /**
     * Invokes one script callback with `(self, weakUnitValue)` when present.
     */
    void RunScriptWeakUnit(const char* scriptName, const WeakPtr<Unit>& unitLink);

    /**
     * Invokes one script callback with `(self, weakEntityValue)` when present.
     */
    void RunScriptWeakEntity(const char* scriptName, const WeakPtr<Entity>& entityLink);

    /**
     * Invokes one script callback with `(self, stringValue)` when present.
     */
    void CallString(const char* scriptName, const std::string& stringValue);

    /**
     * Invokes one script callback with `(self, text, a, b, c)` when present.
     */
    void RunScriptStringNum3(const char* scriptName, const char* text, float a, float b, float c);

    /**
     * Invokes one script callback with `(self, text, unit)` when present.
     * Used by `Sim::TransferUnit` to fire `OnTransportAttach(bone, storedUnit)`.
     */
    void RunScriptStringUnit(const char* scriptName, const char* text, Unit* unit);

    /**
     * Invokes one script callback with `(self, entity)` when present.
     */
    void RunScriptEntity(const char* scriptName, Entity* entityArg);

    /**
     * Invokes one script callback with `(self, a, b)` when present.
     */
    void RunScriptNum2(const char* scriptName, float a, float b);

    /**
     * Invokes one script callback with `(self, value)` when present.
     */
    void RunScriptWithBool(const char* scriptName, bool value);

    /**
     * Invokes one script callback with `(self, obj, text)` when present.
     */
    void RunScriptObjectString(const char* scriptName, const LuaPlus::LuaObject& objectArg, const char* text);

    /**
     * Invokes one script callback with `(self, number)` when present.
     */
    void RunScriptNum(const char* scriptName, float value);

    /**
     * Invokes one script callback with `(self, text, number)` when present.
     */
    void RunScriptStringNum(const char* scriptName, const char* text, float value);

    /**
     * Invokes one script callback with `(self, text)` and returns Lua bool result.
     */
    [[nodiscard]] bool RunScriptStringBool(const char* scriptName, const std::string& value);

    /**
     * Invokes one script callback with `(self, intValue, objectArg)` when present.
     */
    void RunScriptIntObject(const char* scriptName, int intValue, const LuaPlus::LuaObject& objectArg);

    /**
     * Invokes `OnCharPressed(self, keyCode)` callback and returns Lua bool result.
     */
    [[nodiscard]] bool RunScriptOnCharPressed(int keyCode);

    /**
     * Invokes `OnSpawnPreBuiltUnits(self)` callback when present.
     */
    void OnSpawnPreBuiltUnits();

    /**
     * Invokes `CreateWreckageProp(self, reclaimFraction)` and returns created Lua object.
     */
    [[nodiscard]] LuaPlus::LuaObject RunScriptCreateWreckageProp(float reclaimFraction);

    /**
     * Invokes `OnAdjacentTo(self, sourceUnit, adjacentUnit)` callback when present.
     */
    void RunScriptOnAdjacentTo(Unit* sourceUnit, Unit* adjacentUnit);

    /**
     * Invokes `GetWeaponClass(self, weaponBlueprintClass)` callback and returns Lua object result.
     */
    [[nodiscard]] LuaPlus::LuaObject GetWeaponClass(const LuaPlus::LuaObject& weaponBlueprintClass);

    /**
     * Executes one script callback with a `Unit*` argument and returns bool result.
     */
    [[nodiscard]]
    bool RunScriptUnitBool(const char* scriptName, Unit* unitArg);

    /**
     * @param fileName
     * @param obj
     */
    void LuaCall(const char* fileName, LuaPlus::LuaObject* obj);

    /**
     * Invokes `OnDamage(unit, amount, canTakeDamage, "Damage")` on this script object.
     */
    void RunScriptUnitOnDamage(Unit* sourceUnit, int amount, bool canTakeDamageFlag);

    /**
     * Invokes script callback `OnStopBuild(self, reason, unitObject)` when present.
     */
    void OnStopBuild(const WeakPtr<Unit>& unitLink, const std::string& reason);

    /**
     * Invokes script callback `OnStartBuild(self, focusUnit, buildAction)` when present.
     */
    void RunScriptOnStartBuild(Unit* focusUnit, const std::string& buildAction);

    /**
     * Invokes `OnBuildProgress(self, sourceUnit, previousProgress, currentProgress)` when present.
     */
    void RunScriptOnBuildProgress(const WeakPtr<Unit>& sourceUnitLink, float previousProgress, float currentProgress);

    /**
     * Invokes script callback `OnIntelChange(self, blip, intelSenseName, gained)` when present.
     */
    void RunScriptOnIntelChange(ReconBlip* blip, const std::string& intelSenseName, bool gained);

    /**
     * Invokes `OnGetDamageAbsorption(self, sourceEntity, amount, damageType)` and
     * returns the numeric absorption contribution from script.
     */
    [[nodiscard]]
    float
    RunScriptOnGetDamageAbsorption(const WeakPtr<Entity>& sourceLink, float amount, const std::string& damageType);

    /**
     * Invokes `OnDamage(self, amount, payload, damageType, sourceEntity)` callback.
     */
    void RunScriptEntityOnDamage(
      const WeakPtr<Entity>& sourceLink,
      float amount,
      const LuaPlus::LuaObject& payload,
      const std::string& damageType
    );

    /**
     * Invokes `OnCollision(self, other, a, b, c, d)` callback when present. `other` is the colliding unit, handed to
     * `LuaFunction` the same way `RunScriptOnBeingBuiltProgress` hands it `sourceUnit`.
     */
    void RunScriptOnCollision(
      Unit* otherUnit,
      float collisionParamA,
      float collisionParamB,
      float collisionParamC,
      float collisionParamD
    );

    /**
     * Invokes `OnBeingBuiltProgress(self, sourceUnit, progress, buildRate)` callback when present.
     */
    void RunScriptOnBeingBuiltProgress(Unit* sourceUnit, float progress, float buildRate);

    /**
     * Invokes `OnStartTransportBeamUp(self, sourceUnit, attachBone)` callback when present.
     */
    void StartTransportBeamUp(const WeakPtr<Unit>& sourceUnitLink, int attachBone);

    /**
     * Invokes `OnTeleportUnit(self, argA, argB, argC)` callback when present.
     */
    void RunScriptOnTeleportUnit(
      const LuaPlus::LuaObject& argA,
      const LuaPlus::LuaObject& argB,
      const LuaPlus::LuaObject& argC
    );

    /**
     * Invokes `OnKilled(self, sourceEntity, reason, value)` callback for unit-owned scripts.
     */
    void RunScriptUnitOnKilled(Entity* sourceEntity, const char* reason, float value);

    /**
     * Invokes `OnTerrainTypeChange(self, oldTerrain, newTerrain)` callback when present.
     */
    void RunScriptOnTerrainTypeChange(const LuaPlus::LuaObject& oldTerrain, const LuaPlus::LuaObject& newTerrain);

    /**
     * Invokes `OnStopBeingBuilt(self, sourceUnit, layerName)` callback when present.
     */
    void RunScriptOnStopBeingBuilt(const WeakPtr<Unit>& sourceUnitLink, const char* layerName);

    /**
     * Invokes `OnCollisionCheckWeapon(self, weapon)` and returns Lua-bool result.
     */
    [[nodiscard]] bool RunScriptOnCollisionCheckWeapon(UnitWeapon* weapon);

    /**
     * Invokes `OnKilled(self, instigator, reason, value)` for a prop's script;
     * the instigator rides along as its script object, or nil.
     */
    void RunScriptPropOnKilled(Entity* instigator, const char* reason, float value);

    /**
     * @param out
     * @param name
     */
    void RunScriptObj(LuaPlus::LuaObject& out, const char* name);

  public:
    LuaPlus::LuaObject cObject;
    LuaPlus::LuaObject mLuaObj;
  };

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_IsDestroyedL`.
   */
  int cfunc_IsDestroyed(lua_State* luaContext);

  /**
   * Publishes the global core-lane Lua binder for `IsDestroyed`.
   */
  CScrLuaInitForm* func_IsDestroyed_LuaFuncDef();

  /**
   * Returns whether one Lua `_c_object` payload is missing or already nulled.
   */
  int cfunc_IsDestroyedL(LuaPlus::LuaState* state);

  /**
   * Startup thunk that forwards registration to `func_IsDestroyed_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IsDestroyed_LuaFuncDef();

  using ScrConcatArgsSink = void(__cdecl*)(LuaPlus::LuaState* state, const char* text);

  /**
   * Concatenates Lua args through `tostring`, applies control-code formatting,
   * and emits split lines through a sink callback.
   */
  void SCR_ConcatArgsAndCall(LuaPlus::LuaState* state, std::uint8_t delimiterControlCode, ScrConcatArgsSink sink);

  /**
   * Unwraps raw Lua callback context and forwards to the global `print` sink.
   */
  int cfunc_printUser(lua_State* luaContext);

  /**
   * Publishes the user-lane global Lua binder for `print`.
   */
  CScrLuaInitForm* func_printUser_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `LOG`.
   */
  int cfunc_LOG(lua_State* luaContext);

  /**
   * Publishes the core-lane global Lua binder for `LOG`.
   */
  CScrLuaInitForm* func_LOG_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `WARN`.
   */
  int cfunc_WARN(lua_State* luaContext);

  /**
   * Publishes the core-lane global Lua binder for `WARN`.
   */
  CScrLuaInitForm* func_WARN_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `SPEW`.
   */
  int cfunc_SPEW(lua_State* luaContext);

  /**
   * Publishes the core-lane global Lua binder for `SPEW`.
   */
  CScrLuaInitForm* func_SPEW_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_doscriptL`.
   */
  int cfunc_doscript(lua_State* luaContext);

  /**
   * Publishes the core-lane global Lua binder for `doscript`.
   */
  CScrLuaInitForm* func_doscript_LuaFuncDef();

  /**
   * Validates `doscript(script, [env])` args and dispatches to `func_LuaDoScript`.
   */
  int cfunc_doscriptL(LuaPlus::LuaState* state);

  /**
   * Startup thunk that forwards registration to `func_printUser_LuaFuncDef`.
   */
  CScrLuaInitForm* register_printUser_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_LOG_LuaFuncDef`.
   */
  CScrLuaInitForm* register_LOG_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_WARN_LuaFuncDef`.
   */
  CScrLuaInitForm* register_WARN_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_SPEW_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SPEW_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_doscript_LuaFuncDef`.
   */
  CScrLuaInitForm* register_doscript_LuaFuncDef();

  /**
   * Added in our engine implementation: the `CScriptObject*` slot of a Lua object, or of its `_c_object` field when it
   * is a table; null when it holds none.
   */
  [[nodiscard]] CScriptObject** SCR_ScriptObjectSlot(const LuaPlus::LuaObject& object);
} // namespace moho
