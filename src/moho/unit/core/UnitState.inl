// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of Unit.cpp, included there: busy, navigator and guard state.

/**
 * Reports whether the unit currently has active navigation movement or
 * builder-side busy state.
 */
bool Unit::IsBusy() const
{
  const IAiNavigator* const navigator = AiNavigator;
  if (!navigator || !IsMobile() || navigator->GetStatus() == AINAVSTATUS_Idle) {
    const IAiBuilder* const builder = AiBuilder;
    if (builder == nullptr || !builder->BuilderIsBusy()) {
      return false;
    }
  }

  return true;
}

/**
 * Estimates whether assisting `task->mUnit` should switch to pickup by
 * comparing this unit's goal ETA against assisted-unit interception ETA.
 */
bool Unit::NeedsPickup(
  const CUnitAssistMoveTask* const task
) const
{
  if (IsUnitState(UNITSTATE_ProblemGettingToGoal)) {
    return true;
  }

  const Unit* const assistedUnit = task ? task->mUnit : nullptr;
  if (assistedUnit == nullptr) {
    return false;
  }

  const RUnitBlueprint* const assistedBlueprint = assistedUnit->GetBlueprint();
  const float assistedMaxSpeed =
    (assistedBlueprint->Air.CanFly != 0u) ? assistedBlueprint->Air.MaxAirspeed : assistedBlueprint->Physics.MaxSpeed;
  if (assistedMaxSpeed < 0.001f) {
    return false;
  }

  const RUnitBlueprint* const selfBlueprint = GetBlueprint();
  const float selfMaxSpeed =
    (selfBlueprint->Air.CanFly != 0u) ? selfBlueprint->Air.MaxAirspeed : selfBlueprint->Physics.MaxSpeed;
  if (selfMaxSpeed < 0.001f) {
    return false;
  }

  const IAiNavigator* const navigator = AiNavigator;
  if (navigator == nullptr) {
    return false;
  }

  const moho::math::Vector3f& selfPosition = GetPosition();
  const moho::math::Vector3f goalPosition = navigator->GetGoalPos();
  const float goalDx = goalPosition.x - selfPosition.x;
  const float goalDz = goalPosition.z - selfPosition.z;
  const float goalDistance = std::sqrt((goalDz * goalDz) + (goalDx * goalDx));
  // `1.0f / selfSpeed` is formed once and multiplied in -- here and again in
  // the near-pickup branch below.
  const float selfInvSpeed = 1.0f / selfMaxSpeed;
  const float goalTime = selfInvSpeed * goalDistance;

  const moho::math::Vector3f& assistedPosition = assistedUnit->GetPosition();
  const float taskDx = assistedPosition.x - selfPosition.x;
  const float taskDz = assistedPosition.z - selfPosition.z;
  const float taskDistance = std::sqrt((taskDx * taskDx) + (taskDz * taskDz));

  // X87 `fadd`/`fdiv`/`fadd 5.0` under the sim thread's `_PC_24` control word,
  // i.e. single-precision rounding per step.
  float pickupEta = ((taskDistance + goalDistance) / assistedMaxSpeed) + 5.0f;
  if (assistedUnit->mVarDat.mLayerMask == LAYER_Air || taskDistance > selfBlueprint->AI.GuardScanRadius) {
    pickupEta += 4.0f;
  } else {
    pickupEta = (selfInvSpeed * taskDistance) + pickupEta;
  }

  return goalTime > pickupEta;
}

/**
 * Returns true when the command queue has no valid head command.
 */
bool Unit::IsIdleState() const
{
  const CUnitCommandQueue* const commandQueue = CommandQueue;
  if (commandQueue == nullptr || commandQueue->mCommandVec.empty()) {
    return true;
  }

  const CUnitCommand* const headCommand = commandQueue->mCommandVec.front().GetObjectPtr();
  return headCommand == nullptr;
}

