// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "moho/sim/CSimConVarBase.h"

namespace moho
{
  /**
   * Sim console variables read outside the console; defined in
   * SimStartupRegistrations.cpp next to their `DoSimCommand` aliases.
   */
  extern TSimConVar<float> gSimConVar_tree_AccelFactor;
  extern TSimConVar<float> gSimConVar_tree_SpringFactor;
  extern TSimConVar<float> gSimConVar_tree_DampFactor;
  extern TSimConVar<float> gSimConVar_tree_UprootFactor;
  extern TSimConVar<bool> gSimConVar_ShowRaisedPlatforms;
  extern TSimConVar<bool> gSimConVar_AI_RenderBombDropZone;
  extern TSimConVar<float> gSimConVar_RandomElevationOffset;
  extern TSimConVar<float> gSimConVar_AirLookAheadMult;
  extern TSimConVar<int> gSimConVar_path_UnreachableTimeoutSearchSteps;

  class CScrLuaInitForm;

  /**
   * Underlying Lua function-definition publishers referenced by this thunk pack.
   */
  CScrLuaInitForm* func_EntityCreatePropAtBone_LuaFuncDef();
  CScrLuaInitForm* func_SplitProp_LuaFuncDef();
  /**
   * Publishes the `Entity:PushOver(nx, ny, nz, depth)` Lua binder form.
   */
  CScrLuaInitForm* func_EntityPushOver_LuaFuncDef();
  /**
   * Publishes the `Prop:AddBoundedProp(priority)` Lua binder form.
   */
  CScrLuaInitForm* func_PropAddBoundedProp_LuaFuncDef();
  CScrLuaInitForm* func_CreatePropHPR_LuaFuncDef();
  CScrLuaInitForm* func_CreateProp_LuaFuncDef();
  CScrLuaInitForm* func_CreateResourceDeposit_LuaFuncDef();
  CScrLuaInitForm* func_SpecFootprints_LuaFuncDef();
  CScrLuaInitForm* func_ShouldCreateInitialArmyUnits_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipGetBlueprint_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipGetSource_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsSeenEver_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsSeenNow_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsMaybeDead_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsOnOmni_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsOnSonar_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsOnRadar_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsKnownFake_LuaFuncDef();

  /**
   * Declares `CollisionBeamEntity` as deriving from `Entity` for the Lua class
   * system.
   */
  CScrLuaInitForm* register_CollisionBeamEntityLuaBaseClass();

  /**
   * Saves the current `sim` Lua-init form chain head and replaces it with the
   * startup lane anchor for `startupLane23`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_prependStartupLane23();

  /**
   * Publishes `MotorFallDown`'s method table as `moho.MotorFallDown`.
   */
  CScrLuaInitForm* register_moho_MotorFallDown();

  /**
   * Saves the current `sim` Lua-init form chain head and replaces it with the
   * startup lane anchor for `startupLane25`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_prependStartupLane25();

  /**
   * Declares `Projectile` as deriving from `Entity` for the Lua class system.
   */
  CScrLuaInitForm* register_ProjectileLuaBaseClass();

  /**
   * Saves the current `sim` Lua-init form chain head and replaces it with the
   * startup lane anchor for `startupLane27`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_prependStartupLane27();

  /**
   * Declares `Unit` as deriving from `Entity` for the Lua class system, which
   * is what makes inherited entity methods resolve on a unit.
   */
  CScrLuaInitForm* register_UnitLuaBaseClass();

  /**
   * Declares `Prop` as deriving from `Entity` for the Lua class system.
   */
  CScrLuaInitForm* register_PropLuaBaseClass();

  /**
   * Forwards `register_SpecFootprints_LuaFuncDef` to
   * `func_SpecFootprints_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SpecFootprints_LuaFuncDef();

  /**
   * Forwards `register_CreateResourceDeposit_LuaFuncDef` to
   * `func_CreateResourceDeposit_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CreateResourceDeposit_LuaFuncDef();

  /**
   * Saves the current `sim` Lua-init form chain head and replaces it with the
   * startup lane anchor for `startupLane30`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_prependStartupLane30();

  /**
   * Forwards `register_EntityCreatePropAtBone_LuaFuncDef` to `func_EntityCreatePropAtBone_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityCreatePropAtBone_LuaFuncDef();

  /**
   * Forwards `register_SplitProp_LuaFuncDef` to `func_SplitProp_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SplitProp_LuaFuncDef();

  /**
   * Forwards `register_EntityPushOver_LuaFuncDef` to `func_EntityPushOver_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityPushOver_LuaFuncDef();

  /**
   * Forwards `register_PropAddBoundedProp_LuaFuncDef` to `func_PropAddBoundedProp_LuaFuncDef`.
   */
  CScrLuaInitForm* register_PropAddBoundedProp_LuaFuncDef();

