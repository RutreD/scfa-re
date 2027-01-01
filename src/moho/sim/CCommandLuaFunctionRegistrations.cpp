// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/ScrLuaUserData.h"
#include <utility>
#include "legacy/math/X87Math.h"
#include "moho/sim/CCommandLuaFunctionRegistrations.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/algorithms/Sort.h"
#include "legacy/containers/Set.h"
#include "lua/LuaTableIterator.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiFormationDBImpl.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiTransport.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/client/Localization.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/console/CConCommand.h"
#include "moho/console/CConFunc.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/SOCellPos.h"
#include "scfa/core/containers/String.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_Color.h"
#include "moho/math/Vector3f.h"
#include "moho/resource/blueprints/RUnitBlueprintCapabilityEnums.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/script/CScriptEvent.h"
#include "moho/script/CScriptObject.h"
#include "moho/entity/Entity.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/ISTIDriver.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimDriver.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/WeakObject.h"
#include "moho/sim/COGrid.h"
#include "moho/math/AxisAlignedBounds.h"
#include "moho/collision/CColPrimitiveBox3f.h"
#include "moho/math/Box3.h"

namespace moho
{
  class CUnitCommand;
  struct SSTICommandIssueData;
  template <class T>
  class EntitySetTemplate;
  class Sim;

  [[nodiscard]] CUnitCommand* IssueCommandToSelectedUnits(
    Sim* sim,
    EntitySetTemplate<Unit>& selectedUnits,
    const SSTICommandIssueData& commandIssueData,
    bool clearQueue
  );
} // namespace moho

namespace
{
  constexpr const char* kInvalidUnitSetError = "Invalid unit set in %s; wanted a table but found a %s";
  constexpr const char* kExpectedGameObjectError = "A game object is required. (Did you use '.' where ':' belongs?)";
  constexpr const char* kIncorrectGameObjectTypeError =
    "Wrong type of game object.  (Did you call it using '.' instead of ':'?)";
  constexpr const char* kIsCommandDoneName = "IsCommandDone";
  constexpr const char* kIsCommandDoneHelpText = "IsCommandDone";
  constexpr const char* kIssueClearCommandsName = "IssueClearCommands";
  constexpr const char* kIssueClearCommandsHelpText = "IssueClearCommands";
  constexpr const char* kIssueStopName = "IssueStop";
  constexpr const char* kIssueStopHelpText = "IssueStop";
  constexpr const char* kIssuePauseName = "IssuePause";
  constexpr const char* kIssuePauseHelpText = "IssuePause";
  constexpr const char* kIssueOverChargeName = "IssueOverCharge";
  constexpr const char* kIssueOverChargeHelpText = "IssueOverCharge";
  constexpr const char* kIssueDiveName = "IssueDive";
  constexpr const char* kIssueDiveHelpText = "IssueDive";
  constexpr const char* kIssueFactoryRallyPointName = "IssueFactoryRallyPoint";
  constexpr const char* kIssueFactoryRallyPointHelpText = "IssueFactoryRallyPoint";
  constexpr const char* kIssueClearFactoryCommandsName = "IssueClearFactoryCommands";
  constexpr const char* kIssueClearFactoryCommandsHelpText = "IssueClearFactoryCommands";
  constexpr const char* kCoordinateAttacksName = "CoordinateAttacks";
  constexpr const char* kCoordinateAttacksHelpText = "CoordinateAttacks";
  constexpr const char* kIssueSiloBuildTacticalHelpText = "IssueSiloBuildTactical";
  constexpr const char* kIssueSiloBuildNukeHelpText = "IssueSiloBuildNuke";
  constexpr const char* kIssueMoveOffFactoryHelpText = "IssueMoveOffFactory";
  constexpr const char* kIssueFormMoveHelpText = "IssueFormMove";
  constexpr const char* kIssueAggressiveMoveHelpText = "IssueAggressiveMove";
  constexpr const char* kIssueFormAggressiveMoveHelpText = "IssueFormAggressiveMove";
  constexpr const char* kIssueFormAttackHelpText = "IssueFormAttack";
  constexpr const char* kIssueFormPatrolHelpText = "IssueFormPatrol";
  constexpr const char* kIssueTransportLoadHelpText = "IssueTransportLoad";
  constexpr const char* kIssueGuardHelpText = "IssueGuard";
  constexpr const char* kIssueMoveHelpText = "IssueMove";
  constexpr const char* kIssueNukeHelpText = "IssueNuke";
  constexpr const char* kIssueTacticalHelpText = "IssueTactical";
  constexpr const char* kIssueTeleportHelpText = "IssueTeleport";
  constexpr const char* kIssueTeleportToBeaconHelpText = "IssueTeleportToBeacon";
  constexpr const char* kIssueTransportUnloadHelpText = "IssueTransportUnload";
  constexpr const char* kIssueFactoryAssistHelpText = "IssueFactoryAssist";
  constexpr const char* kIssueAttackHelpText = "IssueAttack";
  constexpr const char* kIssuePatrolHelpText = "IssuePatrol";
  constexpr const char* kIssueFerryHelpText = "IssueFerry";
  constexpr const char* kIssueRepairHelpText = "IssueRepair";
  constexpr const char* kIssueReclaimHelpText = "IssueReclaim";
  constexpr const char* kIssueCaptureHelpText = "IssueCapture";
  constexpr const char* kIssueSacrificeHelpText = "IssueSacrifice";
  constexpr const char* kIssueScriptHelpText = "IssueScript";
  constexpr const char* kIssueKillSelfHelpText = "IssueKillSelf";
  constexpr const char* kIssueDestroySelfHelpText = "IssueDestroySelf";
  constexpr const char* kIssueUpgradeHelpText = "IssueUpgrade";
  constexpr const char* kIssueBuildFactoryHelpText = "IssueBuildFactory";
  /**
   * Used by the build-count argument parser shared by IssueBuildFactory (and
   * sibling Lua build callbacks).
   */
  constexpr const char* kLuaInvalidCountWarning = "Invalid count in %s; wanted a number but found a %s";
  constexpr const char* kIssueMoveOffFactoryInvalidTargetError =
    "IssueMoveOffFactory: The given target point is invalid.";
  constexpr const char* kIssueMoveInvalidTargetError = "IssueMove: The given target point is invalid.";
  constexpr const char* kIssueFormMoveInvalidTargetError = "IssueFormMove: The given target point is invalid.";
  constexpr const char* kIssueGuardInvalidTargetError = "IssueMoveOffFactory: The given target point is invalid.";
  constexpr const char* kIssuePatrolInvalidTargetError = "IssuePatrol: The given target point is invalid.";
  constexpr const char* kIssueFerryInvalidTargetError = "IssueFerry: The given target point is invalid.";
  constexpr const char* kIssueAggressiveMoveInvalidTargetError =
    "IssueAggressiveMove: The given target point is invalid.";
  constexpr const char* kIssueFormAggressiveMoveInvalidTargetError =
    "IssueFormAggressiveMove: The given target point is invalid.";
  constexpr const char* kIssueFormAttackInvalidTargetError = "IssueFormAttack: Passed in an invalid target point.";
  constexpr const char* kIssueFormPatrolInvalidTargetError = "IssueFormPatrol: The given target point is invalid.";
  constexpr const char* kIssueTransportLoadAttachedError =
    "IssueTransportLoad: Some of the units are already attached to something.";
  constexpr const char* kIssueTransportLoadNoUnitsError = "IssueTransportLoad: Unable to find any units to load";
  constexpr float kDegreesToRadians = 0.017453292f;
  constexpr const char* kIssueTransportUnloadSpecificHelpText = "IssueTransportUnloadSpecific";
  constexpr std::int32_t kGroundTargetEntitySentinel = -0x10000000;
  constexpr const char* kIssueBuildMobileName = "IssueBuildMobile";
  constexpr const char* kInvalidCellListError = "Invalid list of cells in %s; wanted a table but found a %s";
  constexpr const char* kInvalidCellError = "Invalid cell in %s; wanted a two element table but found a %s";

