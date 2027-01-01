// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of Unit.cpp, included there: death and cleanup.

/**
 * Applies unit death gating and teardown, notifies adjacency/transport and
 * script lanes, then updates army/platoon kill-value statistics.
 */
void Unit::Kill(
  Entity* const instigator,
  const scfa::StrArg reason,
  float excessDamageRatio
)
{
  if (IsDead()) {
    return;
  }

  const bool scriptAllowsKill = RunScriptUnitBool("CheckCanBeKilled", this);
  if (!scriptAllowsKill && IsWithinPlayableRectOrNotCommander(*this)) {
    return;
  }

  // That is the HIGH state dword, so bit 9 of it is state 32+9 = 41,
  // UNITSTATE_NoCost -- what CArmyImpl's unit-cap walk skips on, so a unit
  // stops counting against the cap the moment it starts dying. Read as a
  // low-dword write it came out as state 9, UNITSTATE_TransportUnloading, which
  // every corpse then carried.
  SIM_SharedWrite(
    mUnitVarDat.mUnitStates, mUnitVarDat.mUnitStates | (1ull << static_cast<std::uint32_t>(UNITSTATE_NoCost))
  );
#if SCFA_ARCH_64BIT
  SIM_NoteUnitCostState(this); // Added in our engine implementation (sim_SubsetUnitCap)
#endif

  EntitySetTemplate<Unit> overlappingStructures{};
  if (!IsMobile()) {
    CollectAllOverlapping(&overlappingStructures, this);
    LookForStructureRebuilder();
  }

  if (Unit* const transportOwner = GetTransportedBy(); transportOwner != nullptr) {
    if (transportOwner->AiTransport != nullptr && mAttachInfo.GetAttachTargetEntity() != nullptr) {
      (void)transportOwner->AiTransport->TransportDetachUnit(this);
    }
    TransportedByRef.UnlinkFromOwnerChain();
    excessDamageRatio = 10.0f;
  }

  // The half-built test compares 0.5 against the entity build fraction,
  // not the unit's own work progress.
  if (IsBeingBuilt() && mVarDat.mFractionComplete < 0.5f) {
    excessDamageRatio = 10.0f;
  }

  (void)RunScript("SetDead");
  Entity::Kill(nullptr, "", 0.0f);
  mNeedsKillCleanup = true;
  NoteKillCleanup(); // Added in our engine implementation, sim_UnitFlagLists

  if (!IsMobile() && !IsBeingBuilt()) {
    for (Entity* const entry : overlappingStructures.mVec) {
      Unit* const adjacent = static_cast<Unit*>(entry);
      if (adjacent == nullptr) {
        continue;
      }

      RunScriptUnit("OnNotAdjacentTo", adjacent);
      adjacent->RunScriptUnit("OnNotAdjacentTo", this);
      adjacent->ReserveOgridRect(
        scfa::Rect2i{adjacent->mReservedOgridRect}
      ); // a copy: ReserveOgridRect frees (zeroes) the field before reading its argument
    }
  }

  if (AiTransport != nullptr) {
    (void)AiTransport->TransportDetachAllUnits(true);
  }

  if (CommandQueue != nullptr) {
    CommandQueue->ClearCommandQueue();
  }

  RunScriptUnitOnKilled(instigator, reason, excessDamageRatio);

  const RUnitBlueprint* const blueprint = GetBlueprint();
  float massValue = (blueprint != nullptr) ? blueprint->Economy.BuildCostMass : 0.0f;
  float energyValue = (blueprint != nullptr) ? blueprint->Economy.BuildCostEnergy : 0.0f;
  if (IsBeingBuilt()) {
    massValue *= mVarDat.mFractionComplete;
    energyValue *= mVarDat.mFractionComplete;
  }

  // The sea feels a hull going down (render only: the water simulation reads it, nothing feeds back).
  // (an aircraft going down splashes where it lands: CUnitMotion, OnImpact on the water)
  if (blueprint != nullptr && !IsBeingBuilt() && mVarDat.mLayerMask != LAYER_Air) {
    const moho::math::Vector3f& deathPosition = GetCurrentPosition();
    SimWaterUnitDeath(
      deathPosition.x, deathPosition.y, deathPosition.z, blueprint->Economy.BuildCostMass, GetArmyIndex()
    );
  }

  if (ArmyRef != nullptr) {
    if (CArmyStats* const armyStats = ArmyRef->GetArmyStats(); armyStats != nullptr) {
      if (blueprint != nullptr) {
        IncrementArmyBlueprintFloatStat(armyStats, "Units_Killed", blueprint, 1.0f);
      }
      IncrementArmyIntStatByName(armyStats, "Units_Killed");
      (void)AddArmyStatFloatByName(armyStats, &massValue, "Units_MassValue_Lost");
      (void)AddArmyStatFloatByName(armyStats, &energyValue, "Units_EnergyValue_Lost");
    }

    ESquadClass squadClass = ESquadClass::Unassigned;
    if (CPlatoon* const platoon = ArmyRef->GetPlatoonFor(this, &squadClass); platoon != nullptr) {
      ++platoon->mLosses;
    }
  }

  CArmyImpl* const instigatorArmy = (instigator != nullptr) ? instigator->ArmyRef : nullptr;
  if (
    instigatorArmy == nullptr || ArmyRef == nullptr ||
    !ArmyRef->IsEnemy(static_cast<std::uint32_t>(instigatorArmy->mConstDat.mArmyIndex))
  ) {
    return;
  }

  if (
    Unit* const instigatorUnit = instigator->IsUnit(); instigatorUnit != nullptr && instigatorUnit->ArmyRef != nullptr
  ) {
    ESquadClass instigatorSquadClass = ESquadClass::Unassigned;
    if (
      CPlatoon* const instigatorPlatoon = instigatorUnit->ArmyRef->GetPlatoonFor(instigatorUnit, &instigatorSquadClass);
      instigatorPlatoon != nullptr
    ) {
      ++instigatorPlatoon->mKills;
    }
  }

  CArmyStats* const enemyArmyStats = instigatorArmy->GetArmyStats();
  if (enemyArmyStats == nullptr) {
    return;
  }

  IncrementArmyIntStatByName(enemyArmyStats, "Enemies_Killed");
  if (blueprint != nullptr) {
    IncrementArmyBlueprintFloatStat(enemyArmyStats, "Enemies_Killed", blueprint, 1.0f);
  }
  (void)AddArmyStatFloatByName(enemyArmyStats, &massValue, "Enemies_MassValue_Destroyed");
  (void)AddArmyStatFloatByName(enemyArmyStats, &energyValue, "Enemies_EnergyValue_Destroyed");

  static const std::string kCommanderCategory = "COMMAND";
  if (Entity::IsInCategory(kCommanderCategory.c_str())) {
    const std::int32_t delta = 1;
    (void)enemyArmyStats->UpdateUnitStat("Enemies_Commanders_Destroyed", &delta);
  }
}

