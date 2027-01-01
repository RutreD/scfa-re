// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

struct lua_State;

namespace moho
{
  class CScrLuaInitForm;

  // Underlying Lua function-definition publishers referenced by this thunk pack.

  /**
   * Publishes the global `CreateAimController(...)` Lua binder.
   */
  CScrLuaInitForm* func_CreateAimController_LuaFuncDef();
  CScrLuaInitForm* func_CAimManipulatorSetFiringArc_LuaFuncDef();
  CScrLuaInitForm* func_CAimManipulatorSetResetPoseTime_LuaFuncDef();
  CScrLuaInitForm* func_CAimManipulatorOnTarget_LuaFuncDef();
  CScrLuaInitForm* func_CAimManipulatorSetEnabled_LuaFuncDef();
  CScrLuaInitForm* func_CAimManipulatorGetHeadingPitch_LuaFuncDef();
  CScrLuaInitForm* func_CAimManipulatorSetHeadingPitch_LuaFuncDef();
  CScrLuaInitForm* func_CAimManipulatorSetAimHeadingOffset_LuaFuncDef();

  /**
   * Publishes the global `CreateFootPlantController(...)` Lua binder.
   */
  CScrLuaInitForm* func_CreateFootPlantController_LuaFuncDef();

  /**
   * Publishes the global `CreateBuilderArmController(...)` Lua binder.
   */
  CScrLuaInitForm* func_CreateBuilderArmController_LuaFuncDef();

  /**
   * Builds the cached `CBuilderArmManipulator` Lua metatable object into the
   * caller-provided destination.
   */
  LuaPlus::LuaObject* func_CreateLuaBuilderArmObject(LuaPlus::LuaObject* object, LuaPlus::LuaState* state);

  /**
   * Builds the cached `CAimManipulator` Lua metatable object into the
   * caller-provided destination.
   */
  LuaPlus::LuaObject* func_CreateLuaAimManipulatorObject(LuaPlus::LuaObject* object, LuaPlus::LuaState* state);

  /**
   * Builds the cached `CBoneEntityManipulator` Lua metatable object into the
   * caller-provided destination.
   */
  LuaPlus::LuaObject* func_CreateLuaBoneEntityManipulatorObject(LuaPlus::LuaObject* object, LuaPlus::LuaState* state);

  /**
   * Builds the cached `CFootPlantManipulator` Lua metatable object into the
   * caller-provided destination.
   */
  LuaPlus::LuaObject* func_CreateLuaFootPlantManipulatorObject(LuaPlus::LuaObject* object, LuaPlus::LuaState* state);

  /**
   * Publishes the `CBoneEntityManipulator:SetPivot(x, y, z)` Lua binder.
   */
  CScrLuaInitForm* func_CBoneEntityManipulatorSetPivot_LuaFuncDef();

  /**
   * Publishes the `Entity:AttachBoneToEntityBone(...)` Lua binder.
   */
  CScrLuaInitForm* func_EntityAttachBoneToEntityBone_LuaFuncDef();

  /**
   * Publishes the `CBuilderArmManipulator:SetAimingArc(...)` Lua binder.
   */
  CScrLuaInitForm* func_CBuilderArmManipulatorSetAimingArc_LuaFuncDef();

  /**
   * Publishes the `CBuilderArmManipulator:GetHeadingPitch()` Lua binder.
   */
  CScrLuaInitForm* func_CBuilderArmManipulatorGetHeadingPitch_LuaFuncDef();

  /**
   * Publishes the `CBuilderArmManipulator:SetHeadingPitch(heading, pitch)` Lua
   * binder.
   */
  CScrLuaInitForm* func_CBuilderArmManipulatorSetHeadingPitch_LuaFuncDef();
  CScrLuaInitForm* func_IAniManipulatorSetPrecedence_LuaFuncDef();
  CScrLuaInitForm* func_IAniManipulatorEnable_LuaFuncDef();
  CScrLuaInitForm* func_IAniManipulatorDisable_LuaFuncDef();
  CScrLuaInitForm* func_IAniManipulatorDestroy_LuaFuncDef();
  CScrLuaInitForm* func_CreateAnimator_LuaFuncDef();