  [[nodiscard]] moho::Unit* GetUnitOptionalForIssue(
    const LuaPlus::LuaObject& unitObject,
    LuaPlus::LuaState* state
  )
  {
    moho::CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(unitObject);
    if (!scriptObjectSlot) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kExpectedGameObjectError);
      return nullptr;
    }

    moho::CScriptObject* const scriptObject = *scriptObjectSlot;
    if (!scriptObject) {
      return nullptr;
    }

    const scfa::RRef sourceRef = moho::SCR_MakeScriptObjectRef(scriptObject);
    const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<moho::Unit>());
    if (!upcast.mObj) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
      return nullptr;
    }

    return static_cast<moho::Unit*>(upcast.mObj);
  }

  [[nodiscard]] moho::CUnitCommand* GetUnitCommandOptionalForIssue(
    const LuaPlus::LuaObject& commandObject,
    LuaPlus::LuaState* state
  )
  {
    moho::CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(commandObject);
    if (!scriptObjectSlot) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kExpectedGameObjectError);
      return nullptr;
    }

    moho::CScriptObject* const scriptObject = *scriptObjectSlot;
    if (!scriptObject) {
      return nullptr;
    }

    const scfa::RRef sourceRef = moho::SCR_MakeScriptObjectRef(scriptObject);
    const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<moho::CUnitCommand>());
    if (!upcast.mObj) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
      return nullptr;
    }

    return static_cast<moho::CUnitCommand*>(upcast.mObj);
  }

  /**
   * Reads one Lua unit-list table and collects only live `Unit*` entries into
   * the destination unit set.
   */
  void CollectLiveUnitsFromLuaTable(
    moho::UnitSet& outUnits,
    LuaPlus::LuaState* state,
    LuaPlus::LuaStackObject& listObjectArg,
    const char* helpText
  )
  {
    LuaPlus::LuaObject unitListObject(listObjectArg);
    if (!unitListObject.IsTable()) {
      const char* const unitListTypeName = unitListObject.TypeName();
      LuaPlus::LuaState::Error(state, kInvalidUnitSetError, helpText, unitListTypeName);
    }

    outUnits.Clear();
    const int unitCount = unitListObject.GetCount();
    for (int unitIndex = 1; unitIndex <= unitCount; ++unitIndex) {
      const LuaPlus::LuaObject unitObject = unitListObject[unitIndex];
      moho::Unit* const unit = GetUnitOptionalForIssue(unitObject, state);
      if (unit && !unit->IsDead()) {
        outUnits.Add(unit);
      }
    }
  }

  /**
   * Coerces one Lua stack argument to a non-negative integer count.
   */
  [[nodiscard]] int ResolveBuildCountArgument(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaStackObject countObject,
    const char* const functionName
  )
  {
    lua_State* const rawState = countObject.m_state ? countObject.m_state->m_state : nullptr;
    if (rawState == nullptr) {
      return 0;
    }

    if (lua_type(rawState, countObject.m_stackIndex) != LUA_TNUMBER) {
      const LuaPlus::LuaObject countValue(countObject);
      LuaPlus::LuaState::Error(state, kLuaInvalidCountWarning, functionName, countValue.TypeName());
    }

    if (lua_type(rawState, countObject.m_stackIndex) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&countObject, "integer");
    }

    return fa::TruncateToInt(lua_tonumber(rawState, countObject.m_stackIndex));
  }

  /**
   * Walks every live `Unit*` in `sourceUnits`, keeps only units whose blueprint command-caps intersect `requiredCaps`
   * AND whose `AiBuilder` reports `BuilderIsFactory()`, and appends each survivor to `outFactoryUnits`.
   */
  [[nodiscard]] bool FilterFactoryUnitsByCommandCap(
    const moho::UnitSet& sourceUnits,
    moho::EntitySetTemplate<moho::Unit>& outFactoryUnits,
    const std::uint32_t requiredCaps
  )
  {
    for (moho::Unit* const unit : sourceUnits) {
      if (unit == nullptr) {
        continue;
      }

      if ((std::as_const(*unit).GetAttributes().commandCapsMask & requiredCaps) == 0u) {
        continue;
      }

      moho::IAiBuilder* const builder = unit->AiBuilder;
      if (builder == nullptr || !builder->BuilderIsFactory()) {
        continue;
      }

      (void)outFactoryUnits.Add(unit);
    }

    return !outFactoryUnits.Empty();
  }

  /**
   * Filters one source unit set by required command-cap mask, and applies the
   * factory mobility gate used by move/guard/patrol/ferry command lanes.
   */
  [[nodiscard]] bool ValidateIssueCommandUnits(
    const moho::UnitSet& sourceUnits,
    moho::UnitSet& outUnits,
    const moho::ERuleBPUnitCommandCaps requiredCaps
  )
  {
    outUnits.Clear();

    constexpr std::uint32_t kMoveGuardPatrolMask = static_cast<std::uint32_t>(moho::RULEUCC_Move) |
      static_cast<std::uint32_t>(moho::RULEUCC_Guard) | static_cast<std::uint32_t>(moho::RULEUCC_Patrol);
    constexpr std::uint32_t kFerryMask = static_cast<std::uint32_t>(moho::RULEUCC_Ferry);

    const std::uint32_t requestedMask = static_cast<std::uint32_t>(requiredCaps);
    const bool requiresFactoryMobilityGate = (requestedMask & (kMoveGuardPatrolMask | kFerryMask)) != 0u;

    for (moho::Unit* const unit : sourceUnits) {
      if (unit == nullptr) {
        continue;
      }

      if ((std::as_const(*unit).GetAttributes().commandCapsMask & requestedMask) == 0u) {
        continue;
      }

      if (requiresFactoryMobilityGate) {
        moho::IAiBuilder* const builder = unit->AiBuilder;
        const bool isStationaryFactory = (builder != nullptr) && builder->BuilderIsFactory() && !unit->IsMobile();
        if (isStationaryFactory) {
          continue;
        }
      }

      (void)outUnits.Add(unit);
    }

    return !outUnits.Empty();
  }

  void IssueSimpleUnitCommand(
    moho::Sim* const sim,
    const moho::UnitSet& units,
    const moho::EUnitCommandType commandType
  )
  {
    if (sim == nullptr) {
      return;
    }

    // The unit list goes straight to `UNIT_IssueCommand`, not through
    // `Sim::IssueCommand`. That path validates a player command id, which a
    // sim-issued order never has (`nextCommandId` is -1), so routing through it
    // dropped every one of these orders.
    moho::EntitySetTemplate<moho::Unit> selectedUnits(units);
    moho::SSTICommandIssueData commandIssueData(commandType);
    (void)moho::IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
  }

  [[nodiscard]] int ResolveFormationScriptIndex(
    moho::CAiFormationDBImpl* const formationDb,
    const char* const formationName,
    const moho::EntitySetTemplate<moho::Unit>& selectedUnits
  )
  {
    if (formationDb == nullptr || formationName == nullptr) {
      return -1;
    }

    // GetScriptIndex derives the formation bucket from the unit set's composition;
    // pass the set directly (type-erased) rather than punning a pointer through an
    // EFormationType lane.
    return formationDb->GetScriptIndex(formationName, &selectedUnits);
  }

  void PackFormCommandOrientationLanes(
    moho::SSTICommandIssueData& commandIssueData,
    const std::int32_t formationScriptIndex,
    const moho::math::Quaternionf& orientation
  )
  {
    // The formation script index, the whole orientation quaternion and 1.0f
    // go in. `mTarget2` keeps its default.
    commandIssueData.unk38 = formationScriptIndex;
    commandIssueData.mOri = orientation;
    commandIssueData.unk4C = 1.0f;
  }

  /**
   * Added in our engine implementation: the order without a formation that `commandType` is with one.
   */
  [[nodiscard]] moho::EUnitCommandType PlainCommandType(
    const moho::EUnitCommandType commandType
  )
  {
    switch (commandType) {
    case moho::EUnitCommandType::UNITCOMMAND_FormMove:
      return moho::EUnitCommandType::UNITCOMMAND_Move;
    case moho::EUnitCommandType::UNITCOMMAND_FormAggressiveMove:
      return moho::EUnitCommandType::UNITCOMMAND_AggressiveMove;
    case moho::EUnitCommandType::UNITCOMMAND_FormPatrol:
      return moho::EUnitCommandType::UNITCOMMAND_Patrol;
    case moho::EUnitCommandType::UNITCOMMAND_FormAttack:
      return moho::EUnitCommandType::UNITCOMMAND_Attack;
    default:
      return commandType;
    }
  }

  /**
   * The order of a formation script; without one, when the name is "NoFormation" or unknown, the plain order (nothing
   * was ordered then in games without `EScfaSimFix::UnitRuleFixes`).
   */
  [[nodiscard]] moho::SSTICommandIssueData FormCommandIssueData(
    const moho::EUnitCommandType commandType,
    const std::int32_t formationScriptIndex,
    const moho::math::Quaternionf& orientation,
    const moho::CAiTarget& target
  )
  {
    moho::SSTICommandIssueData commandIssueData(formationScriptIndex < 0 ? PlainCommandType(commandType) : commandType);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    if (formationScriptIndex >= 0) {
      PackFormCommandOrientationLanes(commandIssueData, formationScriptIndex, orientation);
    }
    return commandIssueData;
  }

  int IssueFormCommandWithFormation(
    LuaPlus::LuaState* const state,
    const char* const helpText,
    const char* const invalidTargetError,
    const moho::EUnitCommandType commandType,
    const moho::ERuleBPUnitCommandCaps requiredCaps
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 4, helpText);

    moho::UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, helpText);

    moho::UnitSet filteredUnits{};
    const bool hasEligibleUnits = ValidateIssueCommandUnits(sourceUnits, filteredUnits, requiredCaps);

    moho::Sim* const sim = lua_getglobaluserdata(rawState);
    if (sim == nullptr || sim->mFormationDB == nullptr) {
      return 0;
    }

    moho::EntitySetTemplate<moho::Unit> selectedUnits(filteredUnits);

    const LuaPlus::LuaStackObject formationNameArg(state, 3);
    const char* const formationName = lua_tostring(rawState, 3);
    if (formationName == nullptr) {
      formationNameArg.TypeError("string");
    }

    const int formationScriptIndex = ResolveFormationScriptIndex(sim->mFormationDB, formationName, selectedUnits);
    if (formationScriptIndex < 0 && !moho::SCFA_IsSimFixActive(moho::EScfaSimFix::UnitRuleFixes)) {
      return 0;
    }

    const LuaPlus::LuaStackObject rollArg(state, 4);
    if (lua_type(rawState, 4) != LUA_TNUMBER) {
      rollArg.TypeError("number");
    }
    const float rollRadians = static_cast<float>(lua_tonumber(rawState, 4)) * kDegreesToRadians;

    constexpr moho::math::Vector3f kYawAxis{0.0f, 1.0f, 0.0f};
    moho::math::Quaternionf orientation{};
    (void)moho::EulerRollToQuat(&kYawAxis, &orientation, rollRadians);

    if (!hasEligibleUnits) {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    moho::CAiTarget target{};
    // `CAiTarget::SetTarget(state, "IssueFactoryRallyPoint", arg)`, which takes
    // an entity userdata OR a bare three-element {x,y,z} table.
    // `SCR_FromLuaCopy_CAiTarget` only reads a `{Type=..., Position=...}`
    // table, so every shipped call that passes a plain position (e.g.
    // AIBehaviors.lua's `IssueAttack({unit}, unit:GetPosition())`) died on
    // GetString() of a nil `Type` field instead of issuing the order.
    target.SetTarget(state, helpText, LuaPlus::LuaStackObject(state, 2));
    if (!moho::IsValidVector3f(target.position) || target.targetType == moho::EAiTargetType::AITARGET_None) {
      LuaPlus::LuaState::Error(state, invalidTargetError);
    }

    const moho::SSTICommandIssueData commandIssueData =
      FormCommandIssueData(commandType, formationScriptIndex, orientation, target);

    moho::CUnitCommand* const issuedCommand =
      moho::IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    if (issuedCommand == nullptr) {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    issuedCommand->mLuaObj.PushStack(state);
    return 1;
  }

  int IssueFormCommandWithFormationNoResult(
    LuaPlus::LuaState* const state,
    const char* const helpText,
    const char* const invalidTargetError,
    const moho::EUnitCommandType commandType,
    const moho::ERuleBPUnitCommandCaps requiredCaps,
    const bool requireValidTargetVector
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 4, helpText);

    moho::UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, helpText);

    // As in `IssueFormCommandWithFormation`: the validation result is acted
    // on only after the formation and roll arguments have been read.
    moho::UnitSet filteredUnits{};
    const bool hasEligibleUnits = ValidateIssueCommandUnits(sourceUnits, filteredUnits, requiredCaps);

    moho::Sim* const sim = lua_getglobaluserdata(rawState);
    if (sim == nullptr || sim->mFormationDB == nullptr) {
      return 0;
    }

    moho::EntitySetTemplate<moho::Unit> selectedUnits(filteredUnits);

    const LuaPlus::LuaStackObject formationNameArg(state, 3);
    const char* const formationName = lua_tostring(rawState, 3);
    if (formationName == nullptr) {
      formationNameArg.TypeError("string");
    }

    const int formationScriptIndex = ResolveFormationScriptIndex(sim->mFormationDB, formationName, selectedUnits);
    if (formationScriptIndex < 0 && !moho::SCFA_IsSimFixActive(moho::EScfaSimFix::UnitRuleFixes)) {
      return 0;
    }

    const LuaPlus::LuaStackObject rollArg(state, 4);
    if (lua_type(rawState, 4) != LUA_TNUMBER) {
      rollArg.TypeError("number");
    }
    const float rollRadians = static_cast<float>(lua_tonumber(rawState, 4)) * kDegreesToRadians;

    constexpr moho::math::Vector3f kYawAxis{0.0f, 1.0f, 0.0f};
    moho::math::Quaternionf orientation{};
    (void)moho::EulerRollToQuat(&kYawAxis, &orientation, rollRadians);

    if (!hasEligibleUnits) {
      return 0;
    }

    moho::CAiTarget target{};
    // `CAiTarget::SetTarget(state, "IssueGuard", arg)`, which takes an entity
    // userdata OR a bare three-element {x,y,z} table.
    // `SCR_FromLuaCopy_CAiTarget` only reads a `{Type=..., Position=...}`
    // table, so every shipped call that passes a plain position (e.g.
    // AIBehaviors.lua's `IssueAttack({unit}, unit:GetPosition())`) died on
    // GetString() of a nil `Type` field instead of issuing the order.
    target.SetTarget(state, helpText, LuaPlus::LuaStackObject(state, 2));
    if (
      requireValidTargetVector &&
      (!moho::IsValidVector3f(target.position) || target.targetType == moho::EAiTargetType::AITARGET_None)
    ) {
      LuaPlus::LuaState::Error(state, invalidTargetError);
    }

    const moho::SSTICommandIssueData commandIssueData =
      FormCommandIssueData(commandType, formationScriptIndex, orientation, target);
    (void)moho::IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    return 0;
  }

  template <moho::CScrLuaInitForm* (*Target)()>
  [[nodiscard]] moho::CScrLuaInitForm* ForwardCommandLuaRegistrationThunk() noexcept
  {
    return Target();
  }
} // namespace