/**
 * For an air unit needing refuel/repair (and not its own formation lead), scans the owning army's AIRSTAGINGPLATFORM
 * units for the first idle, in-bounds transport within staging-platform scan radius that can receive this unit.
 */
Unit* Unit::FindPlatform()
{
  // Guard: alive flying unit, fueled (or no motor), with the refuel-order cap.
  if (IsDead()) {
    return nullptr;
  }
  if (!GetBlueprint()->Air.CanFly) {
    return nullptr;
  }
  if (UnitMotion != nullptr && mUnitVarDat.mFuelRatio < 0.0f) {
    return nullptr;
  }
  if ((std::as_const(*this).GetAttributes().commandCapsMask & 0x400000u) == 0u) {
    return nullptr;
  }

  // Skip if this unit is its own formation lead.
  if (
    IUnit* const formationLead = mInfoCache.mFormationLeadRef.GetObjectPtr();
    formationLead != nullptr && formationLead->IsUnit() == this
  ) {
    return nullptr;
  }

  // Need refuel: threshold ratio exceeds current fuel ratio.
  const float fuelRatio = mUnitVarDat.mFuelRatio;
  bool needsService = false;
  if (CSimConVarBase* const needRefuelDef = &moho::gSimConVar_NeedRefuelThresholdRatio; needRefuelDef != nullptr) {
    if (CSimConVarInstanceBase* const needRefuel = SimulationRef->GetSimVar(needRefuelDef); needRefuel != nullptr) {
      needsService = *static_cast<const float*>(needRefuel->GetValueStorage()) > fuelRatio;
    }
  }
  // Need repair: threshold ratio exceeds the health fraction.
  if (!needsService) {
    const float health = mVarDat.mHealth;
    const float maxHealth = mVarDat.mMaxHealth;
    if (CSimConVarBase* const needRepairDef = &moho::gSimConVar_NeedRepairThresholdRatio; needRepairDef != nullptr) {
      if (CSimConVarInstanceBase* const needRepair = SimulationRef->GetSimVar(needRepairDef); needRepair != nullptr) {
        needsService = *static_cast<const float*>(needRepair->GetValueStorage()) > (health / maxHealth);
      }
    }
  }
  if (!needsService) {
    return nullptr;
  }

  RRuleGameRules* const rules = SimulationRef->mRules;
  const EntityCategorySet* const stagingPlatformCategory = rules->GetEntityCategory("AIRSTAGINGPLATFORM");
  const EntityCategorySet* const carrierCategory = rules->GetEntityCategory("CARRIER");

  EntitySetTemplate<Entity> stagingPlatforms;
  ArmyRef->GetUnits(&stagingPlatforms, const_cast<EntityCategorySet*>(stagingPlatformCategory));

  for (Entity* const platformEntity : stagingPlatforms) {
    if (platformEntity == nullptr) {
      continue;
    }
    Unit* const platform = static_cast<Unit*>(platformEntity);
    if (platform->IsDead() || platform->IsBeingBuilt() || platform->DestroyQueued()) {
      continue;
    }
    IAiTransport* const transport = platform->AiTransport;
    if (transport == nullptr) {
      continue;
    }

    const moho::math::Vector3f& platformPos = platform->GetPosition();
    const moho::math::Vector3f& selfPos = GetPosition();
    const float dz = selfPos.z - platformPos.z;
    const float dx = selfPos.x - platformPos.x;
    const float distance = std::sqrt(dz * dz + dx * dx);
    if (distance > platform->GetBlueprint()->AI.StagingPlatformScanRadius) {
      continue;
    }
    if (!platform->IsInBounds(ArmyRef->UseWholeMap(), 1.0f)) {
      continue;
    }
    if (!platform->IsIdleState()) {
      continue;
    }
    const ELayer platformLayer = platform->mVarDat.mLayerMask;
    if (platformLayer == LAYER_Seabed || platformLayer == LAYER_Sub) {
      continue;
    }

    if (EntityCategory::HasBlueprint(platform->GetBlueprint(), carrierCategory)) {
      if (transport->TransportHasAvailableStorage()) {
        return platform;
      }
    } else if (transport->TransportHasSpaceFor(GetBlueprint())) {
      return platform;
    }
  }

  return nullptr;
}