  /**
   * Publishes the `CAnimationManipulator:PlayAnim(...)` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorPlayAnim_LuaFuncDef();
  CScrLuaInitForm* func_CAnimationManipulatorGetRate_LuaFuncDef();
  CScrLuaInitForm* func_CAnimationManipulatorSetRate_LuaFuncDef();
  CScrLuaInitForm* func_CAnimationManipulatorGetAnimationFraction_LuaFuncDef();
  CScrLuaInitForm* func_CAnimationManipulatorSetAnimationFraction_LuaFuncDef();
  CScrLuaInitForm* func_CAnimationManipulatorGetAnimationTime_LuaFuncDef();
  CScrLuaInitForm* func_CAnimationManipulatorSetAnimationTime_LuaFuncDef();
  CScrLuaInitForm* func_CAnimationManipulatorGetAnimationDuration_LuaFuncDef();
  CScrLuaInitForm* func_CAnimationManipulatorSetBoneEnabled_LuaFuncDef();
  CScrLuaInitForm* func_CAnimationManipulatorSetOverwriteMode_LuaFuncDef();
  CScrLuaInitForm* func_CAnimationManipulatorSetDisableOnSignal_LuaFuncDef();
  CScrLuaInitForm* func_CAnimationManipulatorSetDirectionalAnim_LuaFuncDef();

  /**
   * Publishes the `CRotateManipulator:ClearGoal()` Lua binder.
   */
  CScrLuaInitForm* func_CRotateManipulatorClearGoal_LuaFuncDef();
  CScrLuaInitForm* func_CreateRotator_LuaFuncDef();

  /**
   * Publishes the `CRotateManipulator:SetSpinDown(flag)` Lua binder.
   */
  CScrLuaInitForm* func_CRotateManipulatorSetSpinDown_LuaFuncDef();

  /**
   * Publishes the `CRotateManipulator:SetGoal(degrees)` Lua binder.
   */
  CScrLuaInitForm* func_CRotateManipulatorSetGoal_LuaFuncDef();

  /**
   * Publishes the `CRotateManipulator:SetSpeed(...)` Lua binder.
   */
  CScrLuaInitForm* func_CRotateManipulatorSetSpeed_LuaFuncDef();

  /**
   * Publishes the `CRotateManipulator:SetTargetSpeed(...)` Lua binder.
   */
  CScrLuaInitForm* func_CRotateManipulatorSetTargetSpeed_LuaFuncDef();

  /**
   * Publishes the `CRotateManipulator:SetAccel(...)` Lua binder.
   */
  CScrLuaInitForm* func_CRotateManipulatorSetAccel_LuaFuncDef();

  /**
   * Publishes the `CRotateManipulator:ClearFollowBone()` Lua binder.
   */
  CScrLuaInitForm* func_CRotateManipulatorClearFollowBone_LuaFuncDef();

  /**
   * Publishes the `CRotateManipulator:SetFollowBone(bone)` Lua binder.
   */
  CScrLuaInitForm* func_CRotateManipulatorSetFollowBone_LuaFuncDef();

  /**
   * Publishes the `CRotateManipulator:GetCurrentAngle()` Lua binder.
   */
  CScrLuaInitForm* func_CRotateManipulatorGetCurrentAngle_LuaFuncDef();