namespace moho
{
  int cfunc_IsCommandDone(lua_State* luaContext);
  int cfunc_IssueClearCommands(lua_State* luaContext);
  int cfunc_IssueStop(lua_State* luaContext);
  int cfunc_IssuePause(lua_State* luaContext);
  int cfunc_IssueMove(lua_State* luaContext);
  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueMoveOffFactoryL`.
   */
  int cfunc_IssueMoveOffFactory(lua_State* luaContext);
  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueFormMoveL`.
   */
  int cfunc_IssueFormMove(lua_State* luaContext);
  int cfunc_IssueGuard(lua_State* luaContext);
  int cfunc_IssueFactoryAssist(lua_State* luaContext);
  int cfunc_IssueAttack(lua_State* luaContext);
  int cfunc_IssueFormAttack(lua_State* luaContext);
  int cfunc_IssueFormAttackL(LuaPlus::LuaState* state);
  int cfunc_IssueNuke(lua_State* luaContext);
  int cfunc_IssueTactical(lua_State* luaContext);
  int cfunc_IssueTeleport(lua_State* luaContext);
  int cfunc_IssuePatrol(lua_State* luaContext);
  int cfunc_IssueFormPatrol(lua_State* luaContext);
  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueAggressiveMoveL`.
   */
  int cfunc_IssueAggressiveMove(lua_State* luaContext);
  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueFormAggressiveMoveL`.
   */
  int cfunc_IssueFormAggressiveMove(lua_State* luaContext);
  int cfunc_IssueFerry(lua_State* luaContext);
  int cfunc_IssueBuildMobile(lua_State* luaContext);
  int cfunc_IssueRepair(lua_State* luaContext);
  int cfunc_IssueSacrifice(lua_State* luaContext);
  int cfunc_IssueSacrificeL(LuaPlus::LuaState* state);
  int cfunc_IssueUpgrade(lua_State* luaContext);
  int cfunc_IssueScript(lua_State* luaContext);
  int cfunc_IssueScriptL(LuaPlus::LuaState* state);
  int cfunc_IssueReclaim(lua_State* luaContext);
  int cfunc_IssueReclaimL(LuaPlus::LuaState* state);
  int cfunc_IssueCapture(lua_State* luaContext);
  int cfunc_IssueCaptureL(LuaPlus::LuaState* state);
  int cfunc_IssueKillSelf(lua_State* luaContext);
  int cfunc_IssueDestroySelf(lua_State* luaContext);
  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueTransportLoadL`.
   */
  int cfunc_IssueTransportLoad(lua_State* luaContext);
  int cfunc_IssueTransportUnload(lua_State* luaContext);
  int cfunc_IssueTeleportToBeacon(lua_State* luaContext);
  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_IssueTransportUnloadSpecificL`.
   */
  int cfunc_IssueTransportUnloadSpecific(lua_State* luaContext);
  int cfunc_IssueBuildFactory(lua_State* luaContext);
  int cfunc_IssueOverCharge(lua_State* luaContext);
  int cfunc_IssueDive(lua_State* luaContext);
  int cfunc_IssueFactoryRallyPoint(lua_State* luaContext);
  int cfunc_IsCommandDoneL(LuaPlus::LuaState* state);
  int cfunc_IssueClearCommandsL(LuaPlus::LuaState* state);
  int cfunc_IssueStopL(LuaPlus::LuaState* state);
  int cfunc_IssuePauseL(LuaPlus::LuaState* state);
  int cfunc_IssueKillSelfL(LuaPlus::LuaState* state);
  int cfunc_IssueDestroySelfL(LuaPlus::LuaState* state);
  int cfunc_IssueOverChargeL(LuaPlus::LuaState* state);
  int cfunc_IssueUpgradeL(LuaPlus::LuaState* state);
  /**
   * Parses `(unitList, factoryBlueprintId, count)`, resolves the destination `RUnitBlueprint*` for the factory-build
   * target.
   */
  int cfunc_IssueBuildFactoryL(LuaPlus::LuaState* state);
  /**
   * Parses unit list + target args, issues a move command, and marks the
   * resulting command as the special move-off-factory lane.
   */
  int cfunc_IssueMoveOffFactoryL(LuaPlus::LuaState* state);
  /**
   * Parses `(unitList, target, formationName, orientationDegrees)`, resolves formation-script/orientation payload
   * lanes, and issues one `UNITCOMMAND_FormMove`.
   */
  int cfunc_IssueFormMoveL(LuaPlus::LuaState* state);
  int cfunc_IssueTacticalL(LuaPlus::LuaState* state);
  int cfunc_IssueNukeL(LuaPlus::LuaState* state);
  int cfunc_IssueMoveL(LuaPlus::LuaState* state);
  int cfunc_IssueTeleportL(LuaPlus::LuaState* state);
  int cfunc_IssueDiveL(LuaPlus::LuaState* state);
  int cfunc_IssueFactoryAssistL(LuaPlus::LuaState* state);
  int cfunc_IssueTransportUnloadL(LuaPlus::LuaState* state);
  int cfunc_IssueTeleportToBeaconL(LuaPlus::LuaState* state);
  int cfunc_IssuePatrolL(LuaPlus::LuaState* state);
  int cfunc_IssueFormPatrolL(LuaPlus::LuaState* state);
  /**
   * Parses unit list + target args and issues one aggressive-move command.
   */
  int cfunc_IssueAggressiveMoveL(LuaPlus::LuaState* state);
  /**
   * Parses `(unitList, target, formationName, orientationDegrees)`, resolves formation-script/orientation payload
   * lanes, and issues one `UNITCOMMAND_FormAggressiveMove`.
   */
  int cfunc_IssueFormAggressiveMoveL(LuaPlus::LuaState* state);
  /**
   * Builds one transport-load command set from selected units + transport
   * carrier, then issues `UNITCOMMAND_TransportLoadUnits`.
   */
  int cfunc_IssueTransportLoadL(LuaPlus::LuaState* state);
  /**
   * Filters transport cargo by category and issues
   * `UNITCOMMAND_TransportUnloadSpecificUnits` toward one target point.
   */
  int cfunc_IssueTransportUnloadSpecificL(LuaPlus::LuaState* state);

  /**
   * Shared Sim.cpp helper as UNIT_IssueCommand.
   */
  [[nodiscard]] CUnitCommand* IssueCommandToSelectedUnits(
    Sim* sim,
    EntitySetTemplate<Unit>& selectedUnits,
    const SSTICommandIssueData& commandIssueData,
    bool clearQueue
  );

  /**
   * Forwards `register_IssueClearCommands_LuaFuncDef` to `func_IssueClearCommands_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueClearCommands_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueClearCommands_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueStop_LuaFuncDef` to `func_IssueStop_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueStop_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueStop_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueOverCharge_LuaFuncDef` to `func_IssueOverCharge_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueOverCharge_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueOverCharge_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueDive_LuaFuncDef` to `func_IssueDive_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueDive_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueDive_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueFactoryRallyPoint_LuaFuncDef` to `func_IssueFactoryRallyPoint_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueFactoryRallyPoint_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueFactoryRallyPoint_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueClearFactoryCommands_LuaFuncDef` to `func_IssueClearFactoryCommands_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueClearFactoryCommands_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueClearFactoryCommands_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueFormMove_LuaFuncDef` to `func_IssueFormMove_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueFormMove_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueFormMove_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueAttack_LuaFuncDef` to `func_IssueAttack_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueAttack_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueAttack_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueFormAttack_LuaFuncDef` to `func_IssueFormAttack_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueFormAttack_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueFormAttack_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueSiloBuildTactical_LuaFuncDef` to `func_IssueSiloBuildTactical_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueSiloBuildTactical_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueSiloBuildTactical_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueSiloBuildNuke_LuaFuncDef` to `func_IssueSiloBuildNuke_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueSiloBuildNuke_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueSiloBuildNuke_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueNuke_LuaFuncDef` to `func_IssueNuke_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueNuke_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueNuke_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueTactical_LuaFuncDef` to `func_IssueTactical_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueTactical_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueTactical_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssuePatrol_LuaFuncDef` to `func_IssuePatrol_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssuePatrol_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssuePatrol_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueFormPatrol_LuaFuncDef` to `func_IssueFormPatrol_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueFormPatrol_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueFormPatrol_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueFormAggressiveMove_LuaFuncDef` to `func_IssueFormAggressiveMove_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueFormAggressiveMove_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueFormAggressiveMove_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueFerry_LuaFuncDef` to `func_IssueFerry_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueFerry_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueFerry_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueRepair_LuaFuncDef` to `func_IssueRepair_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueRepair_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueRepair_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueSacrifice_LuaFuncDef` to `func_IssueSacrifice_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueSacrifice_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueSacrifice_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueUpgrade_LuaFuncDef` to `func_IssueUpgrade_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueUpgrade_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueUpgrade_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueScript_LuaFuncDef` to `func_IssueScript_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueScript_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueScript_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueReclaim_LuaFuncDef` to `func_IssueReclaim_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueReclaim_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueReclaim_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueKillSelf_LuaFuncDef` to `func_IssueKillSelf_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueKillSelf_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueKillSelf_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueDestroySelf_LuaFuncDef` to `func_IssueDestroySelf_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueDestroySelf_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueDestroySelf_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueTransportUnload_LuaFuncDef` to `func_IssueTransportUnload_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueTransportUnload_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueTransportUnload_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueTeleportToBeacon_LuaFuncDef` to `func_IssueTeleportToBeacon_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueTeleportToBeacon_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueTeleportToBeacon_LuaFuncDef>();
  }

  /**
   * Forwards `register_IssueBuildFactory_LuaFuncDef` to `func_IssueBuildFactory_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueBuildFactory_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_IssueBuildFactory_LuaFuncDef>();
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_IsCommandDoneL`.
   */
  int cfunc_IsCommandDone(
    lua_State* const luaContext
  )
  {
    return cfunc_IsCommandDoneL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Checks one optional command handle and returns true when the command is
   * null/expired.
   */
  int cfunc_IsCommandDoneL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kIsCommandDoneHelpText);