/**
 * Dispatches unit destruction-side adjacency/transport cleanup and then
 * forwards to the base entity destroy-dispatch path.
 */
void Unit::OnDestroy()
{
  if (AiAttacker != nullptr) {
    AiAttacker->WeaponsOnDestroy();
  }

  if (FootprintDown) {
    FreeOgridRect();
  }

  if (!IsDead()) {
    if (!IsMobile() && !IsBeingBuilt()) {
      EntitySetTemplate<Unit> adjacentUnits{};
      CollectAllOverlapping(&adjacentUnits, this);
      for (Entity* const entry : adjacentUnits.mVec) {
        Unit* const adjacent = static_cast<Unit*>(entry);
        RunScriptUnit("OnNotAdjacentTo", adjacent);
        adjacent->RunScriptUnit("OnNotAdjacentTo", this);
        adjacent->ReserveOgridRect(
          scfa::Rect2i{adjacent->mReservedOgridRect}
        ); // a copy: ReserveOgridRect frees (zeroes) the field before reading its argument
      }
    }

    RunScriptUnit("SetDead", this);
    mVarDat.mIsDead = 1u;
    UNIT_NoteGone(*this);

    if (Unit* const transportOwner = GetTransportedBy(); transportOwner != nullptr && !transportOwner->IsDead()) {
      (void)transportOwner->AiTransport->TransportDetachUnit(this);
      TransportedByRef.UnlinkFromOwnerChain();
    }

    if (AiTransport != nullptr) {
      EntitySetTemplate<Unit> detachedUnits = AiTransport->TransportDetachAllUnits(false);
      (void)detachedUnits;
    }
  }

  Entity::OnDestroy();
}