/**
 * Recomputes whether pathing should use speed-through-goal mode for this unit from command queue state, formation
 * leader weak-link ownership, and escort movement heuristics.
 */
void Unit::UpdateSpeedThroughStatus()
{
  if (IsBeingBuilt() || IsDead() || DestroyQueued()) {
    return;
  }

  CUnitCommandQueue* const commandQueue = CommandQueue;
  IAiNavigator* const navigator = AiNavigator;
  if (commandQueue == nullptr || navigator == nullptr) {
    return;
  }

  CUnitCommand* const currentCommand = commandQueue->GetCurrentCommand();
  CUnitCommand* const nextCommand = commandQueue->GetNextCommand();

  if (IsUnitState(UNITSTATE_Refueling)) {
    navigator->SetSpeedThroughGoal(false);
    return;
  }

  bool enableSpeedThrough = false;
  if (IsUnitState(UNITSTATE_ForceSpeedThrough) || IsUnitState(UNITSTATE_CannotFindPlaceToLand)) {
    enableSpeedThrough = true;
  } else {
    bool isAirEscort = false;
    const RUnitBlueprint* const blueprint = GetBlueprint();
    if (blueprint->Air.CanFly && IsUnitState(UNITSTATE_Guarding) && !IsUnitState(UNITSTATE_Ferrying)) {
      if (!IsInCategory("EXPERIMENTAL")) {
        isAirEscort = true;
      }
    }

    if (isAirEscort) {
      enableSpeedThrough = true;
    } else if (
      currentCommand != nullptr && nextCommand != nullptr && nextCommand->GetCoordinatingOrdersSnapshot().empty()
    ) {
      if (
        IsSpeedThroughBusyCommandType(currentCommand->mVarDat.mCmdType) &&
        IsSpeedThroughBusyCommandType(nextCommand->mVarDat.mCmdType) && !IsUnitState(UNITSTATE_AssistMoving)
      ) {
        const Unit* const formationLead = mInfoCache.mFormationLeadRef.GetObjectPtr();
        if (formationLead == nullptr || formationLead == this) {
          enableSpeedThrough = true;
        }
      }
    }
  }

  navigator->SetSpeedThroughGoal(enableSpeedThrough);
}

/**
 * Recomputes spawn elevation/layer for the incoming transform, warps through
 * motion component when present, then refreshes entity layer and terrain type.
 */
void Unit::Warp(
  const VTransform& transform
)
{
  VTransform warpedTransform = transform;
  const ELayer startingLayer = GetStartingLayer(warpedTransform.pos_, LAYER_None);

  const Sim* const sim = SimulationRef;
  const STIMap* const mapData = sim ? sim->mMapData : nullptr;
  warpedTransform.pos_.y = IUnit::CalcSpawnElevation(mapData, startingLayer, warpedTransform, mUnitVarDat.mAttributes);

  if (UnitMotion != nullptr) {
    UnitMotion->Warp(warpedTransform);
    if (AiNavigator != nullptr) {
      AiNavigator->AbortMove();
    }
  } else {
    Entity::Warp(warpedTransform);
  }

  SetCurrentLayer(startingLayer);
  // `call Unit::UpdateTerrainType` on the elevation-adjusted warp position.
  UpdateTerrainType(warpedTransform.pos_);
}

bool Unit::IsNavigatorIdle() const
{
  return !AiNavigator || AiNavigator->GetStatus() == 0;
}

