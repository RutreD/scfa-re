// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace LuaPlus
{
  class LuaState;
}
struct lua_State;

namespace moho
{
  class CScrLuaInitForm;

  // Underlying Lua function-definition publishers referenced by this thunk pack.

  /**
   * Publishes global Lua binder `IsCommandDone`.
   */
  CScrLuaInitForm* func_IsCommandDone_LuaFuncDef();
  /**
   * Publishes global Lua binder `IssueClearCommands`.
   */
  CScrLuaInitForm* func_IssueClearCommands_LuaFuncDef();
  /**
   * Publishes global Lua binder `IssueStop`.
   */
  CScrLuaInitForm* func_IssueStop_LuaFuncDef();
  /**
   * Publishes global Lua binder `IssuePause`.
   */
  CScrLuaInitForm* func_IssuePause_LuaFuncDef();
  /**
   * Publishes global Lua binder `IssueOverCharge`.
   */
  CScrLuaInitForm* func_IssueOverCharge_LuaFuncDef();
  /**
   * Publishes global Lua binder `IssueDive`.
   */
  CScrLuaInitForm* func_IssueDive_LuaFuncDef();
  /**
   * Publishes global Lua binder `IssueFactoryRallyPoint`.
   */
  CScrLuaInitForm* func_IssueFactoryRallyPoint_LuaFuncDef();
  /**
   * Publishes global Lua binder `IssueClearFactoryCommands`.
   */
  CScrLuaInitForm* func_IssueClearFactoryCommands_LuaFuncDef();
  /**
   * Publishes global Lua binder `DecreaseBuildCountInQueue(queueIndex, count)`.
   */
  CScrLuaInitForm* func_DecreaseBuildCountInQueue_LuaFuncDef();
  /**
   * Publishes global Lua binder `IncreaseBuildCountInQueue` (help text mirrors the
   * Decrease string).
   */
  CScrLuaInitForm* func_IncreaseBuildCountInQueue_LuaFuncDef();

  /**
   * Publishes global Lua binder `GetUnitCommandData(unitSet)` returning
   * order/build category unions for the selected units.
   */
  CScrLuaInitForm* func_GetUnitCommandData_LuaFuncDef();

  /**
   * Publishes global Lua binder `IssueDockCommand(clear)`.
   */
  CScrLuaInitForm* func_IssueDockCommand_LuaFuncDef();

  /**
   * Publishes global Lua binder `IssueCommand(command,[string],[clear])`.
   */
  CScrLuaInitForm* func_IssueCommand_LuaFuncDef();
  /**
   * Publishes global Lua binder `IssueUnitCommand(unitList,command,[string],[clear])`.
   */
  CScrLuaInitForm* func_IssueUnitCommand_LuaFuncDef();

  /**
   * Publishes global Lua binder `IssueBlueprintCommand(command, blueprintid, count, clear = false)`.
   */
  CScrLuaInitForm* func_IssueBlueprintCommand_LuaFuncDef();

  /**
   * Publishes global Lua binder `GetRolloverInfo()`.
   */
  CScrLuaInitForm* func_GetRolloverInfo_LuaFuncDef();

  /**
   * Publishes global Lua binder
   * `UISelectionByCategory(expression, addToCurSel, inViewFrustum, nearestToMouse, mustBeIdle)`.
   */
  CScrLuaInitForm* func_UISelectionByCategory_LuaFuncDef();

  /**
   * Publishes global Lua binder `UISelectAndZoomTo(userunit,[seconds])`.
   */
  CScrLuaInitForm* func_UISelectAndZoomTo_LuaFuncDef();

  /**
   * Publishes global Lua binder `UIZoomTo(units,[seconds])`.
   */
  CScrLuaInitForm* func_UIZoomTo_LuaFuncDef();

  /**
   * Publishes global Lua binder `SetOverlayFilter()`.
   */
  CScrLuaInitForm* func_SetOverlayFilter_LuaFuncDef();

  /**
   * Publishes global Lua binder `GetActiveBuildTemplate()`.
   */
  CScrLuaInitForm* func_GetActiveBuildTemplate_LuaFuncDef();

  /**
   * Publishes global Lua binder `SetActiveBuildTemplate()`.
   */
  CScrLuaInitForm* func_SetActiveBuildTemplate_LuaFuncDef();

  /**
   * Publishes global Lua binder `OpenURL(string)`.
   */
  CScrLuaInitForm* func_OpenURL_LuaFuncDef();

