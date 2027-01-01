// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/SCR_FromLua.h"
#include "moho/unit/core/UnitAttributes.h"
#include "moho/unit/core/UserUnitPrivate.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/sim/PlannedFactoryProxy.h"

namespace
{

  constexpr const char* kLuaExpectedArgsRangeWarning = "%s\n  accepts %d to %d arguments, but received %d";
  constexpr const char* kUserUnitCanAttackTargetName = "CanAttackTarget";
  constexpr const char* kUserUnitCanAttackTargetHelpText = "UserUnit:CanAttackTarget(target, rangeCheck)";
  constexpr const char* kUserUnitGetFootPrintSizeName = "GetFootPrintSize";
  constexpr const char* kUserUnitGetFootPrintSizeHelpText = "UserUnit:GetFootPrintSize()";
  constexpr const char* kUserUnitGetUnitIdName = "GetUnitId";
  constexpr const char* kUserUnitGetUnitIdHelpText = "UserUnit:GetUnitId()";
  constexpr const char* kUserUnitGetBlueprintName = "GetBlueprint";
  constexpr const char* kUserUnitGetBlueprintHelpText = "blueprint = UserUnit:GetBlueprint()";
  constexpr const char* kUserUnitIsAutoModeName = "IsAutoMode";
  constexpr const char* kUserUnitIsAutoModeHelpText = "bool = UserUnit:IsAutoMode()";
  constexpr const char* kUserUnitIsAutoSurfaceModeName = "IsAutoSurfaceMode";
  constexpr const char* kUserUnitIsAutoSurfaceModeHelpText = "bool = UserUnit:IsAutoSurfaceMode()";
  constexpr const char* kUserUnitIsRepeatQueueName = "IsRepeatQueue";
  constexpr const char* kUserUnitIsRepeatQueueHelpText = "bool = UserUnit:IsRepeatQueue()";
  constexpr const char* kUserUnitIsInCategoryName = "IsInCategory";
  constexpr const char* kUserUnitLuaClassName = "UserUnit";
  constexpr const char* kUserUnitIsInCategoryHelpText = "bool = UserUnit:IsInCategory(category)";
  constexpr const char* kUserUnitProcessInfoName = "ProcessInfo";
  constexpr const char* kUserUnitProcessInfoHelpText = "UserUnit:ProcessInfoPair()";
  constexpr const char* kUserUnitGetEntityIdName = "GetEntityId";
  constexpr const char* kUserUnitGetEntityIdHelpText = "Entity:GetEntityId()";
  constexpr const char* kUserUnitHasUnloadCommandQueuedUpName = "HasUnloadCommandQueuedUp";
  constexpr const char* kUserUnitHasUnloadCommandQueuedUpHelpText =
    "See if this unit already has an unload from transport queued up";
  constexpr const char* kUserUnitSetCustomNameName = "SetCustomName";
  constexpr const char* kUserUnitSetCustomNameHelpText = "SetCustomName(string) -- Set a custom name for the unit";
  constexpr const char* kUserUnitSetCustomNameInfoKey = "CustomName";
  constexpr const char* kUserUnitAddSelectionSetName = "AddSelectionSet";
  constexpr const char* kUserUnitAddSelectionSetHelpText =
    "AddSelectionSet(string) -- add a selection set name to a unit";
  constexpr const char* kUserUnitRemoveSelectionSetName = "RemoveSelectionSet";
  constexpr const char* kUserUnitRemoveSelectionSetHelpText =
    "RemoveSelectionSet(string) -- remove a selection set name from a unit";
  constexpr const char* kUserUnitGetSelectionSetsName = "GetSelectionSets";
  constexpr const char* kUserUnitGetSelectionSetsHelpText =
    "table GetSelectionSets() -- get table of all selection sets unit belongs to";
  constexpr const char* kUserUnitGetHealthName = "GetHealth";
  constexpr const char* kUserUnitGetHealthHelpText = "GetHealth() -- return current health";
  constexpr const char* kUserUnitGetMaxHealthName = "GetMaxHealth";
  constexpr const char* kUserUnitGetMaxHealthHelpText = "GetMaxHealth() -- return max health";
  constexpr const char* kUserUnitGetBuildRateName = "GetBuildRate";
  constexpr const char* kUserUnitGetBuildRateHelpText = "GetBuildRate() -- return current unit build rate";
  constexpr const char* kUserUnitIsOverchargePausedName = "IsOverchargePaused";
  constexpr const char* kUserUnitIsOverchargePausedHelpText =
    "IsOverchargePaused() -- return current overcharge paused status";
  constexpr const char* kUserUnitIsDeadName = "IsDead";
  constexpr const char* kUserUnitIsDeadHelpText = "IsDead() -- return true if the unit has been destroyed";
  constexpr const char* kUserUnitGetFuelRatioName = "GetFuelRatio";
  constexpr const char* kUserUnitGetFuelRatioHelpText = "GetFuelRatio()";
  constexpr const char* kUserUnitGetShieldRatioName = "GetShieldRatio";
  constexpr const char* kUserUnitGetShieldRatioHelpText = "GetShieldRatio()";
  constexpr const char* kUserUnitGetWorkProgressName = "GetWorkProgress";
  constexpr const char* kUserUnitGetWorkProgressHelpText = "GetWorkProgress()";
  constexpr const char* kUserUnitGetStatName = "GetStat";
  constexpr const char* kUserUnitGetStatHelpText = "GetStat(Name[,defaultVal])";
  constexpr const char* kUserUnitIsStunnedName = "IsStunned";
  constexpr const char* kUserUnitIsStunnedHelpText = "flag = UserUnit:IsStunned()";
  constexpr const char* kUserUnitGetCustomNameName = "GetCustomName";
  constexpr const char* kUserUnitGetCustomNameHelpText =
    "string GetCustomName() -- get the current custom name, nil if none";
  constexpr const char* kUserUnitHasSelectionSetName = "HasSelectionSet";
  constexpr const char* kUserUnitHasSelectionSetHelpText =
    "bool HasSelectionSet(string) -- see if a unit belongs to a given selection set";
  constexpr const char* kUserUnitIsIdleName = "IsIdle";
  constexpr const char* kUserUnitIsIdleHelpText = "IsIdle() -- return true if the unit is idle";
  constexpr const char* kUserUnitGetFocusName = "GetFocus";
  constexpr const char* kUserUnitGetFocusHelpText =
    "GetFocus() -- returns the unit this unit is currently focused on, or nil";
  constexpr const char* kUserUnitGetGuardedEntityName = "GetGuardedEntity";
  constexpr const char* kUserUnitGetGuardedEntityHelpText =
    "GetGuardedEntity() -- returns the units guard target, or nil";
  constexpr const char* kUserUnitGetCreatorName = "GetCreator";
  constexpr const char* kUserUnitGetCreatorHelpText = "GetCreator() -- returns the units creator, or nil";
  constexpr const char* kUserUnitGetPositionName = "GetPosition";
  constexpr const char* kUserUnitGetPositionHelpText =
    "VECTOR3 GetPosition() - returns the current world posititon of the unit";
  constexpr const char* kUserUnitGetArmyName = "GetArmy";
  constexpr const char* kUserUnitGetArmyHelpText = "GetArmy() -- returns the army index";
  constexpr const char* kUserUnitGetEconDataName = "GetEconData";
  constexpr const char* kUserUnitGetEconDataHelpText = "GetEconData() - returns a table of economy data";
  constexpr const char* kUserUnitGetCommandQueueName = "GetCommandQueue";
  constexpr const char* kUserUnitGetCommandQueueHelpText = "table GetCommandQueue() - returns table of commands ";
  constexpr const char* kUserUnitSetSelectionBracketPositionOverrideName = "SetSelectionBracketPositionOverride";
  constexpr const char* kUserUnitSetSelectionBracketPositionOverrideHelpText =
    "UserUnit:SetSelectionBracketPositionOverride(position) -- override selection bracket center position";
  constexpr const char* kUserUnitClearSelectionBracketPositionOverrideName = "ClearSelectionBracketPositionOverride";
  constexpr const char* kUserUnitClearSelectionBracketPositionOverrideHelpText =
    "UserUnit:ClearSelectionBracketPositionOverride() -- clear selection bracket center position override";
  constexpr const char* kUserUnitGetMissileInfoName = "GetMissileInfo";
  constexpr const char* kUserUnitGetMissileInfoHelpText =
    "table GetMissileInfo() - returns a table of the missile info for this unit";
  constexpr const char* kSetCurrentFactoryForQueueDisplayName = "SetCurrentFactoryForQueueDisplay";
  constexpr const char* kSetCurrentFactoryForQueueDisplayHelpText =
    "currentQueueTable SetCurrentFactoryForQueueDisplay(unit)";
  constexpr const char* kGetBlueprintUserName = "GetBlueprint";
  constexpr const char* kGetBlueprintUserHelpText = "blueprint = GetBlueprint()";
  constexpr const char* kCommandQueueIdKey = "ID";
  constexpr const char* kCommandQueueTypeKey = "type";
  constexpr const char* kCommandQueuePositionKey = "position";
  constexpr const char* kCommandQueueUnloadUnitsKey = "unloadUnits";
  constexpr const char* kFactoryQueueItemIdKey = "id";
  constexpr const char* kFactoryQueueItemCountKey = "count";
  constexpr const char* kShowQueueCategoryName = "SHOWQUEUE";
  constexpr const char* kEconEnergyConsumedKey = "energyConsumed";
  constexpr const char* kEconMassConsumedKey = "massConsumed";
  constexpr const char* kEconEnergyRequestedKey = "energyRequested";
  constexpr const char* kEconMassRequestedKey = "massRequested";
  constexpr const char* kEconEnergyProducedKey = "energyProduced";
  constexpr const char* kEconMassProducedKey = "massProduced";
  constexpr const char* kMissileTacticalBuildCountKey = "tacticalSiloBuildCount";
  constexpr const char* kMissileTacticalStorageCountKey = "tacticalSiloStorageCount";
  constexpr const char* kMissileTacticalMaxStorageCountKey = "tacticalSiloMaxStorageCount";
  constexpr const char* kMissileNukeBuildCountKey = "nukeSiloBuildCount";
  constexpr const char* kMissileNukeStorageCountKey = "nukeSiloStorageCount";
  constexpr const char* kMissileNukeMaxStorageCountKey = "nukeSiloMaxStorageCount";
  constexpr const char* kExpectedGameObjectError = "A game object is required. (Did you use '.' where ':' belongs?)";
  constexpr const char* kIncorrectGameObjectTypeError =
    "Wrong type of game object.  (Did you call it using '.' instead of ':'?)";
  constexpr float kEconomyPerSecondToUiRate = 10.0f;

