// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of Unit.cpp, included there: consumption, production and weak references.

/**
 * Rebuilds unit upkeep request lanes for active/inactive economy
 * consumption and dispatches matching Lua script callbacks.
 */
void Unit::SetConsumptionActive(
  const bool isActive
)
{
  const bool oldConsumptionIsActive = ConsumptionActive;
  ConsumptionActive = isActive;

  SEconValue newConsumption{};
  newConsumption.energy = mUnitVarDat.mAttributes.consumptionPerSecondEnergy * 0.1f;
  newConsumption.mass = mUnitVarDat.mAttributes.consumptionPerSecondMass * 0.1f;

  if (mConsumptionData == nullptr) {
    auto* const request = new CEconRequest{};
    request->mRequested = newConsumption;
    request->mGranted.energy = 0.0f;
    request->mGranted.mass = 0.0f;

    if (ArmyRef != nullptr) {
      if (CEconomy* const economyInfo = ArmyRef->GetEconomy(); economyInfo != nullptr) {
        request->mNode.ListLinkBefore(&economyInfo->mConsumptionData);
      }
    }

    if (mConsumptionData != nullptr) {
      mConsumptionData->mNode.ListUnlink();
      delete mConsumptionData;
    }
    mConsumptionData = request;
  }

  if (!ConsumptionActive) {
    // The unspent grant goes back into the army's production pool
    // (`GetEconomy() + 8` = mResources), so it is banked as income on the next
    // economy tick -- not straight into mStored.
    if (mConsumptionData != nullptr && ArmyRef != nullptr) {
      if (CEconomy* const economyInfo = ArmyRef->GetEconomy(); economyInfo != nullptr) {
        economyInfo->mResources.energy += mConsumptionData->mGranted.energy;
        economyInfo->mResources.mass += mConsumptionData->mGranted.mass;
        // Added in our engine implementation: paid back once, not again at every further call.
        if (SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes)) {
          mConsumptionData->mGranted.energy = 0.0f;
          mConsumptionData->mGranted.mass = 0.0f;
        }
      }
    }

    newConsumption.energy = 0.0f;
    newConsumption.mass = 0.0f;
  }

  if (mConsumptionData != nullptr) {
    mConsumptionData->mRequested = newConsumption;
  }

  mUnitVarDat.mMaintainenceCost.ENERGY = newConsumption.energy;
  mUnitVarDat.mMaintainenceCost.MASS = newConsumption.mass;

  if (ConsumptionActive != oldConsumptionIsActive) {
    if (ConsumptionActive) {
      CallbackStr("OnConsumptionActive");
    } else {
      CallbackStr("OnConsumptionInActive");
    }
  }
}

/**
 * Writes one production-active flag lane and dispatches matching
 * `OnProductionActive` / `OnProductionInActive` script callbacks.
 */
void Unit::SetProductionActive(
  const bool isActive
)
{
  ProductionActive = isActive;
  (void)RunScript(isActive ? kUnitOnProductionActiveScript : kUnitOnProductionInactiveScript);
}

namespace
{
  /**
   * Collapse one weak reference slot to the referenced entity's id, or to the `0xF0000000` sentinel when the slot is
   * empty or its target has died. `Unit::Sync` publishes four of these into the sync payload.
   */
  template <class TObject>
  [[nodiscard]] moho::EntId WeakRefEntityId(
    const moho::WeakPtr<TObject>& weak
  ) noexcept
  {
    const TObject* const target = weak.GetObjectPtr();
    return target != nullptr ? target->id_ : kNoCreatorEntityId;
  }

  /**
   * A weapon's effective min/max radius: the live attribute when it has been
   * set, otherwise the blueprint default.
   */
  [[nodiscard]] float ResolveWeaponRadius(
    const float attributeRadius,
    const moho::RUnitBlueprintWeapon* const blueprint,
    float moho::RUnitBlueprintWeapon::* const blueprintRadius
  ) noexcept
  {
    return attributeRadius < 0.0f ? blueprint->*blueprintRadius : attributeRadius;
  }
} // namespace

