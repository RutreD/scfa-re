// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of Unit.cpp, included there: interface and script bits.

/**
 * Queues one unit-create sync packet and marks this entity interface as
 * created for subsequent SyncInterface lanes.
 */
void Unit::CreateInterface(
  SSyncData* const syncData
)
{
  if (syncData != nullptr) {
    SCreateUnitParams createParams{};
    createParams.mEntityId = id_;
    createParams.mBlueprint = BluePrint;
    createParams.mTickCreated = mTickCreated;
    createParams.mConstDat.mBuildStateTag = mConstDat.mBuildStateTag;
    createParams.mConstDat.mStatsRoot = mConstDat.mStatsRoot;
    createParams.mConstDat.mFake = mConstDat.mFake;
    (void)QueueCreateUnitParams(syncData, createParams);
  }

  mInterfaceCreated = 1u;
#if SCFA_ARCH_64BIT
  NoteSyncColdChanged(); // sim_SyncUnitDelta: a new client unit gets a whole record first
#endif
}

/**
 * Rebuilds the per-sim command / build-queue CmdId snapshots when their source queues are marked dirty, then queues a
 * `{ id_, mUnitVarDat }` record onto `SSyncData::mUnitUpdates` with the recon-flag word set to 28.
 */
void Unit::SyncInterface(
  SSyncData* const syncData
)
{
  SSTIUnitVariableData& varData = VarDat();
  varData.mDidRefresh = false;

#if SCFA_ARCH_64BIT
  // sim_QueueHint: the queue objects are read only when a write of their flags set the unit's hint since the last sync.
  const std::uint8_t queueHint = sim_QueueHint ? mQueueHint : 3u;
#else
  const std::uint8_t queueHint = 3u;
#endif
  if ((queueHint & 1u) != 0u && CommandQueue != nullptr && CommandQueue->mNeedsRefresh) {
    varData.mCommands.ResetStorageToInline();
    AppendLiveCommandIdsToSnapshot(varData.mCommands, CommandQueue->mCommandVec);
    CommandQueue->mNeedsRefresh = false;
    varData.mDidRefresh = true;
  }

  if ((queueHint & 2u) != 0u && AiBuilder != nullptr && AiBuilder->BuilderIsFactoryQueueDirty()) {
    varData.mBuildQueue.ResetStorageToInline();
    AppendLiveCommandIdsToSnapshot(varData.mBuildQueue, AiBuilder->BuilderGetFactoryCommandQueue());
    AiBuilder->BuilderSetFactoryQueueDirty(false);
    varData.mDidRefresh = true;
  }
#if SCFA_ARCH_64BIT // sim_QueueHint
  if ((queueHint & 3u) != 0u) {
    ClearQueueSyncHint(); // both flags are clear now
  }
#endif

#if SCFA_ARCH_64BIT
  // sim_SyncUnitDelta: nothing the short record leaves out has changed since the last whole one.
  if (syncData != nullptr && mSyncColdSent != 0u && !varData.mDidRefresh && SyncUnitDeltaForPacket()) {
    QueueUnitHotUpdate(syncData, id_, varData);
    Entity::SyncInterface(syncData);
    return;
  }
  if (syncData != nullptr && SyncUnitDeltaForPacket()) {
    mSyncColdSent = 1u;
    CheckSyncUnitDelta(id_, varData, true);
  }
#endif

  // sim_ParallelSync finishes the copy on workers after the walk; otherwise the serial queue.
  SUnitVariableUpdateEntry* entry = QueueUnitVariableUpdateDeferred(syncData, id_, varData);
  if (entry == nullptr) {
    entry = QueueUnitVariableUpdate(syncData, id_, varData);
  }
  SetUnitUpdateReconFlags(entry, 28);

  Entity::SyncInterface(syncData);
}