bool Unit::IsUnitState(
  const EUnitState state
) const
{
  const std::uint32_t bit = static_cast<std::uint32_t>(state);
  if (bit >= 64u) {
    return false;
  }
#if SCFA_ARCH_64BIT // sim_PathWorkLater
  if (PATH_WorkWaits() && (kPathUnitStates >> bit & 1u) != 0u) {
    PATH_FinishArmyWork(); // a path queue whose turn has passed still has to write it
  }
#endif
  // A path search running ahead on a sim worker reads this while the sim thread may write it (SimSharedField.h).
  return (SIM_SharedRead(mUnitVarDat.mUnitStates) & (1ull << bit)) != 0ull;
}

Unit* Unit::GetGuardedUnit() const
{
  return GuardedUnitRef.GetObjectPtr();
}

/**
 * Refreshes `mBlipsInRange` via `UpdateBlipsInRange()` when it is at least `maxAgeTicks` ticks stale (current sim tick
 * minus the last update tick, as an unsigned compare), then returns a reference to the cached list.
 */
scfa::core::FastVectorN<WeakPtr<Entity>, 20>& Unit::GetBlipsInRange(
  const unsigned int maxAgeTicks
)
{
  const unsigned int ticksSinceUpdate = SimulationRef->mCurTick - static_cast<unsigned int>(mBlipLastUpdateTick);
  if (ticksSinceUpdate >= maxAgeTicks) {
    UpdateBlipsInRange();
  }
  return mBlipsInRange;
}

/**
 * Rebuilds `mBlipsInRange` (see the field-by-field walk in the header). Computes
 * the effective scan radius (guard-scan blueprint radius when the head command is
 * a guard/patrol command, extended by the attacker's max weapon range), gathers
 * enemy units in that radius via `COGrid::EntitiesAroundPoint`, keeps those the
 * army can see as recon blips and (when set) within the army no-rush radius,
 * records a weak reference to each, and additionally records the jamming-shadow
 * blips of any candidate whose intel manager has active jamming. Finally stamps
 * `mBlipLastUpdateTick` with the current sim tick.
 */
#if SCFA_ARCH_64BIT
namespace
{
  /**
   * Check mode (sim_TargetSkipAllyCellsCheck): the non-ally units of a full gather against those of the skipping one.
   */
  void CheckTargetSkip(
    const Unit& unit,
    const scfa::core::FastVectorN<CollisionResult, 10>& skipped,
    const float radius,
    COGrid& grid,
    const std::uint64_t allyBits
  )
  {
    scfa::core::FastVectorN<CollisionResult, 10> full{};
    EntitiesAroundPoint(full, radius, grid, ENTITYTYPE_Unit, unit.GetPosition());
    const BVIntSet& allies = unit.ArmyRef->mVarDat.mAllies;
    const auto nonAllies = [&allies](const scfa::core::FastVectorN<CollisionResult, 10>& hits) {
      std::vector<const Entity*> out;
      for (const CollisionResult& hit : hits) {
        const Entity* const entity = hit.sourceEntity;
        const CArmyImpl* const army = entity != nullptr ? entity->ArmyRef : nullptr;
        const std::uint32_t index =
          army != nullptr ? static_cast<std::uint32_t>(army->mConstDat.mArmyIndex) : 0xFFFFFFFFu;
        if (!allies.Contains(index)) {
          out.push_back(entity);
        }
      }
      return out;
    };
    if (nonAllies(full) != nonAllies(skipped)) {
      scfa::Logf(
        "TARGETSKIP mismatch: tick %u unit 0x%08x allies 0x%llx",
        unit.SimulationRef->mCurTick,
        static_cast<std::uint32_t>(unit.id_),
        static_cast<unsigned long long>(allyBits)
      );
    }
  }
} // namespace
#endif

