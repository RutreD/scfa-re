// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <mutex>

#include "legacy/containers/String.h"

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class CScrLuaInitForm;

  /**
   * Returns the lazily-loaded `/lua/gameColors.lua` root table, loading it on first call. Every other color resolver in
   * this file reads through this table.
   */
  [[nodiscard]] LuaPlus::LuaObject* GetColors();

  /**
   * Added in our engine implementation: guards the process-static colour `LuaState` and the `GetColors()` table. Both
   * the Sim thread (army setup) and the main thread (strategic icons, unit colour lookups) use them.
   */
  [[nodiscard]] std::unique_lock<std::recursive_mutex> LockColorLuaState();

  /**
   * int idx Resolves one configured player color entry by index and decodes it into packed ARGB.
   */
  std::uint32_t GetPlayerColor(int idx);

  /**
   * int idx Resolves one configured army color entry by index and decodes it into packed ARGB.
   */
  std::uint32_t GetArmyColor(int idx);

  /**
   * Returns the number of configured player colors.
   */
  std::uint32_t GetPlayerColorCount();

  /**
   * Decodes the configured civilian army color token into packed ARGB.
   */
  std::uint32_t GetCivilianArmyColor();

  /**
   * Decodes the configured unidentified color token into packed ARGB.
   */
  std::uint32_t GetUnidentifiedColor();

  /**
   * int packedColor Scans the configured army-color table and returns the first index whose decoded color matches
   * `packedColor`; defaults to `3` when not found.
   */
  int func_GetColorIndex(int packedColor);

  /**
   * Underlying Lua function-definition publishers referenced by this thunk pack.
   */
  CScrLuaInitForm* func_ListArmies_LuaFuncDef();
  CScrLuaInitForm* func_GetArmyBrain_LuaFuncDef();
  CScrLuaInitForm* func_SetArmyStart_LuaFuncDef();
  CScrLuaInitForm* func_GenerateArmyStart_LuaFuncDef();
  CScrLuaInitForm* func_SetArmyPlans_LuaFuncDef();
  CScrLuaInitForm* func_InitializeArmyAI_LuaFuncDef();
  CScrLuaInitForm* func_ArmyInitializePrebuiltUnits_LuaFuncDef();
  CScrLuaInitForm* func_ArmyGetHandicap_LuaFuncDef();
  CScrLuaInitForm* func_SetArmyEconomy_LuaFuncDef();
  CScrLuaInitForm* func_GetArmyUnitCostTotal_LuaFuncDef();
  CScrLuaInitForm* func_GetArmyUnitCap_LuaFuncDef();
  CScrLuaInitForm* func_SetArmyUnitCap_LuaFuncDef();
  CScrLuaInitForm* func_SetIgnoreArmyUnitCap_LuaFuncDef();
  CScrLuaInitForm* func_SetIgnorePlayableRect_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `CreateInitialArmyUnit`.
   */
  CScrLuaInitForm* func_CreateInitialArmyUnit_LuaFuncDef();
  CScrLuaInitForm* func_SetAlliance_LuaFuncDef();
  CScrLuaInitForm* func_SetAllianceOneWay_LuaFuncDef();
  CScrLuaInitForm* func_SetAlliedVictory_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `IsAlly`.
   */
  CScrLuaInitForm* func_IsAllySim_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `IsEnemy`.
   */
  CScrLuaInitForm* func_IsEnemySim_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `IsNeutral`.
   */
  CScrLuaInitForm* func_IsNeutralSim_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `ArmyIsCivilian`.
   */
  CScrLuaInitForm* func_ArmyIsCivilian_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `SetArmyColorIndex`.
   */
  CScrLuaInitForm* func_SetArmyColorIndex_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `SetArmyFactionIndex`.
   */
  CScrLuaInitForm* func_SetArmyFactionIndex_LuaFuncDef();
  CScrLuaInitForm* func_SetArmyAIPersonality_LuaFuncDef();
  CScrLuaInitForm* func_SetArmyColor_LuaFuncDef();
  CScrLuaInitForm* func_SetArmyShowScore_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `AddBuildRestriction`.
   */
  CScrLuaInitForm* func_AddBuildRestriction_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `RemoveBuildRestriction`.
   */
  CScrLuaInitForm* func_RemoveBuildRestriction_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `OkayToMessWithArmy`.
   */
  CScrLuaInitForm* func_OkayToMessWithArmy_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `ArmyIsOutOfGame`.
   */
  CScrLuaInitForm* func_ArmyIsOutOfGame_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `SetArmyOutOfGame`.
   */
  CScrLuaInitForm* func_SetArmyOutOfGame_LuaFuncDef();

  /**
   * Forwards `register_GetArmyBrain_LuaFuncDef` to `func_GetArmyBrain_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetArmyBrain_LuaFuncDef();

  /**
   * Forwards `register_GenerateArmyStart_LuaFuncDef` to `func_GenerateArmyStart_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GenerateArmyStart_LuaFuncDef();

  /**
   * Forwards `register_SetArmyPlans_LuaFuncDef` to `func_SetArmyPlans_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetArmyPlans_LuaFuncDef();

  /**
   * Forwards `register_InitializeArmyAI_LuaFuncDef` to `func_InitializeArmyAI_LuaFuncDef`.
   */
  CScrLuaInitForm* register_InitializeArmyAI_LuaFuncDef();

  /**
   * Forwards `register_ArmyInitializePrebuiltUnits_LuaFuncDef` to `func_ArmyInitializePrebuiltUnits_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ArmyInitializePrebuiltUnits_LuaFuncDef();

  /**
   * Forwards `register_ArmyGetHandicap_LuaFuncDef` to `func_ArmyGetHandicap_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ArmyGetHandicap_LuaFuncDef();

  /**
   * Forwards `register_GetArmyUnitCap_LuaFuncDef` to `func_GetArmyUnitCap_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetArmyUnitCap_LuaFuncDef();

  /**
   * Forwards `register_SetArmyUnitCap_LuaFuncDef` to `func_SetArmyUnitCap_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetArmyUnitCap_LuaFuncDef();

  /**
   * Forwards `register_SetIgnoreArmyUnitCap_LuaFuncDef` to `func_SetIgnoreArmyUnitCap_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetIgnoreArmyUnitCap_LuaFuncDef();

  /**
   * Forwards `register_CreateInitialArmyUnit_LuaFuncDef` to `func_CreateInitialArmyUnit_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CreateInitialArmyUnit_LuaFuncDef();

  /**
   * Forwards `register_SetAlliance_LuaFuncDef` to `func_SetAlliance_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetAlliance_LuaFuncDef();

  /**
   * Forwards `register_SetAllianceOneWay_LuaFuncDef` to `func_SetAllianceOneWay_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetAllianceOneWay_LuaFuncDef();

  /**
   * Forwards `register_IsEnemySim_LuaFuncDef` to `func_IsEnemySim_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IsEnemySim_LuaFuncDef();

  /**
   * Forwards `register_IsNeutralSim_LuaFuncDef` to `func_IsNeutralSim_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IsNeutralSim_LuaFuncDef();

  /**
   * Forwards `register_SetArmyFactionIndex_LuaFuncDef` to `func_SetArmyFactionIndex_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetArmyFactionIndex_LuaFuncDef();

  /**
   * Forwards `register_SetArmyColor_LuaFuncDef` to `func_SetArmyColor_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetArmyColor_LuaFuncDef();

  /**
   * Forwards `register_AddBuildRestriction_LuaFuncDef` to `func_AddBuildRestriction_LuaFuncDef`.
   */
  CScrLuaInitForm* register_AddBuildRestriction_LuaFuncDef();

  /**
   * Forwards `register_RemoveBuildRestriction_LuaFuncDef` to `func_RemoveBuildRestriction_LuaFuncDef`.
   */
  CScrLuaInitForm* register_RemoveBuildRestriction_LuaFuncDef();

  /**
   * Forwards `register_ArmyIsOutOfGame_LuaFuncDef` to `func_ArmyIsOutOfGame_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ArmyIsOutOfGame_LuaFuncDef();

  /**
   * Forwards `register_SetArmyOutOfGame_LuaFuncDef` to `func_SetArmyOutOfGame_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetArmyOutOfGame_LuaFuncDef();

} // namespace moho