  [[nodiscard]] bool IsFactoryQueueCommandType(
    const EUnitCommandType commandType
  ) noexcept
  {
    return commandType == EUnitCommandType::UNITCOMMAND_BuildFactory ||
      commandType == EUnitCommandType::UNITCOMMAND_BuildMobile || commandType == EUnitCommandType::UNITCOMMAND_Upgrade;
  }

  /**
   * Appends one queue-display row to the caller's factory queue vector, growing
   * the 0x30-stride buffer when the live size has reached capacity.
   */
  void AppendFactoryQueueDisplayItem(
    FactoryQueueDisplaySnapshot& queueItems,
    const FactoryQueueDisplayItem& item
  )
  {
    queueItems.push_back(item);
  }

  /**
   * Resolves the `SHOWQUEUE` entity category from the active session's rules and
   * reports whether the unit's blueprint ordinal is a member.
   */
  [[nodiscard]] bool IsFactoryQueueDisplayEnabledForUnit(
    const UserUnit* const userUnit
  ) noexcept
  {
    const CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr || session->mRules == nullptr) {
      return false;
    }

    const EntityCategorySet* const showQueueCategory = session->mRules->GetEntityCategory(kShowQueueCategoryName);
    if (showQueueCategory == nullptr) {
      return false;
    }

    const IUnit* const unitBridge = userUnit;
    const RUnitBlueprint* const blueprint = unitBridge->GetBlueprint();
    if (blueprint == nullptr) {
      return false;
    }

    return showQueueCategory->ContainsBit(blueprint->mBlueprintOrdinal);
  }

  [[nodiscard]] const UserCommandQueue* SelectActiveQueue(
    const UserUnit* const userUnit
  ) noexcept
  {
    if (const UserCommandQueue* const factoryQueue = userUnit->GetFactoryCommandQueue(); factoryQueue != nullptr) {
      return factoryQueue;
    }

    return userUnit->GetCommandQueue();
  }

  [[nodiscard]] const UserUnit* ResolveAttachmentParentUserUnit(
    UserUnit* const userUnit
  ) noexcept
  {
    if (userUnit == nullptr) {
      return nullptr;
    }

    UserEntity* const entityView = userUnit;
    const std::int32_t attachmentParentId = static_cast<std::int32_t>(entityView->mVariableData.mAttachmentParentRef);
    if (attachmentParentId == 0) {
      return nullptr;
    }

    UserEntity* const attachmentParentEntity = FindSessionEntityById(entityView->mSession, attachmentParentId);
    return attachmentParentEntity ? attachmentParentEntity->IsUserUnit() : nullptr;
  }

  [[nodiscard]] bool TransportHasQueuedUnloadCommand(
    const UserUnit& transportUserUnit
  ) noexcept
  {
    const IUnit* const iunitBridge = GetIUnitBridge(&transportUserUnit);
    const Unit* const unit = iunitBridge ? iunitBridge->IsUnit() : nullptr;
    const CUnitCommandQueue* const commandQueue = unit ? unit->CommandQueue : nullptr;
    if (commandQueue == nullptr) {
      return false;
    }

    for (const WeakPtr<CUnitCommand>& weakCommand : commandQueue->mCommandVec) {
      const CUnitCommand* const command = weakCommand.GetObjectPtr();
      if (command == nullptr) {
        continue;
      }

      const EUnitCommandType commandType = command->mVarDat.mCmdType;
      if (commandType == EUnitCommandType::UNITCOMMAND_TransportUnloadUnits) {
        return true;
      }

      if (
        commandType == EUnitCommandType::UNITCOMMAND_TransportUnloadSpecificUnits && !command->mVarDat.mEntIds.empty()
      ) {
        return true;
      }
    }

    return false;
  }
} // namespace

namespace moho
{
  /**
   * Converts one Lua object to `UserUnit*`, raising Lua errors for missing or
   * type-mismatched game-object payloads while allowing destroyed-object slots.
   */
  [[nodiscard]] UserUnit* GetUserUnitOptional(
    const LuaPlus::LuaObject& object,
    LuaPlus::LuaState* const state
  )
  {
    CScriptObject** const scriptObjectSlot = SCR_FromLua_CScriptObject(object);
    if (scriptObjectSlot == nullptr) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kExpectedGameObjectError);
      return nullptr;
    }

    CScriptObject* const scriptObject = *scriptObjectSlot;
    if (scriptObject == nullptr) {
      return nullptr;
    }

    const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
    const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, CachedUserUnitType());
    if (!upcast.mObj) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
      return nullptr;
    }

    return static_cast<UserUnit*>(upcast.mObj);
  }
} // namespace moho

namespace
{

}

CScrLuaMetatableFactory<UserUnit>::CScrLuaMetatableFactory()
  : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
{}

CScrLuaMetatableFactory<UserUnit>& CScrLuaMetatableFactory<UserUnit>::Instance()
{
  return sInstance;
}
namespace moho
{

} // namespace moho

/**
 * Builds the simple Lua metatable used for `UserUnit` userdata bindings.
 */
LuaPlus::LuaObject CScrLuaMetatableFactory<UserUnit>::Create(
  LuaPlus::LuaState* const state
)
{
  return SCR_CreateSimpleMetatable(state);
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_UserUnitCanAttackTargetL`.
 */
int moho::cfunc_UserUnitCanAttackTarget(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitCanAttackTargetL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:CanAttackTarget(target, rangeCheck)` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitCanAttackTarget_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitCanAttackTargetName,
    &moho::cfunc_UserUnitCanAttackTarget,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitCanAttackTargetHelpText
  );
  return &binder;
}

/**
 * Resolves one user-unit, one target-entity, and one range-check flag; then
 * pushes whether the unit can attack that target.
 */
int moho::cfunc_UserUnitCanAttackTargetL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 3, kUserUnitCanAttackTargetHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const LuaPlus::LuaObject targetEntityObject(LuaPlus::LuaStackObject(state, 2));
  UserEntity* const targetEntity = SCR_FromLua_UserEntity(targetEntityObject, state);
  const bool rangeCheck = LuaPlus::LuaStackObject(state, 3).GetBoolean();
  (void)GetIUnitBridge(userUnit)->GetBlueprint();

  const bool canAttack = targetEntity != nullptr && userUnit->CanAttackTarget(targetEntity, rangeCheck);
  lua_pushboolean(rawState, canAttack ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_UserUnitGetFootPrintSizeL`.
 */
int moho::cfunc_UserUnitGetFootPrintSize(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetFootPrintSizeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetFootPrintSize()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetFootPrintSize_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetFootPrintSizeName,
    &moho::cfunc_UserUnitGetFootPrintSize,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetFootPrintSizeHelpText
  );
  return &binder;
}

/**
 * Returns the larger footprint axis (`max(SizeX, SizeZ)`) for one user unit.
 */
int moho::cfunc_UserUnitGetFootPrintSizeL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetFootPrintSizeHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const RUnitBlueprint* const blueprint = GetIUnitBridge(userUnit)->GetBlueprint();
  const std::uint8_t sizeX = blueprint->mFootprint.mSizeX;
  const std::uint8_t sizeZ = blueprint->mFootprint.mSizeZ;
  const std::uint8_t maxSize = sizeX < sizeZ ? sizeZ : sizeX;
  lua_pushnumber(rawState, static_cast<float>(maxSize));
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetUnitIdL`.
 */
int moho::cfunc_UserUnitGetUnitId(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetUnitIdL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetUnitId()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetUnitId_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetUnitIdName,
    &moho::cfunc_UserUnitGetUnitId,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetUnitIdHelpText
  );
  return &binder;
}