void Unit::UpdateBlipsInRange()
{
  const RUnitBlueprint* const blueprint = GetBlueprint();
  CAiAttackerImpl* const attacker = AiAttacker;

  // Guard-scan radius: zero unless the head command passes FAF's patched gate,
  // which tests the head command's `mCmdType` against 0x30.
  float scanRadius = 0.0f;
  CUnitCommand* const headCommand = CommandQueue->GetCurrentCommand();
  if (headCommand != nullptr && (static_cast<std::uint32_t>(headCommand->mVarDat.mCmdType) & 0x30u) != 0u) {
    scanRadius = blueprint->AI.GuardScanRadius;
  }

  // Extend the scan radius by the attacker's max weapon range.
  if (attacker != nullptr) {
    const float maxWeaponRange = attacker->GetMaxWeaponRange();
    if (maxWeaponRange > scanRadius) {
      scanRadius = maxWeaponRange;
    }
  }

  // No-rush centre = army start position + configured no-rush offset; used to
  // reject blips outside the no-rush radius while the no-rush timer is active.
  CArmyImpl* const army = ArmyRef;
  const float noRushOffsetX = army->mVarDat.mNoRushOffset.x;
  const float noRushOffsetY = army->mVarDat.mNoRushOffset.y;
  moho::math::Vector2f armyStartPosition{};
  army->GetArmyStartPos(armyStartPosition);
  const float noRushCenterX = armyStartPosition.x + noRushOffsetX;
  const float noRushCenterZ = armyStartPosition.y + noRushOffsetY;
  const float noRushRadius = army->mVarDat.mNoRushRadius;

  // Gather every unit within the scan radius of this unit's position.
  scfa::core::FastVectorN<CollisionResult, 10> unitsInRange{};
  COGrid* const grid = SimulationRef->mOGrid;
  // Changed in our engine implementation (sim_ParallelTargetGather): a worker may have
  // gathered them already.
  const scfa::core::FastVectorN<CollisionResult, 10>* const prepared =
    GATHER_TakeTargets(*this, scanRadius, GetPosition());
  if (prepared == nullptr) {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_TargetSkipAllyCells): the loop below drops every unit of an allied
    // army, so the gather skips the grid cells that hold nothing else.
    const std::uint64_t skipArmies = sim_TargetSkipAllyCells ? COGRID_AllyArmyBits(army->mVarDat.mAllies) : 0u;
#else
    const std::uint64_t skipArmies = 0u;
#endif
    EntitiesAroundPoint(unitsInRange, scanRadius, *grid, ENTITYTYPE_Unit, GetPosition(), skipArmies);
#if SCFA_ARCH_64BIT
    if (skipArmies != 0u && sim_TargetSkipAllyCellsCheck) {
      CheckTargetSkip(*this, unitsInRange, scanRadius, *grid, skipArmies);
    }
#endif
  }
#if SCFA_ARCH_64BIT
  else if (sim_TargetSkipAllyCellsCheck && sim_TargetSkipAllyCells) {
    // Check mode: a worker's prepared gather skipped the same cells (GATHER_TakeTargets compared the masks).
    CheckTargetSkip(*this, *prepared, scanRadius, *grid, COGRID_AllyArmyBits(army->mVarDat.mAllies));
  }