/**
 * Releases AI sidecars and command queue ownership during kill-cleanup, then
 * clears all corresponding unit pointers.
 */
void Unit::KillCleanup()
{
  mNeedsKillCleanup = false;

  if (AiAttacker) {
    AiAttacker->WeaponsOnDestroy();
  }

  auto* commandDispatch = AiCommandDispatch;
  AiCommandDispatch = nullptr;
  delete commandDispatch;

  if (CommandQueue) {
    CommandQueue->ClearCommandQueue();
  }

  auto* attacker = AiAttacker;
  AiAttacker = nullptr;
  delete attacker;

  auto* transport = AiTransport;
  AiTransport = nullptr;
  delete transport;

  auto* navigator = AiNavigator;
  AiNavigator = nullptr;
  delete navigator;

  auto* steering = AiSteering;
  AiSteering = nullptr;
  delete steering;

  auto* builder = AiBuilder;
  AiBuilder = nullptr;
  delete builder;

  auto* siloBuild = AiSiloBuild;
  AiSiloBuild = nullptr;
  delete siloBuild;

  CUnitCommandQueue* queue = CommandQueue;
  CommandQueue = nullptr;
  delete queue;
}

/**
 * Appends this unit's sync extra-data records into `out`: one `{bone, target entity id}` pair per weapon for an
 * attacker, or a single `{-1, beacon id}` pair for a transport holding a teleport beacon.
 */
void Unit::GetExtraData(
  SExtraUnitData* out
) const
{
  if (!out) {
    return;
  }

  if (AiAttacker) {
    const int count = AiAttacker->GetWeaponCount();
    for (int i = 0; i < count; ++i) {
      const UnitWeapon* const weapon = AiAttacker->GetWeapon(i);

      SExtraUnitDataPair pair{};
      pair.key = weapon->mBone;
      const Entity* const targetEntity = weapon->mTarget.targetEntity.GetObjectPtr();
      pair.value = (targetEntity != nullptr) ? static_cast<std::int32_t>(targetEntity->id_)
                                             : static_cast<std::int32_t>(ToRaw(EEntityIdSentinel::Invalid));
      out->pairs.PushBack(pair);
    }
  } else if (AiTransport) {
    const Unit* teleportBeacon = AiTransport->TransportGetTeleportBeaconForSync();
    if (teleportBeacon) {
      SExtraUnitDataPair pair{};
      pair.key = -1;
      pair.value = teleportBeacon->id_;
      out->pairs.PushBack(pair);
    }
  }

  out->unitEntityId = id_;
}

/**
 * Applies pause/unpause when unit caps allow it, emits script callbacks on
 * state transitions, and marks sync game-data dirty.
 */
void Unit::SetPaused(
  const bool paused
)
{
  const UnitAttributes& attributes = std::as_const(*this).GetAttributes();
  const bool canToggle =
    (attributes.commandCapsMask & kCommandCapPause) != 0u || (attributes.toggleCapsMask & kToggleCapGeneric) != 0u;
  if (!canToggle) {
    return;
  }

  if (paused) {
    if (!mUnitVarDat.mIsPaused) {
      CallbackStr("OnPaused");
    }
  } else if (mUnitVarDat.mIsPaused) {
    CallbackStr("OnUnpaused");
  }

  mUnitVarDat.mIsPaused = paused;
  MarkNeedsSyncGameData();
}

/**
 * Sets repeat-queue mode, marks the dirty-sync lane, and emits
 * OnStartRepeatQueue/OnStopRepeatQueue callbacks.
 */
void Unit::SetRepeatQueue(
  const bool enabled
)
{
  if (enabled) {
    if (!mUnitVarDat.mRepeatQueue) {
      CallbackStr("OnStartRepeatQueue");
    }
  } else if (mUnitVarDat.mRepeatQueue) {
    CallbackStr("OnStopRepeatQueue");
  }

  mUnitVarDat.mRepeatQueue = enabled;
  MarkNeedsSyncGameData();
}