void Unit::PrepareSyncWalk(
  SSyncWalkResult& result,
  const bool withAttached
)
{
  result.mKind = SSyncWalkResult::EKind::Serial;
  if (mInterfaceCreated == 0u && mQueueRelinkBlocked != 0u) {
    // The client has no such unit. One that stays hidden sends nothing; its queues' flags wait for its first record.
    Unit::UpdateVisibility();
    if (mOnDestroyDispatched != 0u || mVarDat.mVisibilityHidden == 0u) {
      mVarDat.mRequestRefreshUI = 0u;
      result.mKind = SSyncWalkResult::EKind::Nothing;
    }
    return;
  }
  const bool attached = !mAttachedEntities.empty() || mVarDat.mAuxValueVector.size() != 0u;
  if (
    mOnDestroyDispatched != 0u || mQueueRelinkBlocked == 0u || (attached && !withAttached) ||
#if SCFA_ARCH_64BIT
    QueueNeedsSyncRefresh() // sim_QueueHint
#else
    (CommandQueue != nullptr && CommandQueue->mNeedsRefresh) ||
    (AiBuilder != nullptr && AiBuilder->BuilderIsFactoryQueueDirty())
#endif
  ) {
    return;
  }
  Unit::UpdateVisibility();
  if (mVarDat.mVisibilityHidden == 0u) {
    return;
  }

  SSTIUnitVariableData& varData = VarDat();
  varData.mDidRefresh = false;
  if (attached) {
    result.mEntityHasIds = RefreshAttachmentIds();
  } else {
    const Entity* const parent = mAttachInfo.GetAttachTargetEntity();
    mVarDat.mAttachmentParentRef = parent != nullptr ? parent->id_ : ToRaw(EEntityIdSentinel::Invalid);
  }

  result.mKind = SSyncWalkResult::EKind::Records;
  result.mRequestRefreshUI = mVarDat.mRequestRefreshUI;
#if SCFA_ARCH_64BIT
  result.mUnitHot = mSyncColdSent != 0u && SyncUnitDeltaForPacket(); // mDidRefresh is false here
  // sim_SyncEntityDelta: the whole-record flag is set when queued. A record with attached entities' ids is whole.
  result.mEntityHot =
    (result.mUnitHot || attached) && !result.mEntityHasIds && mEntityColdSent != 0u && SyncEntityDeltaForPacket();
#endif
  result.mEntityId = id_;
  result.mUnitData = &varData;
  result.mEntityData = &mVarDat;
  mVarDat.mRequestRefreshUI = 0u;
}

/**
 * Resolves this unit's `AIDebug_<UniqueName>` stat path and clears it from
 * owning army stats.
 */
void Unit::ShowAIDebugInfo(
  const bool isEnabled
)
{
  (void)isEnabled;

  if (ArmyRef == nullptr) {
    return;
  }

  CArmyStats* const armyStats = ArmyRef->GetArmyStats();
  if (armyStats == nullptr) {
    return;
  }

  const fa::string debugStatPath = fa::string("AIDebug_") + GetUniqueName();
  armyStats->Delete(debugStatPath.c_str());
}

/**
 * Finds the first raised-platform quad covering `samplePoint` in local XZ and
 * bilinearly interpolates one additional Y offset for occupancy snap lanes.
 */
float Unit::DistanceToOccupiedRect(
  const moho::math::Vector3f* const samplePoint
)
{
  if (samplePoint == nullptr || IsDead()) {
    return 0.0f;
  }

  const RUnitBlueprint* const blueprint = GetBlueprint();
  if (blueprint == nullptr) {
    return 0.0f;
  }

  return surface_motion::RaisedPlatformHeight(blueprint->Physics, GetPosition(), *samplePoint);
}

void Unit::ToggleScriptBit(
  const int bitIndex
)
{
  const std::uint32_t shift = static_cast<std::uint32_t>(static_cast<std::uint8_t>(bitIndex)) & 0x1Fu;
  const std::uint32_t mask = 1u << shift;

  const UnitAttributes& attributes = std::as_const(*this).GetAttributes();
  if ((attributes.toggleCapsMask & mask) == 0u) {
    return;
  }

  // The TRANSPORTATION test is on the attach parent (`mAttachInfo` target),
  // not on this unit.
  if (IsUnitState(kTransportScriptBitGuardState)) {
    if (
      Entity* const attachParent = mAttachInfo.GetAttachTargetEntity();
      attachParent != nullptr && attachParent->IsInCategory("TRANSPORTATION")
    ) {
      return;
    }
  }

  if ((mUnitVarDat.mScriptbits & mask) != 0u) {
    mUnitVarDat.mScriptbits &= ~mask;
    CallbackInt("OnScriptBitClear", bitIndex);
  } else {
    mUnitVarDat.mScriptbits |= mask;
    CallbackInt("OnScriptBitSet", bitIndex);
  }

  MarkNeedsSyncGameData();
}