/**
 * Pushes one user-unit blueprint id string.
 */
int moho::cfunc_UserUnitGetUnitIdL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetUnitIdHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const RUnitBlueprint* const blueprint = GetIUnitBridge(userUnit)->GetBlueprint();
  lua_pushstring(rawState, blueprint->mBlueprintId.c_str());
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetBlueprintL`.
 */
int moho::cfunc_UserUnitGetBlueprint(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetBlueprintL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `blueprint = UserUnit:GetBlueprint()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetBlueprint_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetBlueprintName,
    &moho::cfunc_UserUnitGetBlueprint,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetBlueprintHelpText
  );
  return &binder;
}

/**
 * Resolves one user unit and pushes its Lua blueprint object.
 */
int moho::cfunc_UserUnitGetBlueprintL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetBlueprintHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const RUnitBlueprint* const blueprint = GetIUnitBridge(userUnit)->GetBlueprint();
  LuaPlus::LuaObject luaBlueprint = blueprint->GetLuaBlueprint(state);
  luaBlueprint.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitIsAutoModeL`.
 */
int moho::cfunc_UserUnitIsAutoMode(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitIsAutoModeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:IsAutoMode()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitIsAutoMode_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitIsAutoModeName,
    &moho::cfunc_UserUnitIsAutoMode,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitIsAutoModeHelpText
  );
  return &binder;
}

/**
 * Pushes one user-unit auto-mode flag.
 */
int moho::cfunc_UserUnitIsAutoModeL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitIsAutoModeHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  lua_pushboolean(rawState, userUnit->GetAutoMode() ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_UserUnitIsAutoSurfaceModeL`.
 */
int moho::cfunc_UserUnitIsAutoSurfaceMode(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitIsAutoSurfaceModeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:IsAutoSurfaceMode()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitIsAutoSurfaceMode_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitIsAutoSurfaceModeName,
    &moho::cfunc_UserUnitIsAutoSurfaceMode,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitIsAutoSurfaceModeHelpText
  );
  return &binder;
}

/**
 * Pushes one user-unit auto-surface-mode flag.
 */
int moho::cfunc_UserUnitIsAutoSurfaceModeL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitIsAutoSurfaceModeHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  lua_pushboolean(rawState, userUnit->IsAutoSurfaceMode() ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitIsRepeatQueueL`.
 */
int moho::cfunc_UserUnitIsRepeatQueue(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitIsRepeatQueueL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:IsRepeatQueue()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitIsRepeatQueue_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitIsRepeatQueueName,
    &moho::cfunc_UserUnitIsRepeatQueue,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitIsRepeatQueueHelpText
  );
  return &binder;
}

/**
 * Pushes one user-unit repeat-queue flag.
 */
int moho::cfunc_UserUnitIsRepeatQueueL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitIsRepeatQueueHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  bool repeat = userUnit->IsRepeatQueueEnabled();
  // Added in our engine implementation (`ui_FactoryPreOrders`): a planned factory answers with its
  // own repeat setting.
  if (const auto* const proxy = moho::PlannedFactoryManager::Get().FindByUserUnit(userUnit)) {
    repeat = proxy->mRepeatBuild;
  }
  lua_pushboolean(rawState, repeat ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_UserUnitGetEntityIdL`.
 */
int moho::cfunc_UserUnitGetEntityId(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetEntityIdL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetEntityId()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetEntityId_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetEntityIdName,
    &moho::cfunc_UserUnitGetEntityId,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetEntityIdHelpText
  );
  return &binder;
}

/**
 * Validates one `UserUnit` argument and pushes the unit entity id as string.
 */
int moho::cfunc_UserUnitGetEntityIdL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetEntityIdHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const UserEntity* const entityView = userUnit;
  const std::int32_t entityId = entityView != nullptr ? static_cast<std::int32_t>(entityView->mParams.mEntityId) : 0;
  const fa::string entityIdText = scfa::STR_Printf("%d", entityId);

  const char* const entityIdChars = entityIdText.c_str();
  lua_pushstring(rawState, entityIdChars ? entityIdChars : "");
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_UserUnitHasUnloadCommandQueuedUpL`.
 */
int moho::cfunc_UserUnitHasUnloadCommandQueuedUp(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitHasUnloadCommandQueuedUpL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:HasUnloadCommandQueuedUp()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitHasUnloadCommandQueuedUp_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitHasUnloadCommandQueuedUpName,
    &moho::cfunc_UserUnitHasUnloadCommandQueuedUp,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitHasUnloadCommandQueuedUpHelpText
  );
  return &binder;
}

/**
 * Returns whether the transport this unit is attached to already has an
 * unload command queued.
 */
int moho::cfunc_UserUnitHasUnloadCommandQueuedUpL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitHasUnloadCommandQueuedUpHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const UserUnit* const attachmentParentUserUnit = ResolveAttachmentParentUserUnit(userUnit);

  const bool hasUnloadCommandQueued =
    attachmentParentUserUnit != nullptr && TransportHasQueuedUnloadCommand(*attachmentParentUserUnit);
  lua_pushboolean(rawState, hasUnloadCommandQueued ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_UserUnitProcessInfoL`.
 */