  /**
   * Publishes the `CRotateManipulator:SetCurrentAngle(angle)` Lua binder.
   */
  CScrLuaInitForm* func_CRotateManipulatorSetCurrentAngle_LuaFuncDef();
  CScrLuaInitForm* func_CreateSlaver_LuaFuncDef();
  CScrLuaInitForm* func_CSlaveManipulatorSetMaxRate_LuaFuncDef();
  CScrLuaInitForm* func_CreateSlider_LuaFuncDef();
  CScrLuaInitForm* func_CSlideManipulatorSetWorldUnits_LuaFuncDef();
  CScrLuaInitForm* func_CSlideManipulatorSetSpeed_LuaFuncDef();
  CScrLuaInitForm* func_CSlideManipulatorSetAcceleration_LuaFuncDef();
  CScrLuaInitForm* func_CSlideManipulatorSetDeceleration_LuaFuncDef();
  CScrLuaInitForm* func_CSlideManipulatorSetGoal_LuaFuncDef();
  CScrLuaInitForm* func_CSlideManipulatorBeenDestroyed_LuaFuncDef();
  CScrLuaInitForm* func_CreateStorageManip_LuaFuncDef();

  /**
   * Publishes the global `CreateThrustController(...)` Lua binder.
   */
  CScrLuaInitForm* func_CreateThrustController_LuaFuncDef();
  /**
   * Builds the cached `CThrustManipulator` Lua metatable object into the
   * caller-provided destination.
   */
  LuaPlus::LuaObject* func_CreateLuaCThrustManipulator(LuaPlus::LuaObject* object, LuaPlus::LuaState* state);

  /**
   * Returns the cached metatable object used for `CRotateManipulator` Lua
   * userdata construction paths.
   */
  LuaPlus::LuaObject CreateRotateManipulatorLuaMetatable(LuaPlus::LuaState* state);

  /**
   * Publishes the `CThrustManipulator:SetThrustingParam(...)` Lua binder.
   */
  CScrLuaInitForm* func_CThrustManipulatorSetThrustingParam_LuaFuncDef();

  /**
   * Unwraps raw Lua callback state and forwards to
   * `cfunc_CThrustManipulatorSetThrustingParamL`.
   */
  int cfunc_CThrustManipulatorSetThrustingParam(lua_State* luaContext);