/**
 * Updates fire-state storage and marks the dirty-sync lane for replication.
 */
void Unit::SetFireState(
  const std::int32_t fireState
)
{
  if (mUnitVarDat.mFireState == fireState) {
    return;
  }

  mUnitVarDat.mFireState = fireState;
  MarkNeedsSyncGameData();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  preregister_UnitWeaponInfoTypeInfo_d3b904,
  moho::preregister_UnitWeaponInfoTypeInfo
)
SCFA_PREREGISTER_INIT(
  preregister_SSTIUnitVariableDataTypeInfo_d3b904,
  moho::preregister_SSTIUnitVariableDataTypeInfo
)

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
  struct UnitLuaFuncDefBootstrap
  {
    UnitLuaFuncDefBootstrap()
    {
      (void)::moho::func_UnitGetUnitId_LuaFuncDef();
      (void)::moho::func_UnitSetCreator_LuaFuncDef();
      (void)::moho::func_UnitGetCargo_LuaFuncDef();
      (void)::moho::func_UnitAlterArmor_LuaFuncDef();
      (void)::moho::func_UnitGetArmorMult_LuaFuncDef();
      (void)::moho::func_UnitClearFocusEntity_LuaFuncDef();
      (void)::moho::func_UnitSetFocusEntity_LuaFuncDef();
      (void)::moho::func_UnitGetFocusUnit_LuaFuncDef();
      (void)::moho::func_UnitGetWeapon_LuaFuncDef();
      (void)::moho::func_UnitGetWeaponCount_LuaFuncDef();
      (void)::moho::func_UnitGetTargetEntity_LuaFuncDef();
      (void)::moho::func_UnitGetHealth_LuaFuncDef();
      (void)::moho::func_UnitGetAttacker_LuaFuncDef();
      (void)::moho::func_UnitEnableManipulators_LuaFuncDef();
      (void)::moho::func_UnitKillManipulator_LuaFuncDef();
      (void)::moho::func_UnitKillManipulators_LuaFuncDef();
      (void)::moho::func_UnitScaleGetBuiltEmitter_LuaFuncDef();
      (void)::moho::func_UnitSetStrategicUnderlay_LuaFuncDef();
      (void)::moho::func_GetIsPaused_LuaFuncDef();
      (void)::moho::func_GetIsAutoMode_LuaFuncDef();
      (void)::moho::func_SetFireState_LuaFuncDef();
      (void)::moho::func_ToggleFireState_LuaFuncDef();
      (void)::moho::func_GetFireState_LuaFuncDef();
      (void)::moho::func_GetIsSubmerged_LuaFuncDef();
      (void)::moho::func_GetIsAutoSurfaceMode_LuaFuncDef();
      (void)::moho::func_UnitGetGuards_LuaFuncDef();
      (void)::moho::func_UnitGetTransportFerryBeacon_LuaFuncDef();
      (void)::moho::func_UnitGetGuardedUnit_LuaFuncDef();
      (void)::moho::func_UnitHasValidTeleportDest_LuaFuncDef();
      (void)::moho::func_UnitHasMeleeSpaceAroundTarget_LuaFuncDef();
      (void)::moho::func_UnitForceAltFootprint_LuaFuncDef();
      (void)::moho::func_UnitMeleeWarpAdjacentToTarget_LuaFuncDef();
      (void)::moho::func_UnitAddUnitToStorage_LuaFuncDef();
      (void)::moho::func_UnitGetCurrentMoveLocation_LuaFuncDef();
      (void)::moho::func_UnitGiveNukeSiloAmmo_LuaFuncDef();
      (void)::moho::func_UnitRemoveNukeSiloAmmo_LuaFuncDef();
      (void)::moho::func_UnitGetNukeSiloAmmoCount_LuaFuncDef();
      (void)::moho::func_UnitGiveTacticalSiloAmmo_LuaFuncDef();
      (void)::moho::func_UnitRemoveTacticalSiloAmmo_LuaFuncDef();
      (void)::moho::func_UnitGetTacticalSiloAmmoCount_LuaFuncDef();
      (void)::moho::func_UnitSetCustomName_LuaFuncDef();
      (void)::moho::func_UnitGetCommandQueue_LuaFuncDef();
      (void)::moho::func_UnitPrintCommandQueue_LuaFuncDef();
      (void)::moho::func_UnitIsIdleState_LuaFuncDef();
      (void)::moho::func_UnitIsStunned_LuaFuncDef();
      (void)::moho::func_UnitIsBeingBuilt_LuaFuncDef();
      (void)::moho::func_UnitIsPaused_LuaFuncDef();
      (void)::moho::func_UnitSetPaused_LuaFuncDef();
      (void)::moho::func_UnitSetConsumptionActive_LuaFuncDef();
      (void)::moho::func_UnitSetConsumptionPerSecondEnergy_LuaFuncDef();
      (void)::moho::func_UnitSetConsumptionPerSecondMass_LuaFuncDef();
      (void)::moho::func_UnitSetRegenRate_LuaFuncDef();
      (void)::moho::func_UnitRevertRegenRate_LuaFuncDef();
      (void)::moho::func_UnitSetBuildRate_LuaFuncDef();
      (void)::moho::func_UnitGetBuildRate_LuaFuncDef();
      (void)::moho::func_UnitSetProductionPerSecondEnergy_LuaFuncDef();
      (void)::moho::func_UnitSetProductionPerSecondMass_LuaFuncDef();
      (void)::moho::func_UnitGetConsumptionPerSecondEnergy_LuaFuncDef();
      (void)::moho::func_UnitGetConsumptionPerSecondMass_LuaFuncDef();
      (void)::moho::func_UnitGetProductionPerSecondEnergy_LuaFuncDef();
      (void)::moho::func_UnitGetProductionPerSecondMass_LuaFuncDef();
      (void)::moho::func_UnitGetResourceConsumed_LuaFuncDef();
      (void)::moho::func_UnitSetElevation_LuaFuncDef();
      (void)::moho::func_UnitRevertElevation_LuaFuncDef();
      (void)::moho::func_UnitSetSpeedMult_LuaFuncDef();
      (void)::moho::func_UnitSetAccMult_LuaFuncDef();
      (void)::moho::func_UnitSetTurnMult_LuaFuncDef();
      (void)::moho::func_UnitSetBreakOffTriggerMult_LuaFuncDef();
      (void)::moho::func_UnitSetBreakOffDistanceMult_LuaFuncDef();
      (void)::moho::func_UnitSetStat_LuaFuncDef();
      (void)::moho::func_UnitSetWorkProgress_LuaFuncDef();
      (void)::moho::func_UnitGetWorkProgress_LuaFuncDef();
      (void)::moho::func_UnitIsUnitState_LuaFuncDef();
      (void)::moho::func_UnitSetProductionActive_LuaFuncDef();
      (void)::moho::func_UnitSetBusy_LuaFuncDef();
      (void)::moho::func_UnitSetBlockCommandQueue_LuaFuncDef();
      (void)::moho::func_UnitSetImmobile_LuaFuncDef();
      (void)::moho::func_UnitSetUnSelectable_LuaFuncDef();
      (void)::moho::func_UnitSetDoNotTarget_LuaFuncDef();
      (void)::moho::func_UnitStopSiloBuild_LuaFuncDef();
      (void)::moho::func_UnitSetIsValidTarget_LuaFuncDef();
      (void)::moho::func_UnitIsValidTarget_LuaFuncDef();
      (void)::moho::func_UnitGetNumBuildOrders_LuaFuncDef();
      (void)::moho::func_UnitCalculateWorldPositionFromRelative_LuaFuncDef();
      (void)::moho::func_UnitSetStunned_LuaFuncDef();
      (void)::moho::func_UnitSetUnitState_LuaFuncDef();
      (void)::moho::func_GetScriptBit_LuaFuncDef();
      (void)::moho::func_UnitGetScriptBit_LuaFuncDef();
      (void)::moho::func_UnitSetScriptBit_LuaFuncDef();
      (void)::moho::func_UnitToggleScriptBit_LuaFuncDef();
      (void)::moho::func_UnitToggleFireState_LuaFuncDef();
      (void)::moho::func_UnitSetFireState_LuaFuncDef();
      (void)::moho::func_UnitGetFireState_LuaFuncDef();
      (void)::moho::func_UnitSetAutoMode_LuaFuncDef();
      (void)::moho::func_UnitAddBuildRestriction_LuaFuncDef();
      (void)::moho::func_UnitRemoveBuildRestriction_LuaFuncDef();
      (void)::moho::func_UnitRestoreBuildRestrictions_LuaFuncDef();
      (void)::moho::func_UnitAddCommandCap_LuaFuncDef();
      (void)::moho::func_UnitRemoveCommandCap_LuaFuncDef();
      (void)::moho::func_UnitRestoreCommandCaps_LuaFuncDef();
      (void)::moho::func_UnitAddToggleCap_LuaFuncDef();
      (void)::moho::func_UnitRemoveToggleCap_LuaFuncDef();
      (void)::moho::func_UnitRestoreToggleCaps_LuaFuncDef();
      (void)::moho::func_UnitTestCommandCaps_LuaFuncDef();
      (void)::moho::func_UnitTestToggleCaps_LuaFuncDef();
      (void)::moho::func_UnitGetRallyPoint_LuaFuncDef();
      (void)::moho::func_UnitGetFuelUseTime_LuaFuncDef();
      (void)::moho::func_UnitGetFuelRatio_LuaFuncDef();
      (void)::moho::func_UnitGetShieldRatio_LuaFuncDef();
      (void)::moho::func_UnitGetBlip_LuaFuncDef();
      (void)::moho::func_UnitTransportHasSpaceFor_LuaFuncDef();
      (void)::moho::func_UnitTransportHasAvailableStorage_LuaFuncDef();
      (void)::moho::func_UnitTransportDetachAllUnits_LuaFuncDef();
      (void)::moho::func_UnitShowBone_LuaFuncDef();
      (void)::moho::func_UnitHideBone_LuaFuncDef();
      (void)::moho::func_UnitSetShieldRatio_LuaFuncDef();
      (void)::moho::func_UnitSetReclaimable_LuaFuncDef();
      (void)::moho::func_UnitSetCapturable_LuaFuncDef();
      (void)::moho::func_UnitIsCapturable_LuaFuncDef();
      (void)::moho::func_UnitSetOverchargePaused_LuaFuncDef();
      (void)::moho::func_UnitIsOverchargePaused_LuaFuncDef();
      (void)::moho::func_UnitRevertCollisionShape_LuaFuncDef();
      (void)::moho::func_UnitRecoilImpulse_LuaFuncDef();
      (void)::moho::func_UnitGetCurrentLayer_LuaFuncDef();
      (void)::moho::func_UnitCanPathTo_LuaFuncDef();
      (void)::moho::func_UnitCanPathToRect_LuaFuncDef();
      (void)::moho::func_UnitIsMobile_LuaFuncDef();
      (void)::moho::func_UnitIsMoving_LuaFuncDef();
      (void)::moho::func_UnitGetNavigator_LuaFuncDef();
      (void)::moho::func_UnitGetVelocity_LuaFuncDef();
      (void)::moho::func_UnitGetStat_LuaFuncDef();
      (void)::moho::func_UnitCanBuild_LuaFuncDef();
      (void)::moho::func_UnitSetFuelUseTime_LuaFuncDef();
      (void)::moho::func_UnitSetFuelRatio_LuaFuncDef();
      (void)::moho::func_CreateUnit2_LuaFuncDef();
      (void)::moho::func_CreateUnit_LuaFuncDef();
      (void)::moho::func_CreateUnitHPR_LuaFuncDef();
    }
  };

  const UnitLuaFuncDefBootstrap gUnitLuaFuncDefBootstrap{};
} // namespace
namespace moho
{
  struct UnitConstruct : scfa::SerConstructHelper<Unit>
  {};

  struct UnitSaveConstruct : scfa::SerSaveConstructHelper<Unit>
  {};

  struct UnitSerializer : scfa::SerSaveLoadHelper<Unit>
  {};
} // namespace moho

namespace
{
  moho::UnitConstruct gUnitConstruct;

  moho::UnitSaveConstruct gUnitSaveConstruct;

  moho::UnitSerializer gUnitSerializer;
} // namespace

namespace moho
{
  struct SSTIUnitVariableDataSerializer : scfa::SerSaveLoadHelper<SSTIUnitVariableData>
  {};
} // namespace moho

namespace
{
  moho::SSTIUnitVariableDataSerializer gSSTIUnitVariableDataSerializer;
} // namespace

namespace moho
{
  struct UnitWeaponInfoSerializer : scfa::SerSaveLoadHelper<UnitWeaponInfo>
  {};
} // namespace moho

namespace
{
  moho::UnitWeaponInfoSerializer gUnitWeaponInfoSerializer;
} // namespace