/**
 * Refreshes the on-demand half of `VarDat()` and chains into `Entity::Sync`. Everything behind `NeedSyncGameData` is
 * republished only when some gameplay path has marked the unit dirty.
 */
void Unit::Sync(
  SSyncData* const syncData
)
{
  RefreshSyncBlock();
  Entity::Sync(syncData);
}

namespace moho
{
  /**
   * Added in our engine implementation: RefreshSyncBlock assigns the two pose handles from the
   * actor's fields instead of through a getter's copy. The copy only held a pose the actor still
   * holds, so dropping it frees nothing earlier; an unchanged handle then costs no reference-count
   * change at all. It still waits for the actor's queued pose update first, as the getter does.
   */
  bool sim_UnitSyncHandleAssign = true;
  TConVar<bool> gTConVar_sim_UnitSyncHandleAssign(
    "sim_UnitSyncHandleAssign",
    "Unit sync refreshes assign pose handles from the animation actor's fields, without a getter's copy (same sim).",
    &sim_UnitSyncHandleAssign
  );
} // namespace moho

void Unit::RefreshSyncBlock(
  std::shared_ptr<CAniPose>* const releasedPose,
  std::shared_ptr<CAniPose>* const releasedPriorPose
)
{
  if (NeedSyncGameData) {
#if SCFA_ARCH_64BIT
    NoteSyncColdChanged(); // sim_SyncUnitDelta: ids, silo counts and weapon infos are rewritten
#endif
    SSTIUnitVariableData& varDat = VarDat();

    varDat.mCreator = WeakRefEntityId<Unit>(CreatorRef);
    varDat.mFocusUnit = WeakRefEntityId<Entity>(FocusEntityRef);
    varDat.mGuardedUnit = WeakRefEntityId<Unit>(GuardedUnitRef);
    varDat.mTargetBlip = WeakRefEntityId<Entity>(TargetBlipEntityRef);

    varDat.mTacticalSiloBuildCount = AiSiloBuild != nullptr ? AiSiloBuild->SiloGetBuildCount(SILOTYPE_Tactical) : 0;
    varDat.mNukeSiloBuildCount = AiSiloBuild != nullptr ? AiSiloBuild->SiloGetBuildCount(SILOTYPE_Nuke) : 0;
    varDat.mTacticalSiloStorageCount = AiSiloBuild != nullptr ? AiSiloBuild->SiloGetStorageCount(SILOTYPE_Tactical) : 0;
    varDat.mNukeSiloStorageCount = AiSiloBuild != nullptr ? AiSiloBuild->SiloGetStorageCount(SILOTYPE_Nuke) : 0;
    varDat.mTacticalSiloMaxStorageCount =
      AiSiloBuild != nullptr ? AiSiloBuild->SiloGetMaxStorageCount(SILOTYPE_Tactical) : 0;
    varDat.mNukeSiloMaxStorageCount = AiSiloBuild != nullptr ? AiSiloBuild->SiloGetMaxStorageCount(SILOTYPE_Nuke) : 0;

    if (!IsDead() && !DestroyQueued()) {
      const std::int32_t weaponCount = AiAttacker != nullptr ? AiAttacker->GetWeaponCount() : 0;

      scfa::fastvector_n<UnitWeaponInfo, 1>& weaponInfo = varDat.mWeaponInfo;
      if (static_cast<std::size_t>(weaponCount) > weaponInfo.size()) {
        weaponInfo.resize(static_cast<std::size_t>(weaponCount), UnitWeaponInfo{});
      }

      for (std::int32_t index = 0; index < weaponCount; ++index) {
        CAiAttackerImpl* const attacker = AiAttacker;
        if (attacker == nullptr) {
          continue;
        }

        const UnitWeapon* const weapon = attacker->GetWeapon(index);
        if (weapon == nullptr) {
          continue;
        }

        UnitWeaponInfo& snapshot = weaponInfo[static_cast<std::size_t>(index)];

        {
          EntityCategorySet category;
          snapshot.mCat1 = *weapon->GetCat1(&category);
        }
        {
          EntityCategorySet category;
          snapshot.mCat2 = *weapon->GetCat2(&category);
        }

        snapshot.mLayer = weapon->mFireTargetLayerCaps;

        const CWeaponAttributes& attributes = weapon->mAttributes;
        snapshot.mMinRadius =
          ResolveWeaponRadius(attributes.mMinRadius, attributes.mBlueprint, &RUnitBlueprintWeapon::MinRadius);
        snapshot.mMaxRadius =
          ResolveWeaponRadius(attributes.mMaxRadius, attributes.mBlueprint, &RUnitBlueprintWeapon::MaxRadius);

        if (weapon->mWeaponBlueprint != nullptr) {
          snapshot.mUIMinRangeVisualId = weapon->mWeaponBlueprint->UIMinRangeVisualId;
          snapshot.mUIMaxRangeVisualId = weapon->mWeaponBlueprint->UIMaxRangeVisualId;
        }

        // The blueprint's own effective radius wins when it is set; otherwise
        // the weapon falls back to whatever it resolved as its max range.
        if (weapon->mWeaponBlueprint != nullptr && weapon->mWeaponBlueprint->EffectiveRadius >= 0.0f) {
          snapshot.mEffectiveRadius = weapon->mWeaponBlueprint->EffectiveRadius;
        } else {
          snapshot.mEffectiveRadius =
            ResolveWeaponRadius(attributes.mMaxRadius, attributes.mBlueprint, &RUnitBlueprintWeapon::MaxRadius);
        }
      }
    }

    NeedSyncGameData = false;
  }

  if (!POSE_HoldClientHandles(*AniActor)) {
    if (VarDat().mSharedPose.get() != nullptr || VarDat().mPriorSharedPose.get() != nullptr) {
      std::shared_ptr<CAniPose> none;
      std::shared_ptr<CAniPose> nonePrior;
      if (releasedPose != nullptr) {
        releasedPose->swap(VarDat().mSharedPose);
      } else {
        VarDat().mSharedPose.swap(none);
      }
      if (releasedPriorPose != nullptr) {
        releasedPriorPose->swap(VarDat().mPriorSharedPose);
      } else {
        VarDat().mPriorSharedPose.swap(nonePrior);
      }
    }
    return;
  }
  if (sim_UnitSyncHandleAssign) {
    POSE_WaitFor(AniActor); // what GetPoseShared did first (sim_ParallelPose): this tick's queued update is done
#if SCFA_ARCH_64BIT
    // sim_SyncWalkChunks: assigning a handle to itself still counts the pose up and down.
    if (sim_SyncWalkChunks) {
      if (VarDat().mSharedPose.get() != AniActor->mPose.get()) {
        VarDat().mSharedPose = AniActor->mPose;
      }
      if (VarDat().mPriorSharedPose.get() != AniActor->mPriorPose.get()) {
        VarDat().mPriorSharedPose = AniActor->mPriorPose;
      }
      return;
    }
#endif
  }
  if (releasedPose != nullptr) {
    releasedPose->swap(VarDat().mSharedPose);
  }
  if (sim_UnitSyncHandleAssign) {
    VarDat().mSharedPose = AniActor->mPose;
  } else {
    VarDat().mSharedPose = AniActor->GetPoseShared();
  }
  if (releasedPriorPose != nullptr) {
    releasedPriorPose->swap(VarDat().mPriorSharedPose);
  }
  if (sim_UnitSyncHandleAssign) {
    VarDat().mPriorSharedPose = AniActor->mPriorPose;
  } else {
    VarDat().mPriorSharedPose = AniActor->GetPriorPoseShared();
  }
}