int moho::cfunc_UserUnitProcessInfo(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitProcessInfoL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:ProcessInfoPair(key, value)` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitProcessInfo_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitProcessInfoName,
    &moho::cfunc_UserUnitProcessInfo,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitProcessInfoHelpText
  );
  return &binder;
}

/**
 * Validates one `UserUnit`, one key string, and one value string, then
 * forwards the pair through `ISTIDriver::ProcessInfoPair`.
 */
int moho::cfunc_UserUnitProcessInfoL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 3, kUserUnitProcessInfoHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  UserEntity* const entityView = userUnit;

  const LuaPlus::LuaStackObject keyArg(state, 2);
  const char* infoKey = lua_tostring(rawState, 2);
  if (infoKey == nullptr) {
    keyArg.TypeError("string");
    infoKey = "";
  }

  const LuaPlus::LuaStackObject valueArg(state, 3);
  const char* infoValue = lua_tostring(rawState, 3);
  if (infoValue == nullptr) {
    valueArg.TypeError("string");
    infoValue = "";
  }

  // Added in our engine implementation (`ui_FactoryPreOrders`): a planned factory keeps its repeat
  // setting for the factory, and nothing about it goes to the sim.
  if (moho::PlannedFactoryManager::IsPlannedProxyUnit(userUnit)) {
    if (std::strcmp(infoKey, "SetRepeatQueue") == 0) {
      if (auto* const proxy = moho::PlannedFactoryManager::Get().FindByUserUnit(userUnit)) {
        proxy->mRepeatBuild = std::strcmp(infoValue, "true") == 0;
      }
    }
    return 0;
  }

  if (ISTIDriver* const activeDriver = WLD_GetDriver(); activeDriver != nullptr) {
    activeDriver->ProcessInfoPair(entityView->mParams.mEntityId, infoKey, infoValue);
  }

  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_UserUnitSetCustomNameL`.
 */
int moho::cfunc_UserUnitSetCustomName(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitSetCustomNameL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:SetCustomName(name)` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitSetCustomName_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitSetCustomNameName,
    &moho::cfunc_UserUnitSetCustomName,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitSetCustomNameHelpText
  );
  return &binder;
}

/**
 * Validates one `UserUnit` plus name string, then forwards
 * `("CustomName", name)` through `ISTIDriver::ProcessInfoPair`.
 */
int moho::cfunc_UserUnitSetCustomNameL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kUserUnitSetCustomNameHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  if (userUnit == nullptr) {
    return 0;
  }

  const LuaPlus::LuaStackObject nameArg(state, 2);
  const char* customName = lua_tostring(rawState, 2);
  if (customName == nullptr) {
    nameArg.TypeError("string");
    customName = "";
  }

  UserEntity* const entityView = userUnit;
  if (ISTIDriver* const activeDriver = WLD_GetDriver(); activeDriver != nullptr) {
    activeDriver->ProcessInfoPair(entityView->mParams.mEntityId, kUserUnitSetCustomNameInfoKey, customName);
  }

  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_UserUnitAddSelectionSetL`.
 */
int moho::cfunc_UserUnitAddSelectionSet(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitAddSelectionSetL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:AddSelectionSet(name)` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitAddSelectionSet_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitAddSelectionSetName,
    &moho::cfunc_UserUnitAddSelectionSet,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitAddSelectionSetHelpText
  );
  return &binder;
}

/**
 * Resolves one `UserUnit` plus one selection-set name and inserts the name
 * into the unit's selection-set container.
 */
int moho::cfunc_UserUnitAddSelectionSetL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kUserUnitAddSelectionSetHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = GetUserUnitOptional(userUnitObject, state);
  if (userUnit == nullptr) {
    return 0;
  }

  const LuaPlus::LuaStackObject selectionSetArg(state, 2);
  const char* selectionSetName = lua_tostring(rawState, 2);
  if (selectionSetName == nullptr) {
    selectionSetArg.TypeError("string");
    selectionSetName = "";
  }

  userUnit->AddSelectionSet(selectionSetName);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_UserUnitRemoveSelectionSetL`.
 */
int moho::cfunc_UserUnitRemoveSelectionSet(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitRemoveSelectionSetL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:RemoveSelectionSet(name)` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitRemoveSelectionSet_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitRemoveSelectionSetName,
    &moho::cfunc_UserUnitRemoveSelectionSet,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitRemoveSelectionSetHelpText
  );
  return &binder;
}

/**
 * Resolves one `UserUnit` plus one selection-set name and erases that name
 * from the unit's selection-set container.
 */
int moho::cfunc_UserUnitRemoveSelectionSetL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kUserUnitRemoveSelectionSetHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = GetUserUnitOptional(userUnitObject, state);
  if (userUnit == nullptr) {
    return 0;
  }

  const LuaPlus::LuaStackObject selectionSetArg(state, 2);
  const char* selectionSetName = lua_tostring(rawState, 2);
  if (selectionSetName == nullptr) {
    selectionSetArg.TypeError("string");
    selectionSetName = "";
  }

  userUnit->RemoveSelectionSet(selectionSetName);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_UserUnitGetSelectionSetsL`.
 */
int moho::cfunc_UserUnitGetSelectionSets(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetSelectionSetsL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetSelectionSets()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetSelectionSets_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetSelectionSetsName,
    &moho::cfunc_UserUnitGetSelectionSets,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetSelectionSetsHelpText
  );
  return &binder;
}

/**
 * Returns a Lua array of selection-set names currently attached to one
 * `UserUnit`.
 */
int moho::cfunc_UserUnitGetSelectionSetsL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetSelectionSetsHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = GetUserUnitOptional(userUnitObject, state);
  if (userUnit == nullptr) {
    lua_pushnil(rawState);
    (void)lua_gettop(rawState);
    return 1;
  }

  LuaPlus::LuaObject resultTable;
  resultTable.AssignNewTable(state, static_cast<int>(userUnit->mSelectionSets.size()), 0);

  int luaIndex = 1;
  for (const fa::string& selectionSetName : userUnit->mSelectionSets) {
    resultTable.SetString(luaIndex++, selectionSetName.c_str());
  }

  resultTable.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_UserUnitIsInCategoryL`.
 */
int moho::cfunc_UserUnitIsInCategory(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitIsInCategoryL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:IsInCategory(category)` Lua binder definition.
 */
CScrLuaInitForm* moho::func_UserUnitIsInCategory_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitIsInCategoryName,
    &moho::cfunc_UserUnitIsInCategory,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitIsInCategoryHelpText
  );
  return &binder;
}

/**
 * Validates one category string and returns whether the input user-unit is
 * a member of that category.
 */
int moho::cfunc_UserUnitIsInCategoryL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kUserUnitIsInCategoryHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);

  const LuaPlus::LuaStackObject categoryArg(state, 2);
  const char* categoryText = lua_tostring(rawState, 2);
  if (categoryText == nullptr) {
    categoryArg.TypeError("string");
    categoryText = "";
  }

  const fa::string category(categoryText);
  const UserEntity* const entityView = userUnit;
  const bool inCategory = entityView != nullptr && entityView->IsInCategory(category);
  lua_pushboolean(rawState, inCategory ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetHealthL`.
 */
int moho::cfunc_UserUnitGetHealth(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetHealthL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetHealth()` Lua binder definition.
 */
CScrLuaInitForm* moho::func_UserUnitGetHealth_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetHealthName,
    &moho::cfunc_UserUnitGetHealth,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetHealthHelpText
  );
  return &binder;
}

/**
 * Returns current health for one user-unit as Lua number.
 */
int moho::cfunc_UserUnitGetHealthL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetHealthHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const UserEntity* const entityView = userUnit;
  lua_pushnumber(rawState, entityView->mVariableData.mHealth);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetMaxHealthL`.
 */
int moho::cfunc_UserUnitGetMaxHealth(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetMaxHealthL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetMaxHealth()` Lua binder definition.
 */
CScrLuaInitForm* moho::func_UserUnitGetMaxHealth_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetMaxHealthName,
    &moho::cfunc_UserUnitGetMaxHealth,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetMaxHealthHelpText
  );
  return &binder;
}

/**
 * Returns max health for one user-unit as Lua number.
 */
int moho::cfunc_UserUnitGetMaxHealthL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetMaxHealthHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const UserEntity* const entityView = userUnit;
  lua_pushnumber(rawState, entityView->mVariableData.mMaxHealth);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetBuildRateL`.
 */
int moho::cfunc_UserUnitGetBuildRate(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetBuildRateL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetBuildRate()` Lua binder definition.
 */
CScrLuaInitForm* moho::func_UserUnitGetBuildRate_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetBuildRateName,
    &moho::cfunc_UserUnitGetBuildRate,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetBuildRateHelpText
  );
  return &binder;
}

/**
 * Returns current build-rate value for one user-unit as Lua number.
 */
int moho::cfunc_UserUnitGetBuildRateL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetBuildRateHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const IUnit* const iunit = GetIUnitBridge(userUnit);
  const UnitAttributes& attributes = iunit->GetAttributes();
  lua_pushnumber(rawState, static_cast<lua_Number>(attributes.buildRate));
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitIsOverchargePausedL`.
 */
int moho::cfunc_UserUnitIsOverchargePaused(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitIsOverchargePausedL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:IsOverchargePaused()` Lua binder definition.
 */
CScrLuaInitForm* moho::func_UserUnitIsOverchargePaused_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitIsOverchargePausedName,
    &moho::cfunc_UserUnitIsOverchargePaused,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitIsOverchargePausedHelpText
  );
  return &binder;
}

/**
 * Returns overcharge-paused state for one user-unit as Lua boolean.
 */
int moho::cfunc_UserUnitIsOverchargePausedL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitIsOverchargePausedHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  const UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  lua_pushboolean(rawState, userUnit->IsOverchargePaused() ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitIsDeadL`.
 */
int moho::cfunc_UserUnitIsDead(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitIsDeadL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:IsDead()` Lua binder definition.
 */
CScrLuaInitForm* moho::func_UserUnitIsDead_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitIsDeadName,
    &moho::cfunc_UserUnitIsDead,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitIsDeadHelpText
  );
  return &binder;
}

/**
 * Returns true when input user-unit is missing or reports dead.
 */
int moho::cfunc_UserUnitIsDeadL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitIsDeadHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  const UserUnit* const userUnit = GetUserUnitOptional(userUnitObject, state);
  const bool isDead = (userUnit == nullptr) || GetIUnitBridge(userUnit)->IsDead();
  lua_pushboolean(rawState, isDead ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetFuelRatioL`.
 */
int moho::cfunc_UserUnitGetFuelRatio(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetFuelRatioL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetFuelRatio()` Lua binder definition.
 */
CScrLuaInitForm* moho::func_UserUnitGetFuelRatio_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetFuelRatioName,
    &moho::cfunc_UserUnitGetFuelRatio,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetFuelRatioHelpText
  );
  return &binder;
}

/**
 * Returns current fuel ratio for one user-unit as Lua number.
 */
int moho::cfunc_UserUnitGetFuelRatioL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetFuelRatioHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  const UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  lua_pushnumber(rawState, userUnit->GetFuel());
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetShieldRatioL`.
 */
int moho::cfunc_UserUnitGetShieldRatio(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetShieldRatioL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetShieldRatio()` Lua binder definition.
 */
CScrLuaInitForm* moho::func_UserUnitGetShieldRatio_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetShieldRatioName,
    &moho::cfunc_UserUnitGetShieldRatio,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetShieldRatioHelpText
  );
  return &binder;
}

/**
 * Returns current shield ratio for one user-unit as Lua number.
 */
int moho::cfunc_UserUnitGetShieldRatioL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetShieldRatioHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  const UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  lua_pushnumber(rawState, userUnit->GetShield());
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetWorkProgressL`.
 */
int moho::cfunc_UserUnitGetWorkProgress(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetWorkProgressL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetWorkProgress()` Lua binder definition.
 */
CScrLuaInitForm* moho::func_UserUnitGetWorkProgress_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetWorkProgressName,
    &moho::cfunc_UserUnitGetWorkProgress,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetWorkProgressHelpText
  );
  return &binder;
}

/**
 * Returns current unit work-progress ratio as Lua number.
 */