  /**
   * Publishes global Lua binder `SetCursor(cursor)`.
   */
  CScrLuaInitForm* func_SetCursor_LuaFuncDef();

  CScrLuaInitForm* func_IssueMove_LuaFuncDef();
  CScrLuaInitForm* func_IssueMoveOffFactory_LuaFuncDef();
  CScrLuaInitForm* func_IssueFormMove_LuaFuncDef();
  CScrLuaInitForm* func_IssueGuard_LuaFuncDef();
  CScrLuaInitForm* func_IssueFactoryAssist_LuaFuncDef();
  CScrLuaInitForm* func_IssueAttack_LuaFuncDef();
  /**
   * Publishes global Lua binder `CoordinateAttacks(commandList)`.
   */
  CScrLuaInitForm* func_CoordinateAttacks_LuaFuncDef();
  CScrLuaInitForm* func_IssueFormAttack_LuaFuncDef();
  CScrLuaInitForm* func_IssueSiloBuildTactical_LuaFuncDef();
  CScrLuaInitForm* func_IssueSiloBuildNuke_LuaFuncDef();
  CScrLuaInitForm* func_IssueNuke_LuaFuncDef();
  CScrLuaInitForm* func_IssueTactical_LuaFuncDef();
  CScrLuaInitForm* func_IssueTeleport_LuaFuncDef();
  CScrLuaInitForm* func_IssuePatrol_LuaFuncDef();
  CScrLuaInitForm* func_IssueFormPatrol_LuaFuncDef();
  CScrLuaInitForm* func_IssueAggressiveMove_LuaFuncDef();
  CScrLuaInitForm* func_IssueFormAggressiveMove_LuaFuncDef();
  CScrLuaInitForm* func_IssueFerry_LuaFuncDef();
  CScrLuaInitForm* func_IssueBuildMobile_LuaFuncDef();
  CScrLuaInitForm* func_IssueRepair_LuaFuncDef();
  CScrLuaInitForm* func_IssueSacrifice_LuaFuncDef();
  CScrLuaInitForm* func_IssueUpgrade_LuaFuncDef();
  CScrLuaInitForm* func_IssueScript_LuaFuncDef();
  CScrLuaInitForm* func_IssueReclaim_LuaFuncDef();
  CScrLuaInitForm* func_IssueCapture_LuaFuncDef();
  CScrLuaInitForm* func_IssueKillSelf_LuaFuncDef();
  CScrLuaInitForm* func_IssueDestroySelf_LuaFuncDef();
  CScrLuaInitForm* func_IssueTransportLoad_LuaFuncDef();
  CScrLuaInitForm* func_IssueTransportUnload_LuaFuncDef();
  CScrLuaInitForm* func_IssueTeleportToBeacon_LuaFuncDef();
  CScrLuaInitForm* func_IssueTransportUnloadSpecific_LuaFuncDef();
  CScrLuaInitForm* func_IssueBuildFactory_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IsCommandDoneL`.
   */
  int cfunc_IsCommandDone(lua_State* luaContext);

  /**
   * Resolves one optional command handle and returns true when command is
   * null/expired.
   */
  int cfunc_IsCommandDoneL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueClearCommandsL`.
   */
  int cfunc_IssueClearCommands(lua_State* luaContext);

  /**
   * Clears command queues for one unit-table argument and stops active
   * attacker state per unit.
   */
  int cfunc_IssueClearCommandsL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueStopL`.
   */
  int cfunc_IssueStop(lua_State* luaContext);

  /**
   * Parses one unit-list argument and issues `UNITCOMMAND_Stop` through the
   * sim command sink.
   */
  int cfunc_IssueStopL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssuePauseL`.
   */
  int cfunc_IssuePause(lua_State* luaContext);

  /**
   * Parses one unit-list argument and issues `UNITCOMMAND_Pause` through the
   * sim command sink.
   */
  int cfunc_IssuePauseL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_IssueFactoryRallyPointL`.
   */
  int cfunc_IssueFactoryRallyPoint(lua_State* luaContext);

  /**
   * Parses `(unitList, target)`, filters live factory-capable units, and issues one factory rally command; returns the
   * created command object on success.
   */
  int cfunc_IssueFactoryRallyPointL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueGuardL`.
   */
  int cfunc_IssueGuard(lua_State* luaContext);