  /**
   * Validates and reads thrust-cap/turn parameters from Lua, then writes them
   * to one `CThrustManipulator` runtime lane.
   */
  int cfunc_CThrustManipulatorSetThrustingParamL(LuaPlus::LuaState* state);
  CScrLuaInitForm* func_CreateCollisionDetector_LuaFuncDef();
  CScrLuaInitForm* func_CCollisionManipulatorEnableTerrainCheck_LuaFuncDef();
  CScrLuaInitForm* func_CCollisionManipulatorEnable_LuaFuncDef();
  CScrLuaInitForm* func_CCollisionManipulatorDisable_LuaFuncDef();
  CScrLuaInitForm* func_CCollisionManipulatorWatchBone_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CreateAimController_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CreateAimController_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAimManipulatorSetFiringArc_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAimManipulatorSetFiringArc_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAimManipulatorSetResetPoseTime_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CAimManipulatorSetResetPoseTime_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAimManipulatorOnTarget_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAimManipulatorOnTarget_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAimManipulatorSetEnabled_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAimManipulatorSetEnabled_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAimManipulatorGetHeadingPitch_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CAimManipulatorGetHeadingPitch_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAimManipulatorSetHeadingPitch_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CAimManipulatorSetHeadingPitch_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAimManipulatorSetAimHeadingOffset_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CAimManipulatorSetAimHeadingOffset_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CBoneEntityManipulatorSetPivot_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CBoneEntityManipulatorSetPivot_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_EntityAttachBoneToEntityBone_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityAttachBoneToEntityBone_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CreateBuilderArmController_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CreateBuilderArmController_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CBuilderArmManipulatorSetAimingArc_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CBuilderArmManipulatorSetAimingArc_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CBuilderArmManipulatorGetHeadingPitch_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CBuilderArmManipulatorGetHeadingPitch_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CBuilderArmManipulatorSetHeadingPitch_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CBuilderArmManipulatorSetHeadingPitch_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CreateCollisionDetector_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CreateCollisionDetector_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CCollisionManipulatorEnableTerrainCheck_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CCollisionManipulatorEnableTerrainCheck_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CCollisionManipulatorEnable_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CCollisionManipulatorEnable_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CCollisionManipulatorDisable_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CCollisionManipulatorDisable_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CCollisionManipulatorWatchBone_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CCollisionManipulatorWatchBone_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CreateFootPlantController_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CreateFootPlantController_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_IAniManipulatorSetPrecedence_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_IAniManipulatorSetPrecedence_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_IAniManipulatorEnable_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IAniManipulatorEnable_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_IAniManipulatorDisable_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IAniManipulatorDisable_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_IAniManipulatorDestroy_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_IAniManipulatorDestroy_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CreateAnimator_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CreateAnimator_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAnimationManipulatorPlayAnim_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAnimationManipulatorPlayAnim_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAnimationManipulatorGetRate_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAnimationManipulatorGetRate_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAnimationManipulatorSetRate_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CAnimationManipulatorSetRate_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAnimationManipulatorGetAnimationFraction_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAnimationManipulatorGetAnimationFraction_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAnimationManipulatorSetAnimationFraction_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CAnimationManipulatorSetAnimationFraction_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAnimationManipulatorGetAnimationTime_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAnimationManipulatorGetAnimationTime_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAnimationManipulatorSetAnimationTime_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAnimationManipulatorSetAnimationTime_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAnimationManipulatorGetAnimationDuration_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAnimationManipulatorGetAnimationDuration_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAnimationManipulatorSetBoneEnabled_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAnimationManipulatorSetBoneEnabled_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAnimationManipulatorSetOverwriteMode_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAnimationManipulatorSetOverwriteMode_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAnimationManipulatorSetDisableOnSignal_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CAnimationManipulatorSetDisableOnSignal_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAnimationManipulatorSetDirectionalAnim_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAnimationManipulatorSetDirectionalAnim_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CreateRotator_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CreateRotator_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CRotateManipulatorSetSpinDown_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CRotateManipulatorSetSpinDown_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CRotateManipulatorSetGoal_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CRotateManipulatorSetGoal_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CRotateManipulatorClearGoal_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CRotateManipulatorClearGoal_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CRotateManipulatorSetSpeed_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CRotateManipulatorSetSpeed_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CRotateManipulatorSetTargetSpeed_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CRotateManipulatorSetTargetSpeed_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CRotateManipulatorSetAccel_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CRotateManipulatorSetAccel_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CRotateManipulatorClearFollowBone_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CRotateManipulatorClearFollowBone_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CRotateManipulatorSetFollowBone_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CRotateManipulatorSetFollowBone_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CRotateManipulatorGetCurrentAngle_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CRotateManipulatorGetCurrentAngle_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CRotateManipulatorSetCurrentAngle_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CRotateManipulatorSetCurrentAngle_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CreateSlaver_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CreateSlaver_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CSlaveManipulatorSetMaxRate_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CSlaveManipulatorSetMaxRate_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CreateSlider_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CreateSlider_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CSlideManipulatorSetWorldUnits_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CSlideManipulatorSetWorldUnits_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CSlideManipulatorSetSpeed_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CSlideManipulatorSetSpeed_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CSlideManipulatorSetAcceleration_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CSlideManipulatorSetAcceleration_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CSlideManipulatorSetDeceleration_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CSlideManipulatorSetDeceleration_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CSlideManipulatorSetGoal_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CSlideManipulatorSetGoal_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CSlideManipulatorBeenDestroyed_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CSlideManipulatorBeenDestroyed_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CreateStorageManip_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CreateStorageManip_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CreateThrustController_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CreateThrustController_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CThrustManipulatorSetThrustingParam_LuaFuncDef`.
   */
  CScrLuaInitForm* j_func_CThrustManipulatorSetThrustingParam_LuaFuncDef();
} // namespace moho