int moho::cfunc_UserUnitGetWorkProgressL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetWorkProgressHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  const UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  lua_pushnumber(rawState, userUnit->mUnitVarDat.mWorkProgress);
  (void)lua_gettop(rawState);
  return 1;
}

// --- FAF community binary-patch additions: UserUnit:GetInterpolatedPosition and
// UserUnit:GetFractionComplete. The argument count error names the function, as
// the patch's `__FUNCTION__` does.

int moho::cfunc_UserUnitGetInterpolatedPosition(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetInterpolatedPositionL(moho::SCR_ResolveBindingState(luaContext));
}

CScrLuaInitForm* moho::func_UserUnitGetInterpolatedPosition_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetInterpolatedPosition",
    &moho::cfunc_UserUnitGetInterpolatedPosition,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    "UserUnit:GetInterpolatedPosition()"
  );
  return &binder;
}

int moho::cfunc_UserUnitGetInterpolatedPositionL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, "GetInterpolatedPosition");

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  const UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  if (userUnit == nullptr || userUnit->mMeshInstance == nullptr) {
    return 0;
  }

  // The patch refreshes the interpolated transform and returns the position as
  // a plain {x, y, z} array, without the vector metatable.
  MeshInstance* const meshInstance = userUnit->mMeshInstance;
  meshInstance->UpdateInterpolatedFields();
  const moho::math::Vector3f& position = meshInstance->interpolatedPosition;
  lua_newtable(rawState);
  lua_pushnumber(rawState, position.x);
  lua_rawseti(rawState, -2, 1);
  lua_pushnumber(rawState, position.y);
  lua_rawseti(rawState, -2, 2);
  lua_pushnumber(rawState, position.z);
  lua_rawseti(rawState, -2, 3);
  return 1;
}

int moho::cfunc_UserUnitGetFractionComplete(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetFractionCompleteL(moho::SCR_ResolveBindingState(luaContext));
}

CScrLuaInitForm* moho::func_UserUnitGetFractionComplete_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetFractionComplete",
    &moho::cfunc_UserUnitGetFractionComplete,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    "UserUnit:GetFractionComplete()"
  );
  return &binder;
}

int moho::cfunc_UserUnitGetFractionCompleteL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, "GetFractionComplete");

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  const UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  if (userUnit == nullptr) {
    return 0;
  }
  lua_pushnumber(rawState, userUnit->mVariableData.mFractionComplete);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetStatL`.
 */
int moho::cfunc_UserUnitGetStat(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetStatL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetStat(name[, defaultVal])` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetStat_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetStatName,
    &moho::cfunc_UserUnitGetStat,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetStatHelpText
  );
  return &binder;
}

/**
 * Resolves one stat path and pushes the resolved stat-item Lua table (or
 * `nil`) with optional default-type dispatch.
 */
int moho::cfunc_UserUnitGetStatL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  const int argumentCount = lua_gettop(rawState);
  if (argumentCount < 2 || argumentCount > 3) {
    LuaPlus::LuaState::Error(state, kLuaExpectedArgsRangeWarning, kUserUnitGetStatHelpText, 2, 3, argumentCount);
  }

  lua_settop(rawState, 3);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  IUnit* const iunit = GetIUnitBridge(userUnit);

  StatItem* statItem = nullptr;
  if (lua_type(rawState, 3) == LUA_TNIL) {
    const LuaPlus::LuaStackObject statNameArg(state, 2);
    const char* const statName = lua_tostring(rawState, 2);
    if (statName == nullptr) {
      statNameArg.TypeError("string");
    }
    statItem = iunit->GetStat(statName);
  } else if (lua_type(rawState, 3) == LUA_TNUMBER) {
    const LuaPlus::LuaStackObject defaultArg(state, 3);
    if (lua_type(rawState, 3) != LUA_TNUMBER) {
      defaultArg.TypeError("integer");
    }
    const int defaultValue = defaultArg.GetInteger();

    const LuaPlus::LuaStackObject statNameArg(state, 2);
    const char* const statName = lua_tostring(rawState, 2);
    if (statName == nullptr) {
      statNameArg.TypeError("string");
    }

    statItem = iunit->GetStat(statName, defaultValue);
  } else if (lua_type(rawState, 3) == LUA_TNUMBER) {
    const LuaPlus::LuaStackObject defaultArg(state, 3);
    const float defaultValue = defaultArg.GetNumber();

    const LuaPlus::LuaStackObject statNameArg(state, 2);
    const char* const statName = statNameArg.GetString();
    statItem = iunit->GetStat(statName, defaultValue);
  } else {
    const LuaPlus::LuaStackObject defaultArg(state, 3);
    const char* const defaultString = defaultArg.GetString();
    const std::string defaultValue = defaultString ? std::string(defaultString) : std::string();

    const LuaPlus::LuaStackObject statNameArg(state, 2);
    const char* const statName = statNameArg.GetString();
    statItem = iunit->GetStat(statName, defaultValue);
  }

  if (statItem != nullptr) {
    LuaPlus::LuaObject statTable;
    STAT_GetLuaTable(state, statItem, statTable);
    statTable.PushStack(state);
  } else {
    lua_pushnil(rawState);
    (void)lua_gettop(rawState);
  }

  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitIsStunnedL`.
 */
int moho::cfunc_UserUnitIsStunned(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitIsStunnedL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:IsStunned()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitIsStunned_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitIsStunnedName,
    &moho::cfunc_UserUnitIsStunned,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitIsStunnedHelpText
  );
  return &binder;
}

/**
 * Pushes one stunned-state boolean from replicated user-unit runtime state.
 */
int moho::cfunc_UserUnitIsStunnedL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitIsStunnedHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  lua_pushboolean(rawState, userUnit->mUnitVarDat.mStunTicks != 0 ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetCustomNameL`.
 */
int moho::cfunc_UserUnitGetCustomName(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetCustomNameL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetCustomName()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetCustomName_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetCustomNameName,
    &moho::cfunc_UserUnitGetCustomName,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetCustomNameHelpText
  );
  return &binder;
}

/**
 * Pushes one custom-name string (or `nil` when empty).
 */
int moho::cfunc_UserUnitGetCustomNameL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kUserUnitGetCustomNameHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  if (userUnit != nullptr) {
    const fa::string& customName = userUnit->mUnitVarDat.mCustomName;
    if (!customName.empty()) {
      lua_pushstring(rawState, customName.c_str());
      (void)lua_gettop(rawState);
    } else {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
    }
  }

  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitHasSelectionSetL`.
 */
int moho::cfunc_UserUnitHasSelectionSet(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitHasSelectionSetL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:HasSelectionSet(name)` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitHasSelectionSet_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitHasSelectionSetName,
    &moho::cfunc_UserUnitHasSelectionSet,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitHasSelectionSetHelpText
  );
  return &binder;
}

/**
 * Pushes one boolean membership result for the provided selection-set name.
 */
int moho::cfunc_UserUnitHasSelectionSetL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kUserUnitHasSelectionSetHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = GetUserUnitOptional(userUnitObject, state);
  if (userUnit != nullptr) {
    const LuaPlus::LuaStackObject selectionSetNameArg(state, 2);
    const char* const selectionSetName = lua_tostring(rawState, 2);
    if (selectionSetName == nullptr) {
      selectionSetNameArg.TypeError("string");
    }

    const bool hasSelectionSet = userUnit->HasSelectionSet(selectionSetName);
    lua_pushboolean(rawState, hasSelectionSet ? 1 : 0);
    (void)lua_gettop(rawState);
  } else {
    lua_pushnil(rawState);
    (void)lua_gettop(rawState);
  }

  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitIsIdleL`.
 */
int moho::cfunc_UserUnitIsIdle(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitIsIdleL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:IsIdle()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitIsIdle_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitIsIdleName,
    &moho::cfunc_UserUnitIsIdle,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitIsIdleHelpText
  );
  return &binder;
}

/**
 * Pushes one idle-state boolean derived from busy + queue-empty state.
 */
int moho::cfunc_UserUnitIsIdleL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitIsIdleHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = GetUserUnitOptional(userUnitObject, state);

  bool isIdle = false;
  if (userUnit != nullptr && userUnit->mUnitVarDat.mIsBusy == 0u && !userUnit->HoldsOrders()) {
    const scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const commandRange =
      ResolveUserCommandQueueRange(userUnit->GetCommandQueue());
    if (commandRange == nullptr || commandRange->empty()) {
      isIdle = true;
    }
  }

  lua_pushboolean(rawState, isIdle ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetFocusL`.
 */
int moho::cfunc_UserUnitGetFocus(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetFocusL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetFocus()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetFocus_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetFocusName,
    &moho::cfunc_UserUnitGetFocus,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetFocusHelpText
  );
  return &binder;
}

/**
 * Pushes focused target user-unit Lua object, or `nil` when unresolved.
 */