    const LuaPlus::LuaObject commandObject(LuaPlus::LuaStackObject(state, 1));
    CUnitCommand* const command = GetUnitCommandOptionalForIssue(commandObject, state);
    lua_pushboolean(state->m_state, command == nullptr);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IssueClearCommandsL`.
   */
  int cfunc_IssueClearCommands(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueClearCommandsL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Clears command queues for one unit-table argument and stops active attacker
   * state per unit.
   */
  int cfunc_IssueClearCommandsL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kIssueClearCommandsHelpText);

    UnitSet units{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(units, state, unitListArg, kIssueClearCommandsHelpText);

    for (Unit* const unit : units) {
      if (unit == nullptr) {
        continue;
      }

      if (unit->CommandQueue != nullptr) {
        unit->CommandQueue->ClearCommandQueue();
      }

      if (unit->AiAttacker != nullptr) {
        unit->AiAttacker->Stop();
      }
    }

    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_IssueStopL`.
   */
  int cfunc_IssueStop(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueStopL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_IssuePauseL`.
   */
  int cfunc_IssuePause(
    lua_State* const luaContext
  )
  {
    return cfunc_IssuePauseL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one unit-list argument and issues one `UNITCOMMAND_Stop` command
   * through the active sim command sink.
   */
  int cfunc_IssueStopL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kIssueStopHelpText);

    UnitSet units{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(units, state, unitListArg, kIssueStopHelpText);

    Sim* const sim = lua_getglobaluserdata(rawState);
    IssueSimpleUnitCommand(sim, units, EUnitCommandType::UNITCOMMAND_Stop);
    return 0;
  }

  /**
   * Resolves one unit-list argument and issues one `UNITCOMMAND_Pause`
   * command through the active sim command sink.
   */
  int cfunc_IssuePauseL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kIssuePauseHelpText);

    UnitSet units{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(units, state, unitListArg, kIssuePauseHelpText);

    Sim* const sim = lua_getglobaluserdata(rawState);
    IssueSimpleUnitCommand(sim, units, EUnitCommandType::UNITCOMMAND_Pause);
    return 0;
  }

  namespace
  {

  } // namespace

  namespace
  {

  } // namespace

  /**
   * Publishes global Lua binder `IsCommandDone`.
   */
  CScrLuaInitForm* func_IsCommandDone_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kIsCommandDoneName,
      &moho::cfunc_IsCommandDone,
      nullptr,
      "<global>",
      kIsCommandDoneHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueClearCommands`.
   */
  CScrLuaInitForm* func_IssueClearCommands_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kIssueClearCommandsName,
      &moho::cfunc_IssueClearCommands,
      nullptr,
      "<global>",
      kIssueClearCommandsHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueStop`.
   */
  CScrLuaInitForm* func_IssueStop_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), kIssueStopName, &moho::cfunc_IssueStop, nullptr, "<global>", kIssueStopHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssuePause`.
   */
  CScrLuaInitForm* func_IssuePause_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), kIssuePauseName, &moho::cfunc_IssuePause, nullptr, "<global>", kIssuePauseHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueOverCharge`.
   */
  CScrLuaInitForm* func_IssueOverCharge_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kIssueOverChargeName,
      &moho::cfunc_IssueOverCharge,
      nullptr,
      "<global>",
      kIssueOverChargeHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueDive`.
   */
  CScrLuaInitForm* func_IssueDive_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), kIssueDiveName, &moho::cfunc_IssueDive, nullptr, "<global>", kIssueDiveHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueFactoryRallyPoint`.
   */
  CScrLuaInitForm* func_IssueFactoryRallyPoint_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kIssueFactoryRallyPointName,
      &moho::cfunc_IssueFactoryRallyPoint,
      nullptr,
      "<global>",
      kIssueFactoryRallyPointHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueClearFactoryCommands`.
   */
  CScrLuaInitForm* func_IssueClearFactoryCommands_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kIssueClearFactoryCommandsName,
      &moho::cfunc_IssueClearFactoryCommands,
      nullptr,
      "<global>",
      kIssueClearFactoryCommandsHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueMove`.
   */
  CScrLuaInitForm* func_IssueMove_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueMove", &moho::cfunc_IssueMove, nullptr, "<global>", "IssueMove"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueMoveOffFactory`.
   */
  CScrLuaInitForm* func_IssueMoveOffFactory_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueMoveOffFactory",
      &moho::cfunc_IssueMoveOffFactory,
      nullptr,
      "<global>",
      "IssueMoveOffFactory"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueFormMove`.
   */
  CScrLuaInitForm* func_IssueFormMove_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueFormMove", &moho::cfunc_IssueFormMove, nullptr, "<global>", "IssueFormMove"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueGuard`.
   */
  CScrLuaInitForm* func_IssueGuard_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueGuard", &moho::cfunc_IssueGuard, nullptr, "<global>", "IssueGuard"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueFactoryAssist`.
   */
  CScrLuaInitForm* func_IssueFactoryAssist_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueFactoryAssist",
      &moho::cfunc_IssueFactoryAssist,
      nullptr,
      "<global>",
      "IssueFactoryAssist"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueAttack`.
   */
  CScrLuaInitForm* func_IssueAttack_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueAttack", &moho::cfunc_IssueAttack, nullptr, "<global>", "IssueAttack"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueFormAttack`.
   */
  CScrLuaInitForm* func_IssueFormAttack_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueFormAttack", &moho::cfunc_IssueFormAttack, nullptr, "<global>", "IssueFormAttack"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueSiloBuildTactical`.
   */
  CScrLuaInitForm* func_IssueSiloBuildTactical_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueSiloBuildTactical",
      &moho::cfunc_IssueSiloBuildTactical,
      nullptr,
      "<global>",
      "IssueSiloBuildTactical"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueSiloBuildNuke`.
   */
  CScrLuaInitForm* func_IssueSiloBuildNuke_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueSiloBuildNuke",
      &moho::cfunc_IssueSiloBuildNuke,
      nullptr,
      "<global>",
      "IssueSiloBuildNuke"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueNuke`.
   */
  CScrLuaInitForm* func_IssueNuke_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueNuke", &moho::cfunc_IssueNuke, nullptr, "<global>", "IssueNuke"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueTactical`.
   */
  CScrLuaInitForm* func_IssueTactical_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueTactical", &moho::cfunc_IssueTactical, nullptr, "<global>", "IssueTactical"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueTeleport`.
   */
  CScrLuaInitForm* func_IssueTeleport_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueTeleport", &moho::cfunc_IssueTeleport, nullptr, "<global>", "IssueTeleport"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssuePatrol`.
   */
  CScrLuaInitForm* func_IssuePatrol_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssuePatrol", &moho::cfunc_IssuePatrol, nullptr, "<global>", "IssuePatrol"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueFormPatrol`.
   */
  CScrLuaInitForm* func_IssueFormPatrol_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueFormPatrol", &moho::cfunc_IssueFormPatrol, nullptr, "<global>", "IssueFormPatrol"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueAggressiveMove`.
   */
  CScrLuaInitForm* func_IssueAggressiveMove_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueAggressiveMove",
      &moho::cfunc_IssueAggressiveMove,
      nullptr,
      "<global>",
      "IssueAggressiveMove"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueFormAggressiveMove`.
   */
  CScrLuaInitForm* func_IssueFormAggressiveMove_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueFormAggressiveMove",
      &moho::cfunc_IssueFormAggressiveMove,
      nullptr,
      "<global>",
      "IssueFormAggressiveMove"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueFerry`.
   */
  CScrLuaInitForm* func_IssueFerry_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueFerry", &moho::cfunc_IssueFerry, nullptr, "<global>", "IssueFerry"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueBuildMobile`.
   */
  CScrLuaInitForm* func_IssueBuildMobile_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueBuildMobile",
      &moho::cfunc_IssueBuildMobile,
      nullptr,
      "<global>",
      "IssueBuildMobile"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueRepair`.
   */
  CScrLuaInitForm* func_IssueRepair_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueRepair", &moho::cfunc_IssueRepair, nullptr, "<global>", "IssueRepair"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueSacrifice`.
   */
  CScrLuaInitForm* func_IssueSacrifice_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueSacrifice", &moho::cfunc_IssueSacrifice, nullptr, "<global>", "IssueSacrifice"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueUpgrade`.
   */
  CScrLuaInitForm* func_IssueUpgrade_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueUpgrade", &moho::cfunc_IssueUpgrade, nullptr, "<global>", "IssueUpgrade"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueScript`.
   */
  CScrLuaInitForm* func_IssueScript_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueScript", &moho::cfunc_IssueScript, nullptr, "<global>", "IssueScript"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueReclaim`.
   */
  CScrLuaInitForm* func_IssueReclaim_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueReclaim", &moho::cfunc_IssueReclaim, nullptr, "<global>", "IssueReclaim"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueCapture`.
   */
  CScrLuaInitForm* func_IssueCapture_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueCapture", &moho::cfunc_IssueCapture, nullptr, "<global>", "IssueCapture"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueKillSelf`.
   */
  CScrLuaInitForm* func_IssueKillSelf_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), "IssueKillSelf", &moho::cfunc_IssueKillSelf, nullptr, "<global>", "IssueKillSelf"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueDestroySelf`.
   */
  CScrLuaInitForm* func_IssueDestroySelf_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueDestroySelf",
      &moho::cfunc_IssueDestroySelf,
      nullptr,
      "<global>",
      "IssueDestroySelf"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueTransportLoad`.
   */
  CScrLuaInitForm* func_IssueTransportLoad_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueTransportLoad",
      &moho::cfunc_IssueTransportLoad,
      nullptr,
      "<global>",
      "IssueTransportLoad"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueTransportUnload`.
   */
  CScrLuaInitForm* func_IssueTransportUnload_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueTransportUnload",
      &moho::cfunc_IssueTransportUnload,
      nullptr,
      "<global>",
      "IssueTransportUnload"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueTeleportToBeacon`.
   */
  CScrLuaInitForm* func_IssueTeleportToBeacon_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueTeleportToBeacon",
      &moho::cfunc_IssueTeleportToBeacon,
      nullptr,
      "<global>",
      "IssueTeleportToBeacon"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueTransportUnloadSpecific`.
   */
  CScrLuaInitForm* func_IssueTransportUnloadSpecific_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueTransportUnloadSpecific",
      &moho::cfunc_IssueTransportUnloadSpecific,
      nullptr,
      "<global>",
      "IssueTransportUnloadSpecific"
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueBuildFactory`.
   */
  CScrLuaInitForm* func_IssueBuildFactory_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "IssueBuildFactory",
      &moho::cfunc_IssueBuildFactory,
      nullptr,
      "<global>",
      "IssueBuildFactory"
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_IssueClearFactoryCommandsL`.
   */
  int cfunc_IssueClearFactoryCommands(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueClearFactoryCommandsL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses one unit-list argument, filters dead/destroyed entries, and clears
   * each resolved unit's factory command queue.
   */
  int cfunc_IssueClearFactoryCommandsL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kIssueClearFactoryCommandsHelpText);

    UnitSet units{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(units, state, unitListArg, kIssueClearFactoryCommandsHelpText);

    for (Unit* unit : units) {
      IAiBuilder* const aiBuilder = unit ? unit->AiBuilder : nullptr;
      if (aiBuilder) {
        aiBuilder->BuilderClearFactoryCommandQueue();
      }
    }

    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueMoveOffFactoryL`.
   */
  int cfunc_IssueMoveOffFactory(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueMoveOffFactoryL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses one unit list and one target argument, issues a move command to the
   * filtered selection, and marks the command as move-off-factory when issued.
   */
  int cfunc_IssueMoveOffFactoryL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueMoveOffFactoryHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueMoveOffFactoryHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Move)) {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    // `CAiTarget::SetTarget`, exactly as `cfunc_IssueMoveL` does. The two
    // converters take different Lua shapes -- `SetTarget` accepts the bare
    // `{x,y,z}` vector every caller passes here, while `SCR_FromLuaCopy` wants a
    // `{Type=..., Position=...}` descriptor and leaves `targetType` at
    // `AITARGET_None` for anything else. With the wrong one, the very next line
    // raised "Passed in an invalid target point." on every call, and because a
    // Lua error unwinds past the rest of the callback, FactoryUnit:OnStopBuild
    // died one statement before its `ForkThread(self.FinishBuildThread, ...)`:
    // no roll-off, no `DetachAll`, so a finished unit stayed welded to the
    // factory and never took its move-off order.
    CAiTarget target{};
    target.SetTarget(state, kIssueMoveOffFactoryHelpText, LuaPlus::LuaStackObject(state, 2));
    if (!IsValidVector3f(target.position) || target.targetType == EAiTargetType::AITARGET_None) {
      LuaPlus::LuaState::Error(state, kIssueMoveOffFactoryInvalidTargetError);
    }

    Sim* const sim = lua_getglobaluserdata(rawState);
    if (sim == nullptr) {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Move);
    target.EncodeToSSTITarget(commandIssueData.mTarget);

    CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    if (issuedCommand == nullptr) {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    issuedCommand->mFactoryIssued = true;
    issuedCommand->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueFormMoveL`.
   */
  int cfunc_IssueFormMove(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueFormMoveL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target, formationName, orientationDegrees)`, resolves formation-script/orientation payload
   * lanes, and issues one `UNITCOMMAND_FormMove`.
   */
  int cfunc_IssueFormMoveL(
    LuaPlus::LuaState* const state
  )
  {
    return IssueFormCommandWithFormation(
      state,
      kIssueFormMoveHelpText,
      kIssueFormMoveInvalidTargetError,
      EUnitCommandType::UNITCOMMAND_FormMove,
      RULEUCC_Move
    );
  }

  /**
   * Resolves command objects from arg#1 table and links every command pair for
   * coordinated execution.
   */
  int cfunc_CoordinateAttacksL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kCoordinateAttacksHelpText);

    const LuaPlus::LuaObject commandListObject(LuaPlus::LuaStackObject(state, 1));
    fa::vector<CUnitCommand*> commands{};
    if (commandListObject.IsTable()) {
      const int commandCount = commandListObject.GetCount();
      for (int commandIndex = 1; commandIndex <= commandCount; ++commandIndex) {
        const LuaPlus::LuaObject commandObject = commandListObject[commandIndex];
        if (CUnitCommand* const command = SCR_FromLua_CUnitCommand(commandObject, state); command != nullptr) {
          commands.push_back(command);
        }
      }
    }

    for (std::size_t firstIndex = 0; firstIndex + 1 < commands.size(); ++firstIndex) {
      CUnitCommand* const firstCommand = commands[firstIndex];
      for (std::size_t secondIndex = firstIndex + 1; secondIndex < commands.size(); ++secondIndex) {
        CUnitCommand* const secondCommand = commands[secondIndex];
        if (firstCommand != nullptr && secondCommand != nullptr) {
          secondCommand->CoordinateWith(firstCommand);
          firstCommand->CoordinateWith(secondCommand);
        }
      }
    }

    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CoordinateAttacksL`.
   */
  int cfunc_CoordinateAttacks(
    lua_State* const luaContext
  )
  {
    return cfunc_CoordinateAttacksL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes global Lua binder `CoordinateAttacks(commandList)`.
   */
  CScrLuaInitForm* func_CoordinateAttacks_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kCoordinateAttacksName,
      &moho::cfunc_CoordinateAttacks,
      nullptr,
      "<global>",
      kCoordinateAttacksHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueSiloBuildTacticalL`.
   */
  int cfunc_IssueSiloBuildTactical(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueSiloBuildTacticalL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses one unit-list argument, filters dead/destroyed entries, and queues
   * tactical silo ammo build on each resolved unit with a silo-build lane.
   */
  int cfunc_IssueSiloBuildTacticalL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kIssueSiloBuildTacticalHelpText);

    UnitSet units{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(units, state, unitListArg, kIssueSiloBuildTacticalHelpText);

    for (Unit* unit : units) {
      IAiSiloBuild* const aiSiloBuild = unit ? unit->AiSiloBuild : nullptr;
      if (aiSiloBuild) {
        (void)aiSiloBuild->SiloAddBuild(SILOTYPE_Tactical);
      }
    }

    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueSiloBuildNukeL`.
   */
  int cfunc_IssueSiloBuildNuke(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueSiloBuildNukeL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses one unit-list argument, filters dead/destroyed entries, and queues
   * nuke silo ammo build on each resolved unit with a silo-build lane.
   */
  int cfunc_IssueSiloBuildNukeL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kIssueSiloBuildNukeHelpText);

    UnitSet units{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(units, state, unitListArg, kIssueSiloBuildNukeHelpText);

    for (Unit* unit : units) {
      IAiSiloBuild* const aiSiloBuild = unit ? unit->AiSiloBuild : nullptr;
      if (aiSiloBuild) {
        (void)aiSiloBuild->SiloAddBuild(SILOTYPE_Nuke);
      }
    }

    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueTacticalL`.
   */
  int cfunc_IssueTactical(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueTacticalL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target)`, filters tactical-capable units, resolves the
   * target payload, and queues `UNITCOMMAND_Tactical` on the selection.
   */
  int cfunc_IssueTacticalL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueTacticalHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueTacticalHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Tactical)) {
      return 0;
    }

    CAiTarget target{};
    target.SetTarget(state, kIssueTacticalHelpText, LuaPlus::LuaStackObject(state, 2));

    Sim* const sim = lua_getglobaluserdata(rawState);

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Tactical);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueNukeL`.
   */
  int cfunc_IssueNuke(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueNukeL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target)`, filters nuke-capable units, resolves the
   * target payload, and queues `UNITCOMMAND_Nuke` on the selection.
   */
  int cfunc_IssueNukeL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueNukeHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueNukeHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Nuke)) {
      return 0;
    }

    CAiTarget target{};
    target.SetTarget(state, kIssueNukeHelpText, LuaPlus::LuaStackObject(state, 2));

    Sim* const sim = lua_getglobaluserdata(rawState);

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Nuke);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueTeleportL`.
   */
  int cfunc_IssueTeleport(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueTeleportL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target)`, filters teleport-capable units, resolves the
   * target payload, and queues `UNITCOMMAND_Teleport` on the selection.
   */
  int cfunc_IssueTeleportL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueTeleportHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueTeleportHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Teleport)) {
      return 0;
    }

    CAiTarget target{};
    target.SetTarget(state, kIssueTeleportHelpText, LuaPlus::LuaStackObject(state, 2));

    Sim* const sim = lua_getglobaluserdata(rawState);

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Teleport);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueMoveL`.
   */
  int cfunc_IssueMove(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueMoveL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target)`, filters move-capable units, validates the target point, issues `UNITCOMMAND_Move`, and
   * returns the created Lua command object (or `nil` when no command is issued).
   */
  int cfunc_IssueMoveL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueMoveHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueMoveHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Move)) {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    CAiTarget target{};
    target.SetTarget(state, kIssueMoveHelpText, LuaPlus::LuaStackObject(state, 2));
    if (!IsValidVector3f(target.position) || target.targetType == EAiTargetType::AITARGET_None) {
      LuaPlus::LuaState::Error(state, kIssueMoveInvalidTargetError);
    }

    Sim* const sim = lua_getglobaluserdata(rawState);

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Move);
    target.EncodeToSSTITarget(commandIssueData.mTarget);

    CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    if (issuedCommand == nullptr) {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    issuedCommand->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueDiveL`.
   */
  int cfunc_IssueDive(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueDiveL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses one `(unitList)` argument and queues `UNITCOMMAND_Dive` on the live units (no capability filter), returning
   * the created Lua command object or `nil` when no command is issued.
   */
  int cfunc_IssueDiveL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kIssueDiveHelpText);

    // The dive command object is constructed before the unit list is parsed.
    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Dive);

    UnitSet units{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(units, state, unitListArg, kIssueDiveHelpText);

    Sim* const sim = lua_getglobaluserdata(rawState);

    EntitySetTemplate<Unit> selectedUnits(units);

    CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    if (issuedCommand != nullptr) {
      issuedCommand->mLuaObj.PushStack(state);
    } else {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
    }
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueFactoryAssistL`.
   */
  int cfunc_IssueFactoryAssist(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueFactoryAssistL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, targetEntity)`, keeps only the factories able to guard, resolves the assist target entity, and
   * queues `UNITCOMMAND_Guard` on the filtered factories.
   */
  int cfunc_IssueFactoryAssistL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueFactoryAssistHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueFactoryAssistHelpText);

    EntitySetTemplate<Unit> selectedFactories{};
    if (!FilterFactoryUnitsByCommandCap(sourceUnits, selectedFactories, static_cast<std::uint32_t>(RULEUCC_Guard))) {
      return 0;
    }

    CAiTarget target{};
    const LuaPlus::LuaObject targetObject(LuaPlus::LuaStackObject(state, 2));
    Entity* const assistTarget = SCR_FromLua_Entity(targetObject, state);
    target.UpdateTarget(assistTarget);

    Sim* const sim = lua_getglobaluserdata(rawState);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Guard);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    (void)IssueCommandToSelectedUnits(sim, selectedFactories, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueTransportUnloadL`.
   */
  int cfunc_IssueTransportUnload(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueTransportUnloadL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target)`, filters transport-capable units, resolves the target to a ground-gun position, and
   * queues `UNITCOMMAND_TransportUnloadUnits` on the selection.
   */
  int cfunc_IssueTransportUnloadL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueTransportUnloadHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueTransportUnloadHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Transport)) {
      return 0;
    }

    CAiTarget target{};
    target.SetTarget(state, kIssueTransportUnloadHelpText, LuaPlus::LuaStackObject(state, 2));
    const moho::math::Vector3f groundPosition = target.GetTargetPosGun(false);

    Sim* const sim = lua_getglobaluserdata(rawState);

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_TransportUnloadUnits);
    commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Ground;
    commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(kGroundTargetEntitySentinel);
    commandIssueData.mTarget.mPos = groundPosition;
    (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueTeleportToBeaconL`.
   */
  int cfunc_IssueTeleportToBeacon(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueTeleportToBeaconL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target)`, filters transport-capable units, resolves the target payload, and queues
   * `UNITCOMMAND_TransportUnloadUnits` on the selection.
   */
  int cfunc_IssueTeleportToBeaconL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueTeleportToBeaconHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueTeleportToBeaconHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Transport)) {
      return 0;
    }

    CAiTarget target{};
    target.SetTarget(state, kIssueTeleportToBeaconHelpText, LuaPlus::LuaStackObject(state, 2));

    Sim* const sim = lua_getglobaluserdata(rawState);

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_TransportUnloadUnits);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_IssueFactoryRallyPointL`.
   */
  int cfunc_IssueFactoryRallyPoint(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueFactoryRallyPointL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target)`, filters factory-rally-capable units, issues
   * one factory command, and returns the created Lua command object on success.
   */
  int cfunc_IssueFactoryRallyPointL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueFactoryRallyPointHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueFactoryRallyPointHelpText);

    EntitySetTemplate<Unit> selectedFactories{};
    if (!FilterFactoryUnitsByCommandCap(sourceUnits, selectedFactories, static_cast<std::uint32_t>(RULEUCC_Move))) {
      return 0;
    }

    CAiTarget target{};
    // `CAiTarget::SetTarget(state, "IssueAttack", arg)`, which takes an entity
    // userdata OR a bare three-element {x,y,z} table.
    // `SCR_FromLuaCopy_CAiTarget` only reads a `{Type=..., Position=...}`
    // table, so every shipped call that passes a plain position (e.g.
    // AIBehaviors.lua's `IssueAttack({unit}, unit:GetPosition())`) died on
    // GetString() of a nil `Type` field instead of issuing the order.
    target.SetTarget(state, "IssueAttack", LuaPlus::LuaStackObject(state, 2));

    Sim* const sim = lua_getglobaluserdata(rawState);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Move);
    target.EncodeToSSTITarget(commandIssueData.mTarget);

    CUnitCommand* const issuedCommand =
      IssueFactoryCommandToSelectedUnits(sim, selectedFactories, commandIssueData, false);
    if (issuedCommand == nullptr) {
      return 0;
    }

    issuedCommand->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueGuardL`.
   */
  int cfunc_IssueGuard(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueGuardL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target)`, validates guard-capable units, and queues
   * `UNITCOMMAND_Guard` on selected units.
   */
  int cfunc_IssueGuardL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueGuardHelpText);

    CAiTarget target{};
    // `CAiTarget::SetTarget(state, "IssuePatrol", arg)`, which takes an entity
    // userdata OR a bare three-element {x,y,z} table.
    // `SCR_FromLuaCopy_CAiTarget` only reads a `{Type=..., Position=...}`
    // table, so every shipped call that passes a plain position (e.g.
    // AIBehaviors.lua's `IssueAttack({unit}, unit:GetPosition())`) died on
    // GetString() of a nil `Type` field instead of issuing the order.
    target.SetTarget(state, "IssuePatrol", LuaPlus::LuaStackObject(state, 2));
    if (!IsValidVector3f(target.position) || target.targetType == EAiTargetType::AITARGET_None) {
      LuaPlus::LuaState::Error(state, kIssueGuardInvalidTargetError);
    }

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueGuardHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Guard)) {
      return 0;
    }

    Sim* const sim = lua_getglobaluserdata(rawState);

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Guard);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueAttackL`.
   */
  int cfunc_IssueAttack(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueAttackL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target)`, filters attack-capable units, and returns the
   * issued command object or `nil` when command creation fails.
   */
  int cfunc_IssueAttackL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueAttackHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueAttackHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Attack)) {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    CAiTarget target{};
    // `CAiTarget::SetTarget(state, "IssueFerry", arg)`, which takes an entity
    // userdata OR a bare three-element {x,y,z} table.
    // `SCR_FromLuaCopy_CAiTarget` only reads a `{Type=..., Position=...}`
    // table, so every shipped call that passes a plain position (e.g.
    // AIBehaviors.lua's `IssueAttack({unit}, unit:GetPosition())`) died on
    // GetString() of a nil `Type` field instead of issuing the order.
    target.SetTarget(state, "IssueFerry", LuaPlus::LuaStackObject(state, 2));

    Sim* const sim = lua_getglobaluserdata(rawState);

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Attack);
    target.EncodeToSSTITarget(commandIssueData.mTarget);

    CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    if (issuedCommand == nullptr) {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    issuedCommand->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueFormAttackL`.
   */
  int cfunc_IssueFormAttack(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueFormAttackL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target, formationName, orientationDegrees)`, resolves formation-script/orientation payload
   * lanes, and issues one `UNITCOMMAND_FormAttack`.
   */
  int cfunc_IssueFormAttackL(
    LuaPlus::LuaState* const state
  )
  {
    return IssueFormCommandWithFormationNoResult(
      state,
      kIssueFormAttackHelpText,
      kIssueFormAttackInvalidTargetError,
      EUnitCommandType::UNITCOMMAND_FormAttack,
      RULEUCC_Attack,
      false
    );
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssuePatrolL`.
   */
  int cfunc_IssuePatrol(
    lua_State* const luaContext
  )
  {
    return cfunc_IssuePatrolL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target)`, validates patrol-capable units and target,
   * and queues `UNITCOMMAND_Patrol`.
   */
  int cfunc_IssuePatrolL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssuePatrolHelpText);

    CAiTarget target{};
    // `CAiTarget::SetTarget(state, "IssueAggressiveMove", arg)`, which takes an
    // entity userdata OR a bare three-element {x,y,z} table.
    // `SCR_FromLuaCopy_CAiTarget` only reads a `{Type=..., Position=...}`
    // table, so every shipped call that passes a plain position (e.g.
    // AIBehaviors.lua's `IssueAttack({unit}, unit:GetPosition())`) died on
    // GetString() of a nil `Type` field instead of issuing the order.
    target.SetTarget(state, "IssueAggressiveMove", LuaPlus::LuaStackObject(state, 2));
    if (!IsValidVector3f(target.position) || target.targetType == EAiTargetType::AITARGET_None) {
      LuaPlus::LuaState::Error(state, kIssuePatrolInvalidTargetError);
    }

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssuePatrolHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Patrol)) {
      return 0;
    }

    Sim* const sim = lua_getglobaluserdata(rawState);

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Patrol);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueFormPatrolL`.
   */
  int cfunc_IssueFormPatrol(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueFormPatrolL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target, formationName, orientationDegrees)`, resolves formation-script/orientation payload
   * lanes, and issues one `UNITCOMMAND_FormPatrol`.
   */
  int cfunc_IssueFormPatrolL(
    LuaPlus::LuaState* const state
  )
  {
    return IssueFormCommandWithFormationNoResult(
      state,
      kIssueFormPatrolHelpText,
      kIssueFormPatrolInvalidTargetError,
      EUnitCommandType::UNITCOMMAND_FormPatrol,
      RULEUCC_Patrol,
      true
    );
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueFerryL`.
   */
  int cfunc_IssueFerry(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueFerryL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target)`, validates ferry-capable units and target,
   * and queues `UNITCOMMAND_Ferry`.
   */
  int cfunc_IssueFerryL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueFerryHelpText);

    CAiTarget target{};
    // `CAiTarget::SetTarget(state, <context>, arg)`, which takes an entity
    // userdata OR a bare three-element {x,y,z} table.
    // `SCR_FromLuaCopy_CAiTarget` only reads a `{Type=..., Position=...}`
    // table, so every shipped call that passes a plain position (e.g.
    // AIBehaviors.lua's `IssueAttack({unit}, unit:GetPosition())`) died on
    // GetString() of a nil `Type` field instead of issuing the order.
    target.SetTarget(state, "IssueFerry", LuaPlus::LuaStackObject(state, 2));
    if (!IsValidVector3f(target.position) || target.targetType == EAiTargetType::AITARGET_None) {
      LuaPlus::LuaState::Error(state, kIssueFerryInvalidTargetError);
    }

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueFerryHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Ferry)) {
      return 0;
    }

    Sim* const sim = lua_getglobaluserdata(rawState);

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Ferry);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    return 0;
  }

  /**
   * Parses a Lua `{ {x,z}, {x,z}, ... }` cell list into a vector of `SOCellPos` (x
   * = element[1], z = element[2]).
   */
  [[nodiscard]] fa::vector<SOCellPos> func_GetCells(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaStackObject cellListArg
  )
  {
    fa::vector<SOCellPos> cells{};

    lua_State* const rawState = cellListArg.m_state->m_state;
    if (lua_type(rawState, cellListArg.m_stackIndex) != LUA_TTABLE) {
      const LuaPlus::LuaObject listObject(cellListArg);
      LuaPlus::LuaState::Error(state, kInvalidCellListError, kIssueBuildMobileName, listObject.TypeName());
    }

    const int cellCount = lua_getn(rawState, cellListArg.m_stackIndex);
    for (int cellIndex = 1; cellIndex <= cellCount; ++cellIndex) {
      lua_rawgeti(rawState, cellListArg.m_stackIndex, cellIndex);
      const LuaPlus::LuaObject cellObject(LuaPlus::LuaStackObject(cellListArg.m_state, lua_gettop(rawState)));
      lua_settop(rawState, -2); // a long list would run past the end of the Lua stack

      if (!cellObject.IsTable() || cellObject.GetCount() != 2) {
        if (cellObject.IsTable()) {
          const fa::string describe = scfa::STR_Printf("table (%d items)", cellObject.GetCount());
          LuaPlus::LuaState::Error(state, kInvalidCellError, kIssueBuildMobileName, describe.c_str());
        } else {
          const LuaPlus::LuaObject listObject(cellListArg);
          LuaPlus::LuaState::Error(state, kInvalidCellError, kIssueBuildMobileName, listObject.TypeName());
        }
      }

      // Binary packs element[1] -> low int16 (x), element[2] -> high int16 (z).
      const std::int32_t x = cellObject[1].GetInteger();
      const std::int32_t z = cellObject[2].GetInteger();
      cells.push_back(SOCellPos{static_cast<std::int16_t>(x), static_cast<std::int16_t>(z)});
    }

    return cells;
  }

  /**
   * Lua `IssueBuildMobile(unitList, target, blueprintId, cellList, all)`. Resolves the build target world position and
   * the blueprint to build, parses the cell list.
   */
  int cfunc_IssueBuildMobileL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 5, kIssueBuildMobileName);

    // arg1: candidate builders.
    UnitSet candidateUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(candidateUnits, state, unitListArg, kIssueBuildMobileName);

    // arg2: build target -> resolved world position. `target`'s destructor unlinks
    // its weak entity link at scope exit (the .c tail weak-list loop is that dtor).
    CAiTarget target{};
    (void)target.SetTarget(state, kIssueBuildMobileName, LuaPlus::LuaStackObject(state, 2));
    const moho::math::Vector3f targetPos = target.GetTargetPosGun(false);

    // arg3: blueprint to build.
    RUnitBlueprint* const blueprint =
      ResolveUnitBlueprintFromLuaArgument(state, LuaPlus::LuaStackObject(state, 3), kIssueBuildMobileName);

    // arg4: cell list.
    const fa::vector<SOCellPos> cells = func_GetCells(state, LuaPlus::LuaStackObject(state, 4));

    if (blueprint == nullptr) {
      return 0;
    }

    // NaN sentinel: a real closest unit's squared distance always beats an
    // invalid sentinel via IsValidVector3f.
    static const moho::math::Vector3f kInvalidVec(scfa::NaN, scfa::NaN, scfa::NaN);

    Unit* closestUnit = nullptr;
    moho::math::Vector3f closestDelta = kInvalidVec;
    for (Unit* const candidate : candidateUnits) {
      const moho::math::Vector3f& unitPos = candidate->GetPosition();
      const bool buildable = candidate->CanBuild(blueprint);

      const float dx = unitPos.x - targetPos.x;
      const float dy = unitPos.y - targetPos.y;
      const float dz = unitPos.z - targetPos.z;
      const float candidateDistSq = dx * dx + dy * dy + dz * dz;
      // The stored delta is summed z, y, then x.
      const float closestDistSq =
        (closestDelta.z * closestDelta.z + closestDelta.y * closestDelta.y) + closestDelta.x * closestDelta.x;

      if (
        buildable && IsValidVector3f(unitPos) && (!IsValidVector3f(closestDelta) || candidateDistSq < closestDistSq)
      ) {
        closestDelta = moho::math::Vector3f(dx, dy, dz);
        closestUnit = candidate;
      }
    }

    if (closestUnit != nullptr) {
      EntitySetTemplate<Unit> selectedUnits{};
      (void)selectedUnits.Add(closestUnit);

      Sim* const sim = lua_getglobaluserdata(rawState);

      SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_BuildMobile);
      commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Ground;
      commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(kGroundTargetEntitySentinel);
      commandIssueData.mTarget.mPos = targetPos;
      commandIssueData.mBlueprint = blueprint;
      for (const SOCellPos& cell : cells) {
        commandIssueData.mCells.push_back(cell);
      }

      if (lua_toboolean(rawState, 5) != 0) {
        EntitySetTemplate<Unit> allUnits(candidateUnits);
        (void)IssueCommandToSelectedUnits(sim, allUnits, commandIssueData, false);
      } else {
        (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
      }
    }

    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueBuildMobileL`.
   */
  int cfunc_IssueBuildMobile(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueBuildMobileL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueOverChargeL`.
   */
  int cfunc_IssueOverCharge(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueOverChargeL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, targetEntity)`, filters Overcharge-capable units, then (when any workers remain) resolves the
   * target entity into a `CAiTarget`, encodes it into `SSTICommandIssueData::mTarget`.
   */
  int cfunc_IssueOverChargeL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueOverChargeHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueOverChargeHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Overcharge)) {
      return 0;
    }

    const LuaPlus::LuaObject targetObject(LuaPlus::LuaStackObject(state, 2));
    Entity* const targetEntity = SCR_FromLua_Entity(targetObject, state);

    CAiTarget target{};
    target.UpdateTarget(targetEntity);

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    Sim* const sim = lua_getglobaluserdata(rawState);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_OverCharge);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueRepairL`.
   */
  int cfunc_IssueRepair(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueRepairL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, targetEntity)`, filters Repair-capable units, then removes the target entity from the worker
   * selection (so a unit does not try to repair itself).
   */
  int cfunc_IssueRepairL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueRepairHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueRepairHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Repair)) {
      return 0;
    }

    const LuaPlus::LuaObject targetObject(LuaPlus::LuaStackObject(state, 2));
    Entity* const targetEntity = SCR_FromLua_Entity(targetObject, state);

    EntitySetTemplate<Unit> workerSelection(filteredUnits);

    // Drop the repair target itself out of the worker selection so a unit
    // does not get tasked to repair itself when the script passed the same
    // unit as both worker and target.
    (void)workerSelection.Remove(targetEntity);
    if (workerSelection.Empty()) {
      return 0;
    }

    CAiTarget target{};
    target.UpdateTarget(targetEntity);

    Sim* const sim = lua_getglobaluserdata(rawState);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Repair);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    (void)IssueCommandToSelectedUnits(sim, workerSelection, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueScriptL`.
   */
  int cfunc_IssueScript(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueScriptL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, scriptObject)`, gathers live units from the Lua table.
   */
  int cfunc_IssueScriptL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueScriptHelpText);

    UnitSet units{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(units, state, unitListArg, kIssueScriptHelpText);

    if (units.Empty()) {
      return 0;
    }

    EntitySetTemplate<Unit> selectedUnits(units);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Script);
    commandIssueData.mObject = LuaPlus::LuaStackObject(state, 2);

    Sim* const sim = lua_getglobaluserdata(rawState);
    (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueReclaimL`.
   */
  int cfunc_IssueReclaim(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueReclaimL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, targetEntity)`, filters Reclaim-capable units through `func_Validate_IssueCommand` with
   * `RULEUCC_Reclaim` (0x100000).
   */
  int cfunc_IssueReclaimL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueReclaimHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueReclaimHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Reclaim)) {
      return 0;
    }

    const LuaPlus::LuaObject targetObject(LuaPlus::LuaStackObject(state, 2));
    Entity* const targetEntity = SCR_FromLua_Entity(targetObject, state);

    EntitySetTemplate<Unit> workerSelection(filteredUnits);

    // Drop the reclaim target itself out of the worker selection so a unit does
    // not get tasked to reclaim itself when the script passed the same unit as
    // both worker and target.
    (void)workerSelection.Remove(targetEntity);

    CAiTarget target{};
    target.UpdateTarget(targetEntity);

    Sim* const sim = lua_getglobaluserdata(rawState);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Reclaim);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    (void)IssueCommandToSelectedUnits(sim, workerSelection, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueCaptureL`.
   */
  int cfunc_IssueCapture(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueCaptureL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, targetEntity)`, filters Capture-capable units through `func_Validate_IssueCommand` with
   * `RULEUCC_Capture` (0x80).
   */
  int cfunc_IssueCaptureL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueCaptureHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueCaptureHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Capture)) {
      return 0;
    }

    const LuaPlus::LuaObject targetObject(LuaPlus::LuaStackObject(state, 2));
    Entity* const targetEntity = SCR_FromLua_Entity(targetObject, state);

    EntitySetTemplate<Unit> workerSelection(filteredUnits);

    // Drop the capture target itself out of the worker selection so a unit
    // does not get tasked to capture itself when the script passed the same
    // unit as both worker and target. Like Reclaim (and unlike Repair), it
    // keeps issuing even when the resulting worker set is empty (the
    // per-unit dispatcher discards impossible commands at the unit level).
    (void)workerSelection.Remove(targetEntity);

    CAiTarget target{};
    target.UpdateTarget(targetEntity);

    Sim* const sim = lua_getglobaluserdata(rawState);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Capture);
    target.EncodeToSSTITarget(commandIssueData.mTarget);
    (void)IssueCommandToSelectedUnits(sim, workerSelection, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueSacrificeL`.
   */
  int cfunc_IssueSacrifice(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueSacrificeL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, targetEntity)`, filters Sacrifice-capable units through `func_Validate_IssueCommand` with
   * `RULEUCC_Sacrifice` (0x10000).
   */
  int cfunc_IssueSacrificeL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueSacrificeHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueSacrificeHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Sacrifice)) {
      return 0;
    }

    const LuaPlus::LuaObject targetObject(LuaPlus::LuaStackObject(state, 2));
    Entity* const targetEntity = SCR_FromLua_Entity(targetObject, state);

    EntitySetTemplate<Unit> workerSelection(filteredUnits);

    // Drop the sacrifice target itself out of the worker selection so a unit is
    // not tasked to sacrifice into itself when the script passed the same unit
    // as both worker and target. Unlike the sibling Capture/Reclaim callbacks,
    // Sacrifice only issues when a worker unit remains after the removal.
    (void)workerSelection.Remove(targetEntity);

    if (!workerSelection.Empty()) {
      CAiTarget target{};
      target.UpdateTarget(targetEntity);

      Sim* const sim = lua_getglobaluserdata(rawState);

      SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Sacrifice);
      target.EncodeToSSTITarget(commandIssueData.mTarget);
      (void)IssueCommandToSelectedUnits(sim, workerSelection, commandIssueData, false);
    }
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueKillSelfL`.
   */
  int cfunc_IssueKillSelf(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueKillSelfL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one unit-list argument and issues one `UNITCOMMAND_KillSelf` command through the active sim command sink,
   * mirroring the shared `IssueSimpleUnitCommand` shape used by `IssueStop`/`IssuePause`.
   */
  int cfunc_IssueKillSelfL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kIssueKillSelfHelpText);

    UnitSet units{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(units, state, unitListArg, kIssueKillSelfHelpText);

    Sim* const sim = lua_getglobaluserdata(rawState);
    IssueSimpleUnitCommand(sim, units, EUnitCommandType::UNITCOMMAND_KillSelf);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueDestroySelfL`.
   */
  int cfunc_IssueDestroySelf(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueDestroySelfL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one unit-list argument and issues one `UNITCOMMAND_DestroySelf` command through the active sim command
   * sink, mirroring the shared `IssueSimpleUnitCommand` shape used by `IssueStop` / `IssuePause` / `IssueKillSelf`.
   */
  int cfunc_IssueDestroySelfL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kIssueDestroySelfHelpText);

    UnitSet units{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(units, state, unitListArg, kIssueDestroySelfHelpText);

    Sim* const sim = lua_getglobaluserdata(rawState);
    IssueSimpleUnitCommand(sim, units, EUnitCommandType::UNITCOMMAND_DestroySelf);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueUpgradeL`.
   */
  int cfunc_IssueUpgrade(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueUpgradeL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, upgradeBlueprintId)`, resolves the destination `RUnitBlueprint*` for the upgrade target.
   */
  int cfunc_IssueUpgradeL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueUpgradeHelpText);

    UnitSet units{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(units, state, unitListArg, kIssueUpgradeHelpText);

    const LuaPlus::LuaStackObject blueprintArg(state, 2);
    RUnitBlueprint* const upgradeBlueprint =
      moho::ResolveUnitBlueprintFromLuaArgument(state, blueprintArg, kIssueUpgradeHelpText);

    if (units.Empty() || upgradeBlueprint == nullptr) {
      return 0;
    }

    EntitySetTemplate<Unit> selectedUnits(units);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Upgrade);
    commandIssueData.mBlueprint = upgradeBlueprint;

    Sim* const sim = lua_getglobaluserdata(rawState);
    (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueBuildFactoryL`.
   */
  int cfunc_IssueBuildFactory(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueBuildFactoryL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, factoryBlueprintId, count)`, resolves the destination `RUnitBlueprint*` for the factory build
   * target.
   */
  int cfunc_IssueBuildFactoryL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 3, kIssueBuildFactoryHelpText);

    UnitSet units{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(units, state, unitListArg, kIssueBuildFactoryHelpText);

    const LuaPlus::LuaStackObject blueprintArg(state, 2);
    RUnitBlueprint* const factoryBlueprint =
      moho::ResolveUnitBlueprintFromLuaArgument(state, blueprintArg, kIssueBuildFactoryHelpText);

    if (units.Empty() || factoryBlueprint == nullptr) {
      return 0;
    }

    const LuaPlus::LuaStackObject countArg(state, 3);
    const int repeatCount = ResolveBuildCountArgument(state, countArg, kIssueBuildFactoryHelpText);
    if (repeatCount <= 0) {
      return 0;
    }
    if (repeatCount > kMaxBuildOrdersPerCall) {
      LuaPlus::LuaState::Error(state, "Invalid count in %s; %d is too many", kIssueBuildFactoryHelpText, repeatCount);
    }

    EntitySetTemplate<Unit> selectedUnits(units);

    Sim* const sim = lua_getglobaluserdata(rawState);
    for (int issueIndex = 0; issueIndex < repeatCount; ++issueIndex) {
      SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_BuildFactory);
      commandIssueData.mBlueprint = factoryBlueprint;
      (void)IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    }

    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueAggressiveMoveL`.
   */
  int cfunc_IssueAggressiveMove(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueAggressiveMoveL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses one unit list and one target argument, then issues one aggressive
   * move command to the filtered selection.
   */
  int cfunc_IssueAggressiveMoveL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueAggressiveMoveHelpText);

    CAiTarget target{};
    // `CAiTarget::SetTarget(state, <context>, arg)`, which takes an entity
    // userdata OR a bare three-element {x,y,z} table.
    // `SCR_FromLuaCopy_CAiTarget` only reads a `{Type=..., Position=...}`
    // table, so every shipped call that passes a plain position (e.g.
    // AIBehaviors.lua's `IssueAttack({unit}, unit:GetPosition())`) died on
    // GetString() of a nil `Type` field instead of issuing the order.
    target.SetTarget(state, "IssueAggressiveMove", LuaPlus::LuaStackObject(state, 2));
    if (!IsValidVector3f(target.position) || target.targetType == EAiTargetType::AITARGET_None) {
      LuaPlus::LuaState::Error(state, kIssueAggressiveMoveInvalidTargetError);
    }

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueAggressiveMoveHelpText);

    UnitSet filteredUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, filteredUnits, RULEUCC_Move)) {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    Sim* const sim = lua_getglobaluserdata(rawState);
    if (sim == nullptr) {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    EntitySetTemplate<Unit> selectedUnits(filteredUnits);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_AggressiveMove);
    target.EncodeToSSTITarget(commandIssueData.mTarget);

    CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(sim, selectedUnits, commandIssueData, false);
    if (issuedCommand == nullptr) {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    issuedCommand->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_IssueFormAggressiveMoveL`.
   */
  int cfunc_IssueFormAggressiveMove(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueFormAggressiveMoveL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(unitList, target, formationName, orientationDegrees)`, resolves formation-script/orientation payload
   * lanes, and issues one `UNITCOMMAND_FormAggressiveMove`.
   */
  int cfunc_IssueFormAggressiveMoveL(
    LuaPlus::LuaState* const state
  )
  {
    return IssueFormCommandWithFormation(
      state,
      kIssueFormAggressiveMoveHelpText,
      kIssueFormAggressiveMoveInvalidTargetError,
      EUnitCommandType::UNITCOMMAND_FormAggressiveMove,
      RULEUCC_Move
    );
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueTransportLoadL`.
   */
  int cfunc_IssueTransportLoad(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueTransportLoadL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Builds one transport-load command set from selected units + transport
   * carrier, then issues `UNITCOMMAND_TransportLoadUnits`.
   */
  int cfunc_IssueTransportLoadL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIssueTransportLoadHelpText);

    const LuaPlus::LuaObject unitToLoadObject(LuaPlus::LuaStackObject(state, 2));
    Unit* const unitToLoad = SCR_FromLua_Unit(unitToLoadObject);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueTransportLoadHelpText);

    // Every listed unit is taken as-is -- there is no command-cap validation
    // here. A unit that is attached to something
    // (`mAttachInfo.mAttachTargetWeak`) or already carried (`TransportedByRef`)
    // raises the Lua error instead.
    EntitySetTemplate<Unit> commandUnits{};
    for (Unit* const unit : sourceUnits) {
      if (
        unit->mAttachInfo.mAttachTargetWeak.GetObjectPtr() != nullptr ||
        unit->TransportedByRef.GetObjectPtr() != nullptr
      ) {
        LuaPlus::LuaState::Error(state, kIssueTransportLoadAttachedError);
      } else {
        (void)commandUnits.Add(unit);
      }
    }

    if (commandUnits.Empty()) {
      LuaPlus::LuaState::Error(state, kIssueTransportLoadNoUnitsError);
    }

    (void)commandUnits.Add(unitToLoad);

    CAiTarget target{};
    target.UpdateTarget(unitToLoad != nullptr ? static_cast<Entity*>(unitToLoad) : nullptr);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_TransportLoadUnits);
    target.EncodeToSSTITarget(commandIssueData.mTarget);

    Sim* const sim = lua_getglobaluserdata(rawState);
    (void)IssueCommandToSelectedUnits(sim, commandUnits, commandIssueData, false);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_IssueTransportUnloadSpecificL`.
   */
  int cfunc_IssueTransportUnloadSpecific(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueTransportUnloadSpecificL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Filters transport cargo by category and issues
   * `UNITCOMMAND_TransportUnloadSpecificUnits` toward one target point.
   */
  int cfunc_IssueTransportUnloadSpecificL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 3, kIssueTransportUnloadSpecificHelpText);

    UnitSet sourceUnits{};
    LuaPlus::LuaStackObject unitListArg(state, 1);
    CollectLiveUnitsFromLuaTable(sourceUnits, state, unitListArg, kIssueTransportUnloadSpecificHelpText);

    UnitSet transportUnits{};
    if (!ValidateIssueCommandUnits(sourceUnits, transportUnits, RULEUCC_Transport)) {
      return 0;
    }

    const LuaPlus::LuaObject categoryObject(LuaPlus::LuaStackObject(state, 2));
    const EntityCategorySet* const categorySet = func_GetCObj_EntityCategory(categoryObject);

    // The order is issued to the validated transports UNION the cargo being
    // unloaded, not to the cargo alone. Both halves are load-bearing:
    //
    //  - `IAiCommandDispatchImpl` dispatches
    //    `UNITCOMMAND_TransportUnloadSpecificUnits` through the RECEIVING
    //    unit's `AiTransport`, so a transport has to receive the order for
    //    `CUnitUnloadUnits` to be created at all;
    // - `UNIT_IssueCommand` copies the whole issued set into the command's own
    //   unit set, which `CommandDatabase::AddIssueData` then stores -- so the
    //   cargo has to be in the issued set for `command->mUnitSet` to carry the
    //   chosen subset. `CUnitUnloadUnits`' constructor filters that shared set
    //   down to its own passengers with `transportOwner == mUnit`.
    //
    // Issuing the cargo alone (what this did) meant no transport ever saw the
    // order and `mUnitSet` never carried the subset, so a queued "unload these
    // units here" did nothing and the transport was left to unload everything on
    // whatever generic unload order ran next.
    EntitySetTemplate<Unit> orderRecipients(transportUnits);

    EntitySetTemplate<Unit> cargoUnits{};
    for (Unit* const transportUnit : transportUnits) {
      if (transportUnit == nullptr) {
        continue;
      }

      // Going through TransportGetLoadedUnits added that escape, and an empty
      // result silently turned "unload these units" into an order carrying no
      // cargo at all -- which CUnitUnloadUnits then reads as its documented
      // "empty means detach everything" case.
      for (Entity* const attachedEntity : transportUnit->GetAttachedEntities()) {
        if (attachedEntity == nullptr) {
          continue;
        }

        // (the guard above is defensive only and cannot change behaviour for a
        // well-formed attachment list.)
        Unit* const loadedUnit = attachedEntity->IsUnit();
        if (loadedUnit == nullptr) {
          continue;
        }

        const RUnitBlueprint* const blueprint = loadedUnit->GetBlueprint();
        if (blueprint == nullptr) {
          continue;
        }

        if (!categorySet->Bits().Contains(blueprint->mBlueprintOrdinal)) {
          continue;
        }

        (void)cargoUnits.Add(loadedUnit);
      }
    }

    if (cargoUnits.Empty()) {
      return 0;
    }
    orderRecipients.AddRange(cargoUnits.mVec.begin(), cargoUnits.mVec.end());

    CAiTarget unloadTarget{};
    // `CAiTarget::SetTarget(state, "IssueTransportUnloadSpecific", arg)`, which
    // takes an entity userdata OR a bare three-element {x,y,z} table.
    // `SCR_FromLuaCopy_CAiTarget` only reads a `{Type=..., Position=...}`
    // table, so every shipped call that passes a plain position (e.g.
    // AIBehaviors.lua's `IssueAttack({unit}, unit:GetPosition())`) died on
    // GetString() of a nil `Type` field instead of issuing the order.
    unloadTarget.SetTarget(state, "IssueTransportUnloadSpecific", LuaPlus::LuaStackObject(state, 3));
    const moho::math::Vector3f targetPosition = unloadTarget.GetTargetPosGun(false);

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_TransportUnloadSpecificUnits);
    commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Ground;
    commandIssueData.mTarget.mEnt = kGroundTargetEntitySentinel;
    commandIssueData.mTarget.mPos = targetPosition;

    Sim* const sim = lua_getglobaluserdata(rawState);
    (void)IssueCommandToSelectedUnits(sim, orderRecipients, commandIssueData, false);
    return 0;
  }
} // namespace moho