#endif
  GATHER_NoteTargets(*this, scanRadius, SimulationRef->mCurTick, static_cast<std::uint32_t>(mBlipLastUpdateTick));

  // Reset the blip list: unlink every currently-held weak reference from its
  // owner chain, release escaped heap storage, and rebind to inline storage.
  // Added in our engine implementation (sim_DeferBlipUnlinks): a heap block's
  // unlinks wait for the next tick and run in bulk; see `DeferredBlipUnlinks`.
  if (sim_DeferBlipUnlinks) {
    BlipListUnlinks().Adopt(mBlipsInRange, SimulationRef->mCurTick);
  } else {
    BlipListUnlinks().Flush();
    mBlipsInRange.ResetStorageToInline();
  }

  for (const CollisionResult& hit : prepared != nullptr ? *prepared : unitsInRange) {
    Entity* const candidate = hit.sourceEntity;
    if (candidate == nullptr || candidate->mVarDat.mIsDead != 0u) {
      continue;
    }

    Unit* const candidateUnit = candidate->IsUnit();
    if (candidateUnit == nullptr || candidate->DestroyQueuedFlag != 0u) {
      continue;
    }

    CArmyImpl* const candidateArmy = candidate->ArmyRef;
    const std::uint32_t candidateArmyIndex =
      (candidateArmy != nullptr) ? static_cast<std::uint32_t>(candidateArmy->mConstDat.mArmyIndex) : 0xFFFFFFFFu;
    // IArmy::IsAlly is shadowed on CArmyImpl by the same-named cached byte
    // field; its body is the allies bit-set membership test,
    // replicated here via the shared `Set::Contains` helper.
    if (army->mVarDat.mAllies.Contains(candidateArmyIndex)) {
      continue;
    }

    CAiReconDBImpl* const reconDb = army->GetReconDB();
    ReconBlip* const blip = (reconDb != nullptr) ? reconDb->ReconGetBlip(candidateUnit) : nullptr;
    if (blip == nullptr) {
      continue;
    }

    if (army->mVarDat.mNoRushTimer > 0) {
      const float deltaX = noRushCenterX - candidate->mVarDat.mCurTransform.pos_.x;
      const float deltaZ = noRushCenterZ - candidate->mVarDat.mCurTransform.pos_.z;
      const float distance = std::sqrt((deltaX * deltaX) + (deltaZ * deltaZ));
      if (distance > noRushRadius) {
        continue;
      }
    }

    // Record a weak reference to the visible enemy.
    mBlipsInRange.push_back(WeakPtr<Entity>(candidate));

    // When the candidate is actively jamming, also record its shadow blips.
    if (candidateUnit->mIntelManager->HasActiveJamming()) {
      EntitySetTemplate<Entity> jammingBlips = army->GetReconDB()->ReconGetJamingBlips(candidateUnit);
      for (Entity* const jammingEntity : jammingBlips) {
        mBlipsInRange.push_back(WeakPtr<Entity>(jammingEntity));
      }
    }
  }

  mBlipLastUpdateTick = static_cast<std::int32_t>(SimulationRef->mCurTick);
}

/**
 * Rebinds guarded-unit weak-link ownership, updates guarded-by slot lanes on old/new guarded units, clears stale
 * guard-formation lanes, and marks this unit sync-dirty.
 */
void Unit::SetGuardedUnit(
  Unit* guarded
)
{
  // Added in our engine implementation: no unit closes a circle of assisting units with a factory in it, as the game's
  // scripts follow a factory's chain to its end.
  if (guarded != nullptr && SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes) && AssistChainReaches(guarded, this)) {
    bool hasFactory = IsInCategory("FACTORY");
    for (Unit* next = guarded; next != this && !hasFactory; next = next->GetGuardedUnit()) {
      hasFactory = next->IsInCategory("FACTORY");
    }
    if (hasFactory) {
      guarded = nullptr;
    }
  }

  Unit* const oldGuardedUnit = GuardedUnitRef.GetObjectPtr();
  if (oldGuardedUnit != nullptr) {
    (void)oldGuardedUnit->GuardedByList.Remove(this);
    ClearGuardFormation(oldGuardedUnit);
  }

  GuardedUnitRef.Set(guarded);
  UNIT_NoteOwnInput(*this);

  Unit* const newGuardedUnit = GuardedUnitRef.GetObjectPtr();
  if (newGuardedUnit != nullptr) {
    (void)newGuardedUnit->GuardedByList.Add(this);
#if SCFA_ARCH_64BIT
    newGuardedUnit->mGuardedByHint = 1u; // sim_HotHints
    UNIT_NoteOwnInput(*newGuardedUnit);
#endif
    ClearGuardFormation(newGuardedUnit);
  }

  NeedSyncGameData = true;
}