int moho::cfunc_UserUnitGetFocusL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetFocusHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);

  UserEntity* const userEntity = userUnit;
  UserEntity* const focusEntity = FindSessionEntityById(
    userEntity ? userEntity->mSession : nullptr, static_cast<std::int32_t>(userUnit->mUnitVarDat.mFocusUnit)
  );

  if (focusEntity != nullptr) {
    if (UserUnit* const focusUnit = focusEntity->IsUserUnit(); focusUnit != nullptr) {
      focusUnit->mLuaObj.PushStack(state);
    } else {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
    }
  } else {
    lua_pushnil(rawState);
    (void)lua_gettop(rawState);
  }

  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_UserUnitGetGuardedEntityL`.
 */
int moho::cfunc_UserUnitGetGuardedEntity(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetGuardedEntityL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetGuardedEntity()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetGuardedEntity_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetGuardedEntityName,
    &moho::cfunc_UserUnitGetGuardedEntity,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetGuardedEntityHelpText
  );
  return &binder;
}

/**
 * Pushes guarded-target user-unit Lua object, or `nil` when unresolved.
 */
int moho::cfunc_UserUnitGetGuardedEntityL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetGuardedEntityHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);

  UserEntity* const userEntity = userUnit;
  UserEntity* const guardedEntity = FindSessionEntityById(
    userEntity ? userEntity->mSession : nullptr, static_cast<std::int32_t>(userUnit->mUnitVarDat.mGuardedUnit)
  );

  if (guardedEntity != nullptr) {
    if (UserUnit* const guardedUnit = guardedEntity->IsUserUnit(); guardedUnit != nullptr) {
      guardedUnit->mLuaObj.PushStack(state);
    } else {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
    }
  } else {
    lua_pushnil(rawState);
    (void)lua_gettop(rawState);
  }

  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetCreatorL`.
 */
int moho::cfunc_UserUnitGetCreator(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetCreatorL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetCreator()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetCreator_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetCreatorName,
    &moho::cfunc_UserUnitGetCreator,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetCreatorHelpText
  );
  return &binder;
}

/**
 * Pushes creator user-unit Lua object, or `nil` when unavailable.
 */
int moho::cfunc_UserUnitGetCreatorL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetCreatorHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);

  UserEntity* const creatorEntity = userUnit->mCreator.GetObjectPtr();

  if (creatorEntity != nullptr) {
    if (UserUnit* const creatorUnit = creatorEntity->IsUserUnit(); creatorUnit != nullptr) {
      creatorUnit->mLuaObj.PushStack(state);
    } else {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
    }
  } else {
    lua_pushnil(rawState);
    (void)lua_gettop(rawState);
  }

  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetPositionL`.
 */
int moho::cfunc_UserUnitGetPosition(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetPositionL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetPosition()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetPosition_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetPositionName,
    &moho::cfunc_UserUnitGetPosition,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetPositionHelpText
  );
  return &binder;
}

/**
 * Pushes world position as one Lua VECTOR3 object.
 */
int moho::cfunc_UserUnitGetPositionL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetPositionHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const moho::math::Vector3f& unitPosition = GetIUnitBridge(userUnit)->GetPosition();

  LuaPlus::LuaObject positionObject = SCR_ToLua<moho::math::Vector3<float>>(state, unitPosition);
  positionObject.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetArmyL`.
 */
int moho::cfunc_UserUnitGetArmy(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetArmyL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetArmy()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetArmy_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetArmyName,
    &moho::cfunc_UserUnitGetArmy,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetArmyHelpText
  );
  return &binder;
}

/**
 * Pushes one-based army index for the unit owner, preserving `-1` sentinel.
 */
int moho::cfunc_UserUnitGetArmyL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetArmyHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);

  int armyIndex = -1;
  if (const UserArmy* const army = userUnit->mArmy; army != nullptr) {
    armyIndex = static_cast<int>(army->mArmyIndex);
  }
  if (armyIndex != -1) {
    ++armyIndex;
  }

  lua_pushnumber(rawState, static_cast<float>(armyIndex));
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetEconDataL`.
 */
int moho::cfunc_UserUnitGetEconData(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetEconDataL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetEconData()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetEconData_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetEconDataName,
    &moho::cfunc_UserUnitGetEconData,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetEconDataHelpText
  );
  return &binder;
}

/**
 * Pushes one Lua table with per-second economy lanes for this user unit.
 */
int moho::cfunc_UserUnitGetEconDataL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetEconDataHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const SSTIUnitVariableData& runtime = userUnit->mUnitVarDat;

  LuaPlus::LuaObject econTable;
  econTable.AssignNewTable(state, 0, 0);
  econTable.SetNumber(kEconEnergyConsumedKey, runtime.mResourcesSpent.ENERGY * kEconomyPerSecondToUiRate);
  econTable.SetNumber(kEconMassConsumedKey, runtime.mResourcesSpent.MASS * kEconomyPerSecondToUiRate);
  econTable.SetNumber(kEconEnergyRequestedKey, runtime.mMaintainenceCost.ENERGY * kEconomyPerSecondToUiRate);
  econTable.SetNumber(kEconMassRequestedKey, runtime.mMaintainenceCost.MASS * kEconomyPerSecondToUiRate);
  econTable.SetNumber(kEconEnergyProducedKey, runtime.mProduced.ENERGY * kEconomyPerSecondToUiRate);
  econTable.SetNumber(kEconMassProducedKey, runtime.mProduced.MASS * kEconomyPerSecondToUiRate);
  econTable.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_UserUnitGetCommandQueueL`.
 */
int moho::cfunc_UserUnitGetCommandQueue(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetCommandQueueL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetCommandQueue()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetCommandQueue_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetCommandQueueName,
    &moho::cfunc_UserUnitGetCommandQueue,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetCommandQueueHelpText
  );
  return &binder;
}

/**
 * Pushes one Lua array of queued command descriptors (`ID`, `type`,
 * `position`) for this user unit.
 */
int moho::cfunc_UserUnitGetCommandQueueL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetCommandQueueHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);

  const scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const commandRange =
    ResolveUserCommandQueueRange(SelectActiveQueue(userUnit));
  const bool hasPreOrders = (userUnit != nullptr && userUnit->HasTransportPreOrders());

  if (commandRange == nullptr && !hasPreOrders) {
    lua_pushnil(rawState);
    (void)lua_gettop(rawState);
    return 1;
  }

  LuaPlus::LuaObject queueTable;
  queueTable.AssignNewTable(state, 0, 0);

  UserEntity* const userEntity = userUnit;
  CWldSession* const session = userEntity ? userEntity->mSession : nullptr;

  int tableIndex = 1;
  if (commandRange != nullptr) {
    for (const WeakPtr<UserCommandIssueHelper>& link : *commandRange) {
      UserCommandIssueHelper* const helper = link.GetObjectPtr();
      if (helper == nullptr) {
        continue;
      }

      LuaPlus::LuaObject row;
      row.AssignNewTable(state, 0, 0);
      row.SetInteger(kCommandQueueIdKey, static_cast<int>(helper->mConstantData.cmd));

      EUnitCommandType commandTypeValue = ResolveHelperCommandType(*helper);
      scfa::RRef commandTypeRef{};
      commandTypeRef = scfa::MakeRRef<moho::EUnitCommandType>(&commandTypeValue);
      const fa::string commandTypeLexical = commandTypeRef.GetLexical();
      row.SetString(kCommandQueueTypeKey, commandTypeLexical.c_str());

      const moho::math::Vector3<float> commandPosition = ResolveHelperTargetPosition(*helper, session);
      LuaPlus::LuaObject positionObject = SCR_ToLua<moho::math::Vector3<float>>(state, commandPosition);
      row.SetObject(kCommandQueuePositionKey, positionObject);

      // Added in our engine implementation (`ui_TransportPreOrders`): an unload of picked cargo names the
      // units it drops, as `GetEntityId` strings, so the drop holograms (transport_holograms.lua) put each
      // carried unit at the unload that drops it. The sim's copy of the order's units; empty until it first
      // arrives.
      if (ui_TransportPreOrders && commandTypeValue == EUnitCommandType::UNITCOMMAND_TransportUnloadSpecificUnits) {
        LuaPlus::LuaObject unitIds;
        unitIds.AssignNewTable(state, static_cast<int>(helper->mVariableData.mEntIds.size()), 0);
        int unitIndex = 1;
        for (const EntId entityId : helper->mVariableData.mEntIds) {
          const fa::string entityIdText = scfa::STR_Printf("%d", static_cast<std::int32_t>(entityId));
          unitIds.SetString(unitIndex++, entityIdText.c_str());
        }
        row.SetObject(kCommandQueueUnloadUnitsKey, unitIds);
      }

      queueTable.SetObject(tableIndex++, row);
    }
  }

  if (hasPreOrders) {
    const std::vector<SSTICommandIssueData> preOrders = userUnit->GetTransportPreOrders();
    for (const SSTICommandIssueData& order : preOrders) {
      LuaPlus::LuaObject row;
      row.AssignNewTable(state, 0, 0);
      row.SetInteger(kCommandQueueIdKey, static_cast<int>(order.nextCommandId));

      EUnitCommandType commandTypeValue = order.mCommandType;
      scfa::RRef commandTypeRef{};
      commandTypeRef = scfa::MakeRRef<moho::EUnitCommandType>(&commandTypeValue);
      const fa::string commandTypeLexical = commandTypeRef.GetLexical();
      row.SetString(kCommandQueueTypeKey, commandTypeLexical.c_str());

      moho::math::Vector3<float> commandPosition = order.mTarget.mPos;
      if (order.mTarget.mType == EAiTargetType::AITARGET_Entity && session != nullptr) {
        if (UserEntity* const targetEntity = session->LookupEntityId(static_cast<EntId>(order.mTarget.mEntityId))) {
          commandPosition = targetEntity->mVariableData.mCurTransform.pos_;
        }
      }
      LuaPlus::LuaObject positionObject = SCR_ToLua<moho::math::Vector3<float>>(state, commandPosition);
      row.SetObject(kCommandQueuePositionKey, positionObject);

      queueTable.SetObject(tableIndex++, row);
    }
  }

  queueTable.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetMissileInfoL`.
 */
int moho::cfunc_UserUnitGetMissileInfo(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitGetMissileInfoL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `UserUnit:GetMissileInfo()` Lua binder.
 */
CScrLuaInitForm* moho::func_UserUnitGetMissileInfo_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitGetMissileInfoName,
    &moho::cfunc_UserUnitGetMissileInfo,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitGetMissileInfoHelpText
  );
  return &binder;
}

/**
 * Pushes one Lua table with tactical/nuke silo build and storage counters.
 */
int moho::cfunc_UserUnitGetMissileInfoL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitGetMissileInfoHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const SSTIUnitVariableData& runtime = userUnit->mUnitVarDat;

  LuaPlus::LuaObject missileInfoTable;
  missileInfoTable.AssignNewTable(state, 0, 0);
  missileInfoTable.SetInteger(kMissileTacticalBuildCountKey, runtime.mTacticalSiloBuildCount);
  missileInfoTable.SetInteger(kMissileTacticalStorageCountKey, runtime.mTacticalSiloStorageCount);
  missileInfoTable.SetInteger(kMissileTacticalMaxStorageCountKey, runtime.mTacticalSiloMaxStorageCount);
  missileInfoTable.SetInteger(kMissileNukeBuildCountKey, runtime.mNukeSiloBuildCount);
  missileInfoTable.SetInteger(kMissileNukeStorageCountKey, runtime.mNukeSiloStorageCount);
  missileInfoTable.SetInteger(kMissileNukeMaxStorageCountKey, runtime.mNukeSiloMaxStorageCount);
  missileInfoTable.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_SetCurrentFactoryForQueueDisplayL`.
 */