namespace
{
  /**
   * Drives this file's Lua binder registrations.
   *
   * Nothing in this tree reproduces that array, so a thunk that no source line
   * names is simply never run - the binder is never constructed, the form never
   * joins its init-form set, and the global it publishes is missing at runtime
   * with no diagnostic beyond FAF's own "access to nonexistent global
   * variable".
   *
   * This object is that call, and it is also the source-level invocation
   * that keeps the thunks out of the linker's dead-strip.
   */
  struct CCommandLuaFunctionRegistrationsLuaBinderBootstrap
  {
    CCommandLuaFunctionRegistrationsLuaBinderBootstrap()
    {
      (void)::moho::register_IssueClearCommands_LuaFuncDef();
      (void)::moho::register_IssueStop_LuaFuncDef();
      (void)::moho::register_IssueOverCharge_LuaFuncDef();
      (void)::moho::register_IssueDive_LuaFuncDef();
      (void)::moho::register_IssueFactoryRallyPoint_LuaFuncDef();
      (void)::moho::register_IssueClearFactoryCommands_LuaFuncDef();
      (void)::moho::register_IssueFormMove_LuaFuncDef();
      (void)::moho::register_IssueAttack_LuaFuncDef();
      (void)::moho::register_IssueFormAttack_LuaFuncDef();
      (void)::moho::register_IssueSiloBuildTactical_LuaFuncDef();
      (void)::moho::register_IssueSiloBuildNuke_LuaFuncDef();
      (void)::moho::register_IssueNuke_LuaFuncDef();
      (void)::moho::register_IssueTactical_LuaFuncDef();
      (void)::moho::register_IssuePatrol_LuaFuncDef();
      (void)::moho::register_IssueFormPatrol_LuaFuncDef();
      (void)::moho::register_IssueFormAggressiveMove_LuaFuncDef();
      (void)::moho::register_IssueFerry_LuaFuncDef();
      (void)::moho::register_IssueRepair_LuaFuncDef();
      (void)::moho::register_IssueSacrifice_LuaFuncDef();
      (void)::moho::register_IssueUpgrade_LuaFuncDef();
      (void)::moho::register_IssueScript_LuaFuncDef();
      (void)::moho::register_IssueReclaim_LuaFuncDef();
      (void)::moho::register_IssueKillSelf_LuaFuncDef();
      (void)::moho::register_IssueDestroySelf_LuaFuncDef();
      (void)::moho::register_IssueTransportUnload_LuaFuncDef();
      (void)::moho::register_IssueTeleportToBeacon_LuaFuncDef();
      (void)::moho::register_IssueBuildFactory_LuaFuncDef();
    }
  };