  /**
   * Parses `(unitList, target)`, validates guard-capable units and target
   * payload, then issues `UNITCOMMAND_Guard`.
   */
  int cfunc_IssueGuardL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueAttackL`.
   */
  int cfunc_IssueAttack(lua_State* luaContext);

  /**
   * Parses `(unitList, target)`, filters attack-capable units, issues
   * `UNITCOMMAND_Attack`, and returns the created command object or `nil`.
   */
  int cfunc_IssueAttackL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueFormAttackL`.
   */
  int cfunc_IssueFormAttack(lua_State* luaContext);

  /**
   * Parses `(unitList, target, formationName, orientationDegrees)`, resolves formation-script/orientation payload
   * lanes, and issues one `UNITCOMMAND_FormAttack`.
   */
  int cfunc_IssueFormAttackL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssuePatrolL`.
   */
  int cfunc_IssuePatrol(lua_State* luaContext);

  /**
   * Parses `(unitList, target)`, validates patrol-capable units and target
   * payload, then issues `UNITCOMMAND_Patrol`.
   */
  int cfunc_IssuePatrolL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueFormPatrolL`.
   */
  int cfunc_IssueFormPatrol(lua_State* luaContext);

  /**
   * Parses `(unitList, target, formationName, orientationDegrees)`, resolves formation-script/orientation payload
   * lanes, and issues one `UNITCOMMAND_FormPatrol`.
   */
  int cfunc_IssueFormPatrolL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueFerryL`.
   */
  int cfunc_IssueFerry(lua_State* luaContext);

  /**
   * Parses `(unitList, target)`, validates ferry-capable units and target
   * payload, then issues `UNITCOMMAND_Ferry`.
   */
  int cfunc_IssueFerryL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueRepairL`.
   */
  int cfunc_IssueRepair(lua_State* luaContext);

  /**
   * Parses `(unitList, targetEntity)`, filters Repair-capable units, removes the target entity from the worker
   * selection, and issues `UNITCOMMAND_Repair` on the remaining units against that entity target.
   */
  int cfunc_IssueRepairL(LuaPlus::LuaState* state);

  /**
   * Resolves the build target + blueprint + cell list, picks the buildable unit
   * closest to the target, and issues one `UNITCOMMAND_BuildMobile`.
   */
  int cfunc_IssueBuildMobileL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueScriptL`.
   */
  int cfunc_IssueScript(lua_State* luaContext);

  /**
   * Parses `(unitList, scriptObject)`, gathers live units, and (when the selection is non-empty) issues
   * `UNITCOMMAND_Script` carrying the second Lua argument as the embedded payload.
   */
  int cfunc_IssueScriptL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueReclaimL`.
   */
  int cfunc_IssueReclaim(lua_State* luaContext);

  /**
   * Parses `(unitList, targetEntity)`, filters Reclaim-capable units, drops the target entity from the worker
   * selection, and issues `UNITCOMMAND_Reclaim` on the remaining units against that entity target.
   */
  int cfunc_IssueReclaimL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueCaptureL`.
   */
  int cfunc_IssueCapture(lua_State* luaContext);

  /**
   * Parses `(unitList, targetEntity)`, filters Capture-capable units, drops the target entity from the worker
   * selection, and issues `UNITCOMMAND_Capture` on the remaining units against that entity target.
   */
  int cfunc_IssueCaptureL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueSacrificeL`.
   */
  int cfunc_IssueSacrifice(lua_State* luaContext);

  /**
   * Parses `(unitList, targetEntity)`, filters Sacrifice-capable units, drops the target entity from the worker
   * selection, and — only when a worker unit remains.
   */
  int cfunc_IssueSacrificeL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_DecreaseBuildCountInQueueL`.
   */
  int cfunc_DecreaseBuildCountInQueue(lua_State* luaContext);

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_IncreaseBuildCountInQueueL`.
   */
  int cfunc_IncreaseBuildCountInQueue(lua_State* luaContext);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_GetUnitCommandDataL`.
   */
  int cfunc_GetUnitCommandData(lua_State* luaContext);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueDockCommandL`.
   */
  int cfunc_IssueDockCommand(lua_State* luaContext);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueCommandL`.
   */
  int cfunc_IssueCommand(lua_State* luaContext);

  /**
   * Parses command lexical payload and optional argument/clear flag, then
   * dispatches command issue against current world selection.
   */
  int cfunc_IssueCommandL(LuaPlus::LuaState* state);

  /**
   * Lua callback target for `func_IssueUnitCommand_LuaFuncDef`.
   */
  int cfunc_IssueUnitCommand(lua_State* luaContext);

  /**
   * Parses `(unitList, command, [arg], [clear])` and dispatches command issue
   * against the provided user-unit vector.
   */
  int cfunc_IssueUnitCommandL(LuaPlus::LuaState* state);

  /**
   * Lua callback target for `func_IssueBlueprintCommand_LuaFuncDef`.
   */
  int cfunc_IssueBlueprintCommand(lua_State* luaContext);

  /**
   * Lua callback target for `func_GetRolloverInfo_LuaFuncDef`.
   */
  int cfunc_GetRolloverInfo(lua_State* luaContext);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_UISelectionByCategoryL`.
   */
  int cfunc_UISelectionByCategory(lua_State* luaContext);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_UISelectAndZoomToL`.
   */
  int cfunc_UISelectAndZoomTo(lua_State* luaContext);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_UIZoomToL`.
   */
  int cfunc_UIZoomTo(lua_State* luaContext);