int moho::cfunc_SetCurrentFactoryForQueueDisplay(
  lua_State* const luaContext
)
{
  return cfunc_SetCurrentFactoryForQueueDisplayL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global `SetCurrentFactoryForQueueDisplay(unit)` Lua binder.
 */
CScrLuaInitForm* moho::func_SetCurrentFactoryForQueueDisplay_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kSetCurrentFactoryForQueueDisplayName,
    &moho::cfunc_SetCurrentFactoryForQueueDisplay,
    nullptr,
    "<global>",
    kSetCurrentFactoryForQueueDisplayHelpText
  );
  return &binder;
}

/**
 * Appends the currently-bound factory's command queue into `queue` as blueprint/count display rows, coalescing runs of
 * the same blueprint id and collecting each contributing command id onto the row it folded into.
 */
void moho::RebuildFactoryQueueDisplaySnapshot(
  FactoryQueueDisplaySnapshot& queue,
  WeakPtr<UserUnit>& factoryLink
)
{
  // A null owner-link slot means the argument node never linked, so there is
  // nothing to walk and nothing to unlink.
  if (!factoryLink.HasValue()) {
    return;
  }

  UserUnit* const userUnit = factoryLink.GetObjectPtr();
  // Added in our engine implementation (`ui_FactoryPreOrders`): a planned factory shows
  // the orders it keeps.
  if (moho::PlannedFactoryManager::IsPlannedProxyUnit(userUnit)) {
    if (const auto* const proxy = moho::PlannedFactoryManager::Get().FindByUserUnit(userUnit)) {
      sCurrentBuildFactory = factoryLink;
      for (const auto& order : proxy->mPreOrders) {
        if (!queue.empty() && queue.back().blueprintId == order.blueprintId.c_str()) {
          queue.back().count += order.count;
        } else {
          FactoryQueueDisplayItem item(fa::string(order.blueprintId.c_str()), order.count);
          queue.push_back(item);
        }
      }
      factoryLink.UnlinkFromOwnerChain();
      return;
    }
  }

  if (userUnit != nullptr && IsFactoryQueueDisplayEnabledForUnit(userUnit)) {
    UserCommandQueue* const commandQueue = userUnit->GetCommandQueue();
    if (commandQueue != nullptr) {
      sCurrentBuildFactory = factoryLink;

      const scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const commandRange =
        ResolveUserCommandQueueRange(commandQueue);
      if (commandRange != nullptr) {
        for (const WeakPtr<UserCommandIssueHelper>& link : *commandRange) {
          const UserCommandIssueHelper* const helper = link.GetObjectPtr();
          if (helper == nullptr) {
            continue;
          }

          const EUnitCommandType commandType = ResolveHelperCommandType(*helper);
          if (!IsFactoryQueueCommandType(commandType)) {
            continue;
          }

          const REntityBlueprint* const blueprint = helper->mConstantData.blueprint;
          if (blueprint == nullptr || blueprint->mBlueprintId.empty()) {
            continue;
          }

          // Fold into the tail row when the queue is non-empty and its last
          // blueprint id matches.
          if (!queue.empty() && queue.back().blueprintId == blueprint->mBlueprintId) {
            FactoryQueueDisplayItem& tail = queue.back();
            tail.count += ResolveHelperBuildCount(*helper);
            tail.commands.push_back(helper->mConstantData.cmd);
            continue;
          }

          FactoryQueueDisplayItem item(blueprint->mBlueprintId, ResolveHelperBuildCount(*helper));
          item.commands.push_back(helper->mConstantData.cmd);
          AppendFactoryQueueDisplayItem(queue, item);
        }
      }
    }
  }

  factoryLink.UnlinkFromOwnerChain();
}

/**
 * Rewrites `outQueueTable` as a fresh Lua array sized to the queue, one
 * `{ id = <blueprint id>, count = <queued count> }` sub-table per row.
 */
void moho::BuildFactoryQueueLuaTable(
  const FactoryQueueDisplaySnapshot& queue,
  LuaPlus::LuaState* const state,
  LuaPlus::LuaObject* const outQueueTable
)
{
  outQueueTable->AssignNewTable(state, static_cast<int>(queue.size()), 0);

  unsigned int tableIndex = 0;
  for (const FactoryQueueDisplayItem& buildItem : queue) {
    LuaPlus::LuaObject row;
    row.AssignNewTable(state, 2, 0);
    row.SetString(kFactoryQueueItemIdKey, buildItem.blueprintId.c_str());
    row.SetInteger(kFactoryQueueItemCountKey, buildItem.count);
    outQueueTable->SetObject(static_cast<int>(++tableIndex), row);
  }
}

/**
 * Binds one optional `UserUnit` argument as the factory whose build queue the UI mirrors: takes a temporary weak link
 * on it, releases the previously-bound factory, erases the published queue.
 */