  /**
   * Forwards `register_CreateProp_LuaFuncDef` to `func_CreateProp_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CreateProp_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_EndGame_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EndGame_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_IsGameOver_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IsGameOver_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_GetEntityById_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetEntityById_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_GetUnitByIdSim_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetUnitByIdSim_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_ClearBuildTemplates_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ClearBuildTemplates_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_RenderOverlayIntel_LuaFuncDef`.
   */
  CScrLuaInitForm* register_RenderOverlayIntel_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_RenderOverlayEconomy_LuaFuncDef`.
   */
  CScrLuaInitForm* register_RenderOverlayEconomy_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_GetUnitByIdUser_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetUnitByIdUser_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_EntityCategoryContainsSim_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityCategoryContains_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_SimConExecute_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SimConExecute_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_FlattenMapRect_LuaFuncDef`.
   */
  CScrLuaInitForm* register_FlattenMapRect_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_EntityCategoryFilterDownSim_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityCategoryFilterDownSim_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_EntityCategoryCount_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityCategoryCount_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_GenerateRandomOrientation_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GenerateRandomOrientation_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_GetGameTimeSecondsSim_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetGameTimeSecondsSim_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_GetGameTick_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetGameTick_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_GetSystemTimeSecondsOnlyForProfileUse_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetSystemTimeSecondsOnlyForProfileUse_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_Warp_LuaFuncDef`.
   */
  CScrLuaInitForm* register_Warp_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_ChangeUnitArmy_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ChangeUnitArmy_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_GetTerrainHeight_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetTerrainHeight_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_GetSurfaceHeight_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetSurfaceHeight_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_GetTerrainTypeOffset_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetTerrainTypeOffset_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_GetTerrainType_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetTerrainType_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_SetTerrainType_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetTerrainType_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_SetTerrainTypeRect_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetTerrainTypeRect_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_SetPlayableRect_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetPlayableRect_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_FlushIntelInRect_LuaFuncDef`.
   */
  CScrLuaInitForm* register_FlushIntelInRect_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_GetUnitBlueprintByName_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetUnitBlueprintByName_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_SetArmyStatsSyncArmy_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetArmyStatsSyncArmy_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_DrawLine_LuaFuncDef`.
   */
  CScrLuaInitForm* register_DrawLine_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_DrawCircle_LuaFuncDef`.
   */
  CScrLuaInitForm* register_DrawCircle_LuaFuncDef();

  /**
   * Prepends moho-weapon Lua-init anchor to the active `sim` init chain.
   */
  CScrLuaInitForm* register_moho_weapon_methods();

  /**
   * Saves the current `sim` Lua-init form head and relinks the chain to the
   * recon-blip anchor-A lane.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_reconBlipAnchorA();

  /**
   * Declares `ReconBlip` as deriving from `Entity` for the Lua class system.
   */
  CScrLuaInitForm* register_ReconBlipLuaBaseClass();

  /**
   * Allocates the next Lua metatable-factory object index and stores it in the
   * `CScrLuaMetatableFactory<ReconBlip>` startup index lane.
   */
  int register_CScrLuaMetatableFactory_ReconBlip_Index();

  /**
   * Allocates the next Lua metatable-factory object index and stores it in the
   * `CScrLuaMetatableFactory<Entity>` startup index lane.
   */
  int register_CScrLuaMetatableFactory_Entity_Index();

  /**
   * Forwards startup thunk into `func_ReconBlipGetBlueprint_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ReconBlipGetBlueprint_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_ReconBlipGetSource_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ReconBlipGetSource_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_ReconBlipIsSeenEver_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ReconBlipIsSeenEver_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_ReconBlipIsSeenNow_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ReconBlipIsSeenNow_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_ReconBlipIsMaybeDead_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ReconBlipIsMaybeDead_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_ReconBlipIsOnOmni_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ReconBlipIsOnOmni_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_ReconBlipIsOnSonar_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ReconBlipIsOnSonar_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_ReconBlipIsOnRadar_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ReconBlipIsOnRadar_LuaFuncDef();

  /**
   * Forwards startup thunk into `func_ReconBlipIsKnownFake_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ReconBlipIsKnownFake_LuaFuncDef();

} // namespace moho