  /**
   * Lua callback target for `func_SetOverlayFilter_LuaFuncDef`.
   */
  int cfunc_SetOverlayFilter(lua_State* luaContext);

  /**
   * Parses one overlay-filter profile payload and updates range-render
   * category filters/colors/thickness in the active world session.
   */
  int cfunc_SetOverlayFilterL(LuaPlus::LuaState* state);

  /**
   * Publishes the active world-session build-template payload as one Lua array
   * `{xSpan, zSpan, {bpId, buildOrder, x, z}...}`.
   */
  int cfunc_GetActiveBuildTemplateL(LuaPlus::LuaState* state);

  /**
   * Lua callback target for `func_GetActiveBuildTemplate_LuaFuncDef`.
   */
  int cfunc_GetActiveBuildTemplate(lua_State* luaContext);

  /**
   * Lua callback target for `func_SetActiveBuildTemplate_LuaFuncDef`.
   */
  int cfunc_SetActiveBuildTemplate(lua_State* luaContext);

  /**
   * Validates a requested URL against the configured protocol allow-list and
   * opens an allowed URL through the Windows shell.
   */
  int cfunc_OpenURLL(LuaPlus::LuaState* state);

  /**
   * Lua callback target for `func_OpenURL_LuaFuncDef`.
   */
  int cfunc_OpenURL(lua_State* luaContext);

  /**
   * Lua callback target for `func_SetCursor_LuaFuncDef`.
   */
  int cfunc_SetCursor(lua_State* luaContext);

  /**
   * Resolves one optional cursor userdata argument and updates
   * `UI_Manager` cursor binding.
   */
  int cfunc_SetCursorL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_IssueClearFactoryCommandsL`.
   */
  int cfunc_IssueClearFactoryCommands(lua_State* luaContext);

  /**
   * Resolves one unit-table argument and clears each live unit's factory queue.
   */
  int cfunc_IssueClearFactoryCommandsL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CoordinateAttacksL`.
   */
  int cfunc_CoordinateAttacks(lua_State* luaContext);

  /**
   * Resolves command objects from arg#1 table and links every command pair for
   * coordinated execution.
   */
  int cfunc_CoordinateAttacksL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueSiloBuildTacticalL`.
   */
  int cfunc_IssueSiloBuildTactical(lua_State* luaContext);

  /**
   * Resolves one unit-table argument and queues tactical silo build on each
   * live unit with a silo-build component.
   */
  int cfunc_IssueSiloBuildTacticalL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IssueSiloBuildNukeL`.
   */
  int cfunc_IssueSiloBuildNuke(lua_State* luaContext);

  /**
   * Resolves one unit-table argument and queues nuke silo build on each live
   * unit with a silo-build component.
   */
  int cfunc_IssueSiloBuildNukeL(LuaPlus::LuaState* state);