int moho::cfunc_SetCurrentFactoryForQueueDisplayL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kSetCurrentFactoryForQueueDisplayHelpText);

  // The link slot is the unit's weak-link head. The Lua object is a
  // temporary and dies once the pointer is built.
  WeakPtr<UserUnit> factoryLink(GetUserUnitOptional(LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 1)), state));

  LuaPlus::LuaObject queueTable;

  // Drop the previously-bound factory.
  sCurrentBuildFactory.UnlinkFromOwnerChain();
  FactoryQueueDisplayItem* rebasedBegin = nullptr;
  (void)RebaseFactoryQueueRangeAndTrimTail(&rebasedBegin, sCurrentBuildQueue.begin(), sCurrentBuildQueue.end());

  RebuildFactoryQueueDisplaySnapshot(sCurrentBuildQueue, factoryLink);

  if (!sCurrentBuildQueue.empty()) {
    BuildFactoryQueueLuaTable(sCurrentBuildQueue, state, &queueTable);
  } else {
    queueTable.AssignNil(state);
  }

  queueTable.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_GetBlueprintUserL`.
 */
int moho::cfunc_GetBlueprintUser(
  lua_State* const luaContext
)
{
  return cfunc_GetBlueprintUserL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global user-Lua `GetBlueprint` binder.
 */
CScrLuaInitForm* moho::func_GetBlueprintUser_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kGetBlueprintUserName,
    &moho::cfunc_GetBlueprintUser,
    nullptr,
    "<global>",
    kGetBlueprintUserHelpText
  );
  return &binder;
}

/**
 * Resolves one `UserUnit` Lua object argument and pushes its unit blueprint
 * Lua object result.
 */
int moho::cfunc_GetBlueprintUserL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kGetBlueprintUserHelpText);

  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  const IUnit* const iunitBridge = GetIUnitBridge(userUnit);
  const RUnitBlueprint* const blueprint = iunitBridge ? iunitBridge->GetBlueprint() : nullptr;

  if (blueprint != nullptr) {
    LuaPlus::LuaObject luaBlueprint = blueprint->GetLuaBlueprint(state);
    luaBlueprint.PushStack(state);
  } else {
    lua_pushnil(rawState);
  }
  return 1;
}
int moho::cfunc_UserUnitSetSelectionBracketPositionOverrideL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kUserUnitSetSelectionBracketPositionOverrideHelpText);
  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  if (userUnit != nullptr) {
    const LuaPlus::LuaObject posObject(LuaPlus::LuaStackObject(state, 2));
    const moho::math::Vector3f pos = moho::SCR_FromLuaCopy<moho::math::Vector3f>(posObject);
    userUnit->SetSelectionBracketPositionOverride(pos);
  }
  return 0;
}

int moho::cfunc_UserUnitSetSelectionBracketPositionOverride(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitSetSelectionBracketPositionOverrideL(moho::SCR_ResolveBindingState(luaContext));
}

CScrLuaInitForm* moho::func_UserUnitSetSelectionBracketPositionOverride_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitSetSelectionBracketPositionOverrideName,
    &moho::cfunc_UserUnitSetSelectionBracketPositionOverride,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitSetSelectionBracketPositionOverrideHelpText
  );
  return &binder;
}

int moho::cfunc_UserUnitClearSelectionBracketPositionOverrideL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kUserUnitClearSelectionBracketPositionOverrideHelpText);
  const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
  UserUnit* const userUnit = SCR_FromLua_UserUnit(userUnitObject, state);
  if (userUnit != nullptr) {
    userUnit->ClearSelectionBracketPositionOverride();
  }
  return 0;
}

int moho::cfunc_UserUnitClearSelectionBracketPositionOverride(
  lua_State* const luaContext
)
{
  return cfunc_UserUnitClearSelectionBracketPositionOverrideL(moho::SCR_ResolveBindingState(luaContext));
}

CScrLuaInitForm* moho::func_UserUnitClearSelectionBracketPositionOverride_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kUserUnitClearSelectionBracketPositionOverrideName,
    &moho::cfunc_UserUnitClearSelectionBracketPositionOverride,
    &CScrLuaMetatableFactory<UserUnit>::Instance(),
    kUserUnitLuaClassName,
    kUserUnitClearSelectionBracketPositionOverrideHelpText
  );
  return &binder;
}

namespace
{
  [[nodiscard]] const moho::UnitAttributes& AttributesOfFirstArgument(
    LuaPlus::LuaState* const state
  )
  {
    const LuaPlus::LuaObject object(LuaPlus::LuaStackObject(state, 1));
    const moho::UserUnit* const unit = moho::SCR_FromLua_UserUnit(object, state);
    return unit->GetAttributes();
  }

  int GetRegenRate(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    moho::SCR_ExpectExactArgs(state, 1, "UserUnit:GetRegenRate()");
    const moho::UserUnit* const unit =
      moho::SCR_FromLua_UserUnit(LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 1)), state);
    // An enemy's rate would show its veterancy and upgrades.
    const moho::CWldSession* const session = moho::WLD_GetActiveSession();
    const moho::UserArmy* const focusArmy = session != nullptr ? session->GetFocusArmy() : nullptr;
    if (
      focusArmy != nullptr && unit->mArmy != focusArmy &&
      (unit->mArmy == nullptr || !focusArmy->IsAlly(unit->mArmy->mArmyIndex))
    ) {
      lua_pushnil(state->m_state);
      return 1;
    }
    lua_pushnumber(state->m_state, unit->GetAttributes().regenRate);
    return 1;
  }

  int IsCapturable(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    moho::SCR_ExpectExactArgs(state, 1, "UserUnit:IsCapturable()");
    lua_pushboolean(state->m_state, AttributesOfFirstArgument(state).mCapturable ? 1 : 0);
    return 1;
  }

  CScrLuaBinder gGetRegenRateBinder(
    moho::SCR_UserLuaInitSet(),
    "GetRegenRate",
    &GetRegenRate,
    &moho::CScrLuaMetatableFactory<moho::UserUnit>::Instance(),
    "UserUnit",
    "number UserUnit:GetRegenRate() - the health the unit gets back each second; nil for an enemy's unit. Engine "
    "addition."
  );
  CScrLuaBinder gIsCapturableBinder(
    moho::SCR_UserLuaInitSet(),
    "IsCapturable",
    &IsCapturable,
    &moho::CScrLuaMetatableFactory<moho::UserUnit>::Instance(),
    "UserUnit",
    "boolean UserUnit:IsCapturable() - whether the unit can be captured now. Engine addition."
  );
} // namespace

namespace
{
  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct UserUnitLuaFuncDefBootstrap
  {
    UserUnitLuaFuncDefBootstrap()
    {
      (void)::moho::func_UserUnitCanAttackTarget_LuaFuncDef();
      (void)::moho::func_UserUnitGetFootPrintSize_LuaFuncDef();
      (void)::moho::func_UserUnitGetUnitId_LuaFuncDef();
      (void)::moho::func_UserUnitGetBlueprint_LuaFuncDef();
      (void)::moho::func_UserUnitIsAutoMode_LuaFuncDef();
      (void)::moho::func_UserUnitIsAutoSurfaceMode_LuaFuncDef();
      (void)::moho::func_UserUnitIsRepeatQueue_LuaFuncDef();
      (void)::moho::func_UserUnitGetEntityId_LuaFuncDef();
      (void)::moho::func_UserUnitHasUnloadCommandQueuedUp_LuaFuncDef();
      (void)::moho::func_UserUnitProcessInfo_LuaFuncDef();
      (void)::moho::func_UserUnitSetCustomName_LuaFuncDef();
      (void)::moho::func_UserUnitAddSelectionSet_LuaFuncDef();
      (void)::moho::func_UserUnitRemoveSelectionSet_LuaFuncDef();
      (void)::moho::func_UserUnitGetSelectionSets_LuaFuncDef();
      (void)::moho::func_UserUnitIsInCategory_LuaFuncDef();
      (void)::moho::func_UserUnitGetHealth_LuaFuncDef();
      (void)::moho::func_UserUnitGetMaxHealth_LuaFuncDef();
      (void)::moho::func_UserUnitGetBuildRate_LuaFuncDef();
      (void)::moho::func_UserUnitIsOverchargePaused_LuaFuncDef();
      (void)::moho::func_UserUnitIsDead_LuaFuncDef();
      (void)::moho::func_UserUnitGetFuelRatio_LuaFuncDef();
      (void)::moho::func_UserUnitGetShieldRatio_LuaFuncDef();
      (void)::moho::func_UserUnitGetWorkProgress_LuaFuncDef();
      // FAF FA-Binary-Patches additions, not in the shipped registration sequence.
      (void)::moho::func_UserUnitGetInterpolatedPosition_LuaFuncDef();
      (void)::moho::func_UserUnitGetFractionComplete_LuaFuncDef();
      (void)::moho::func_UserUnitGetStat_LuaFuncDef();
      (void)::moho::func_UserUnitIsStunned_LuaFuncDef();
      (void)::moho::func_UserUnitGetCustomName_LuaFuncDef();
      (void)::moho::func_UserUnitHasSelectionSet_LuaFuncDef();
      (void)::moho::func_UserUnitIsIdle_LuaFuncDef();
      (void)::moho::func_UserUnitGetFocus_LuaFuncDef();
      (void)::moho::func_UserUnitGetGuardedEntity_LuaFuncDef();
      (void)::moho::func_UserUnitGetCreator_LuaFuncDef();
      (void)::moho::func_UserUnitGetPosition_LuaFuncDef();
      (void)::moho::func_UserUnitGetArmy_LuaFuncDef();
      (void)::moho::func_UserUnitGetEconData_LuaFuncDef();
      (void)::moho::func_UserUnitGetCommandQueue_LuaFuncDef();
      (void)::moho::func_UserUnitSetSelectionBracketPositionOverride_LuaFuncDef();
      (void)::moho::func_UserUnitClearSelectionBracketPositionOverride_LuaFuncDef();
      (void)::moho::func_UserUnitGetMissileInfo_LuaFuncDef();
      (void)::moho::func_SetCurrentFactoryForQueueDisplay_LuaFuncDef();
      (void)::moho::func_GetBlueprintUser_LuaFuncDef();
    }
  };

  const UserUnitLuaFuncDefBootstrap gUserUnitLuaFuncDefBootstrap{};
} // namespace