  const CCommandLuaFunctionRegistrationsLuaBinderBootstrap gCCommandLuaFunctionRegistrationsLuaBinderBootstrap{};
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
  struct CCommandLuaFunctionRegistrationsLuaFuncDefBootstrap
  {
    CCommandLuaFunctionRegistrationsLuaFuncDefBootstrap()
    {
      (void)::moho::func_IsCommandDone_LuaFuncDef();
      (void)::moho::func_IssuePause_LuaFuncDef();
      (void)::moho::func_IssueMove_LuaFuncDef();
      (void)::moho::func_IssueMoveOffFactory_LuaFuncDef();
      (void)::moho::func_IssueGuard_LuaFuncDef();
      (void)::moho::func_IssueFactoryAssist_LuaFuncDef();
      (void)::moho::func_CoordinateAttacks_LuaFuncDef();
      (void)::moho::func_IssueTeleport_LuaFuncDef();
      (void)::moho::func_IssueAggressiveMove_LuaFuncDef();
      (void)::moho::func_IssueBuildMobile_LuaFuncDef();
      (void)::moho::func_IssueCapture_LuaFuncDef();
      (void)::moho::func_IssueTransportLoad_LuaFuncDef();
      (void)::moho::func_IssueTransportUnloadSpecific_LuaFuncDef();
      (void)::moho::func_IssueClearCommands_LuaFuncDef();
      (void)::moho::func_IssueStop_LuaFuncDef();
      (void)::moho::func_IssueOverCharge_LuaFuncDef();
      (void)::moho::func_IssueDive_LuaFuncDef();
      (void)::moho::func_IssueFactoryRallyPoint_LuaFuncDef();
      (void)::moho::func_IssueClearFactoryCommands_LuaFuncDef();
      (void)::moho::func_IssueFormMove_LuaFuncDef();
      (void)::moho::func_IssueAttack_LuaFuncDef();
      (void)::moho::func_IssueFormAttack_LuaFuncDef();
      (void)::moho::func_IssueSiloBuildTactical_LuaFuncDef();
      (void)::moho::func_IssueSiloBuildNuke_LuaFuncDef();
      (void)::moho::func_IssueNuke_LuaFuncDef();
      (void)::moho::func_IssueTactical_LuaFuncDef();
      (void)::moho::func_IssuePatrol_LuaFuncDef();
      (void)::moho::func_IssueFormPatrol_LuaFuncDef();
      (void)::moho::func_IssueFormAggressiveMove_LuaFuncDef();
      (void)::moho::func_IssueFerry_LuaFuncDef();
      (void)::moho::func_IssueRepair_LuaFuncDef();
      (void)::moho::func_IssueSacrifice_LuaFuncDef();
      (void)::moho::func_IssueUpgrade_LuaFuncDef();
      (void)::moho::func_IssueScript_LuaFuncDef();
      (void)::moho::func_IssueReclaim_LuaFuncDef();
      (void)::moho::func_IssueKillSelf_LuaFuncDef();
      (void)::moho::func_IssueDestroySelf_LuaFuncDef();
      (void)::moho::func_IssueTransportUnload_LuaFuncDef();
      (void)::moho::func_IssueTeleportToBeacon_LuaFuncDef();
      (void)::moho::func_IssueBuildFactory_LuaFuncDef();
    }
  };

  const CCommandLuaFunctionRegistrationsLuaFuncDefBootstrap gCCommandLuaFunctionRegistrationsLuaFuncDefBootstrap{};
} // namespace