  /**
   * Forwards `register_IssueClearCommands_LuaFuncDef` to `func_IssueClearCommands_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueClearCommands_LuaFuncDef();

  /**
   * Forwards `register_IssueStop_LuaFuncDef` to `func_IssueStop_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueStop_LuaFuncDef();

  /**
   * Forwards `register_IssueOverCharge_LuaFuncDef` to `func_IssueOverCharge_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueOverCharge_LuaFuncDef();

  /**
   * Forwards `register_IssueDive_LuaFuncDef` to `func_IssueDive_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueDive_LuaFuncDef();

  /**
   * Forwards `register_IssueFactoryRallyPoint_LuaFuncDef` to `func_IssueFactoryRallyPoint_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueFactoryRallyPoint_LuaFuncDef();

  /**
   * Forwards `register_IssueClearFactoryCommands_LuaFuncDef` to `func_IssueClearFactoryCommands_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueClearFactoryCommands_LuaFuncDef();

  /**
   * Forwards `register_IssueFormMove_LuaFuncDef` to `func_IssueFormMove_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueFormMove_LuaFuncDef();

  /**
   * Forwards `register_IssueAttack_LuaFuncDef` to `func_IssueAttack_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueAttack_LuaFuncDef();

  /**
   * Forwards `register_IssueFormAttack_LuaFuncDef` to `func_IssueFormAttack_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueFormAttack_LuaFuncDef();

  /**
   * Forwards `register_IssueSiloBuildTactical_LuaFuncDef` to `func_IssueSiloBuildTactical_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueSiloBuildTactical_LuaFuncDef();

  /**
   * Forwards `register_IssueSiloBuildNuke_LuaFuncDef` to `func_IssueSiloBuildNuke_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueSiloBuildNuke_LuaFuncDef();

  /**
   * Forwards `register_IssueNuke_LuaFuncDef` to `func_IssueNuke_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueNuke_LuaFuncDef();

  /**
   * Forwards `register_IssueTactical_LuaFuncDef` to `func_IssueTactical_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueTactical_LuaFuncDef();

  /**
   * Forwards `register_IssuePatrol_LuaFuncDef` to `func_IssuePatrol_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssuePatrol_LuaFuncDef();

  /**
   * Forwards `register_IssueFormPatrol_LuaFuncDef` to `func_IssueFormPatrol_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueFormPatrol_LuaFuncDef();

  /**
   * Forwards `register_IssueFormAggressiveMove_LuaFuncDef` to `func_IssueFormAggressiveMove_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueFormAggressiveMove_LuaFuncDef();

  /**
   * Forwards `register_IssueFerry_LuaFuncDef` to `func_IssueFerry_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueFerry_LuaFuncDef();

  /**
   * Forwards `register_IssueRepair_LuaFuncDef` to `func_IssueRepair_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueRepair_LuaFuncDef();

  /**
   * Forwards `register_IssueSacrifice_LuaFuncDef` to `func_IssueSacrifice_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueSacrifice_LuaFuncDef();

  /**
   * Forwards `register_IssueUpgrade_LuaFuncDef` to `func_IssueUpgrade_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueUpgrade_LuaFuncDef();

  /**
   * Forwards `register_IssueScript_LuaFuncDef` to `func_IssueScript_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueScript_LuaFuncDef();

  /**
   * Forwards `register_IssueReclaim_LuaFuncDef` to `func_IssueReclaim_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueReclaim_LuaFuncDef();

  /**
   * Forwards `register_IssueKillSelf_LuaFuncDef` to `func_IssueKillSelf_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueKillSelf_LuaFuncDef();

  /**
   * Forwards `register_IssueDestroySelf_LuaFuncDef` to `func_IssueDestroySelf_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueDestroySelf_LuaFuncDef();

  /**
   * Forwards `register_IssueTransportUnload_LuaFuncDef` to `func_IssueTransportUnload_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueTransportUnload_LuaFuncDef();

  /**
   * Forwards `register_IssueTeleportToBeacon_LuaFuncDef` to `func_IssueTeleportToBeacon_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueTeleportToBeacon_LuaFuncDef();

  /**
   * Forwards `register_IssueBuildFactory_LuaFuncDef` to `func_IssueBuildFactory_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IssueBuildFactory_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_UISelectionByCategory_LuaFuncDef`.
   */
  CScrLuaInitForm* register_UISelectionByCategory_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_UISelectAndZoomTo_LuaFuncDef`.
   */
  CScrLuaInitForm* register_UISelectAndZoomTo_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_UIZoomTo_LuaFuncDef`.
   */
  CScrLuaInitForm* register_UIZoomTo_LuaFuncDef();
  /**
   * Publishes global Lua binder `IsTransportPreOrdersEnabled() -> bool`.
   */
  CScrLuaInitForm* func_IsTransportPreOrdersEnabled_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_IsTransportPreOrdersEnabledL`.
   */
  int cfunc_IsTransportPreOrdersEnabled(lua_State* luaContext);

  /**
   * Returns whether transport cargo pre-orders and drop ghosts are enabled.
   */
  int cfunc_IsTransportPreOrdersEnabledL(LuaPlus::LuaState* state);
} // namespace moho