Entity* Unit::GetFocusEntity() const
{
  return FocusEntityRef.GetObjectPtr();
}

Unit* Unit::GetStagingPlatform() const
{
  Unit* const transport = TransportedByRef.GetObjectPtr();
  if (transport == nullptr) {
    return nullptr;
  }

  if (transport->IsDead()) {
    return nullptr;
  }

  IAiTransport* const aiTransport = transport->AiTransport;
  if (aiTransport == nullptr || !aiTransport->TransportIsAirStagingPlatform()) {
    return nullptr;
  }

  return transport;
}

Unit* Unit::GetTransportedBy() const
{
  return TransportedByRef.GetObjectPtr();
}

/**
 * Returns the unit currently bound to this unit's assigned-transport weak lane.
 */
Unit* Unit::GetFerryUnit() const
{
  return AssignedTransportRef.GetObjectPtr();
}

/**
 * Returns ferry-beacon unit ownership from the current command-queue head
 * command when the weak unit lane resolves to a live unit.
 */
Unit* Unit::GetTransportFerryBeacon() const
{
  const CUnitCommandQueue* const commandQueue = CommandQueue;
  if (commandQueue == nullptr || commandQueue->mCommandVec.empty()) {
    return nullptr;
  }

  const CUnitCommand* const command = commandQueue->mCommandVec.front().GetObjectPtr();
  if (command == nullptr) {
    return nullptr;
  }

  return command->mUnit.GetObjectPtr();
}

/**
 * Resolves `CreatorRef` intrusive weak-link slot to a `Unit*`.
 */
Unit* Unit::GetCreator() const
{
  return CreatorRef.GetObjectPtr();
}

/**
 * Returns true when this unit skirt rectangle overlaps `other` using the
 * original 1.0f edge-contact tolerance checks.
 */
bool Unit::OverlapsWith(
  Unit* const other
) const
{
  if (other == nullptr || IsDead() || other->IsDead()) {
    return false;
  }

  const scfa::Rect2f thisSkirt = GetSkirtRect();
  const scfa::Rect2f otherSkirt = other->GetSkirtRect();

  const float xEdgeDelta0 = platform::Abs(thisSkirt.x0 - otherSkirt.x1);
  const float xEdgeDelta1 = platform::Abs(thisSkirt.x1 - otherSkirt.x0);
  const bool xEdge0WithinTolerance = xEdgeDelta0 >= 0.0f && xEdgeDelta0 < 1.0f;
  const bool xEdge1WithinTolerance = xEdgeDelta1 >= 0.0f && xEdgeDelta1 < 1.0f;

  if (xEdge0WithinTolerance || xEdge1WithinTolerance) {
    return (thisSkirt.z0 >= otherSkirt.z0 && otherSkirt.z1 >= thisSkirt.z1) ||
      (otherSkirt.z0 >= thisSkirt.z0 && thisSkirt.z1 >= otherSkirt.z1);
  }

  const float yEdgeDelta0 = platform::Abs(thisSkirt.z0 - otherSkirt.z1);
  const float yEdgeDelta1 = platform::Abs(thisSkirt.z1 - otherSkirt.z0);
  const bool yEdge0WithinTolerance = yEdgeDelta0 >= 0.0f && yEdgeDelta0 < 1.0f;
  const bool yEdge1WithinTolerance = yEdgeDelta1 >= 0.0f && yEdgeDelta1 < 1.0f;

  if (!(yEdge0WithinTolerance || yEdge1WithinTolerance)) {
    return false;
  }

  return (thisSkirt.x0 >= otherSkirt.x0 && otherSkirt.x1 >= thisSkirt.x1) ||
    (otherSkirt.x0 >= thisSkirt.x0 && thisSkirt.x1 >= otherSkirt.x1);
}
