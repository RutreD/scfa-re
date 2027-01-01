// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of Unit.cpp, included there: unit queries, targeting and build checks.

/**
 * Returns this unit pointer through the const RTTI/downcast lane.
 */
Unit const* Unit::IsUnit() const
{
  return this;
}

/**
 * Returns this unit pointer through the mutable RTTI/downcast lane.
 */
Unit* Unit::IsUnit()
{
  return this;
}

UserUnit const* Unit::IsUserUnit() const
{
  return nullptr;
}

UserUnit* Unit::IsUserUnit()
{
  return nullptr;
}

EntId Unit::GetEntityId() const
{
  return id_;
}

RUnitBlueprint const* Unit::GetBlueprint() const
{
  const REntityBlueprint* const blueprint = BluePrint;
  return blueprint ? blueprint->IsUnitBlueprint() : nullptr;
}

/**
 * Projects this unit position to XZ and resolves world-space skirt bounds
 * through the owning unit blueprint.
 */
scfa::Rect2f Unit::GetSkirtRect() const
{
  const moho::math::Vector3f& unitPosition = GetPosition();
  const SCoordsVec2 unitPos2d{unitPosition.x, unitPosition.z};
  const RUnitBlueprint* const blueprint = GetBlueprint();
  return blueprint->GetSkirtRect(unitPos2d);
}

/**
 * Forwards one recoil impulse into `UnitMotion` when present.
 */
void Unit::AddRecoilImpulse(
  const moho::math::Vector3f& impulse
)
{
  CUnitMotion* const unitMotion = UnitMotion;
  if (unitMotion != nullptr) {
    unitMotion->AddRecoilImpulse(impulse);
  }
}

/**
 * Forwards one world impulse to `UnitMotion` when present.
 */
void Unit::AddImpulse(
  const moho::math::Vector3f& impulse
)
{
  CUnitMotion* const unitMotion = UnitMotion;
  if (unitMotion != nullptr) {
    unitMotion->AddImpulse(impulse, false);
  }
}

/**
 * Routes local impulse handling by motion type: airborne units use body-local
 * impulse integration, non-air units feed unit-motion impulse blending.
 */
void Unit::AddLocalImpulse(
  const moho::math::Vector3f& localImpulse,
  const moho::math::Vector3f& localPoint
)
{
  CUnitMotion* const unitMotion = UnitMotion;
  if (unitMotion == nullptr) {
    return;
  }

  const Unit* const motionOwner = unitMotion->mUnit;
  const RUnitBlueprint* const blueprint = motionOwner->GetBlueprint();
  if (blueprint->Physics.MotionType == RULEUMT_Air) {
    SPhysBody* const body = static_cast<Entity*>(unitMotion->mUnit)->GetPhysBody(false);
    body->AddLocalImpulse(localImpulse, localPoint);
    return;
  }

  unitMotion->AddImpulse(localImpulse, false);
}

/**
 * Picks a random index in `Blueprint->AI.TargetBones`; writes `-1` when
 * the list is empty. Returns true on all paths.
 */
bool Unit::PickTargetPoint(
  std::int32_t& outTargetPoint
) const
{
  const RUnitBlueprint* const blueprint = GetBlueprint();
  const std::uint32_t targetBoneCount =
    (blueprint != nullptr) ? static_cast<std::uint32_t>(blueprint->AI.TargetBones.size()) : 0u;

  if (targetBoneCount == 0u || !SimulationRef || !SimulationRef->mRngState) {
    outTargetPoint = -1;
    return true;
  }

  const std::uint32_t randomValue = SimulationRef->mRngState->twister.NextUInt32();
  outTargetPoint = PickUniformIndexFromU32(randomValue, targetBoneCount);
  return true;
}

/**
 * Picks one target-bone index above current water elevation, or falls back
 * to unit centerline elevation when no target-bone lanes are present.
 */
bool Unit::PickTargetPointAboveWater(
  std::int32_t& outTargetPoint
) const
{
  outTargetPoint = -1;

  const STIMap* const mapData = SimulationRef->mMapData;
  // Added in our engine implementation (water bodies): the level where the unit
  // is.
  const float waterElevation = mapData->GetWaterElevationAt(GetPosition().x, GetPosition().z);

  const RUnitBlueprint* const blueprint = GetBlueprint();
  const fa::vector<fa::string>& targetBones = blueprint->AI.TargetBones;
  const std::int32_t targetBoneCount = static_cast<std::int32_t>(targetBones.size());
  if (targetBoneCount > 0) {
    fa::vector<std::int32_t> candidateIndices{};
    for (std::int32_t targetIndex = 0; targetIndex < targetBoneCount; ++targetIndex) {
      if (GetTargetPoint(targetIndex).y > waterElevation) {
        candidateIndices.push_back(targetIndex);
      }
    }

    if (!candidateIndices.empty()) {
      const std::uint32_t randomValue = SimulationRef->mRngState->twister.NextUInt32();
      const std::int32_t pick =
        PickUniformIndexFromU32(randomValue, static_cast<std::uint32_t>(candidateIndices.size()));
      outTargetPoint = candidateIndices[static_cast<std::size_t>(pick)];
      return true;
    }

    return false;
  }

  return GetPosition().y > waterElevation;
}

/**
 * Picks one target-bone index below current water elevation, or falls back
 * to unit centerline elevation when no target-bone lanes are present.
 */
bool Unit::PickTargetPointBelowWater(
  std::int32_t& outTargetPoint
) const
{
  outTargetPoint = -1;

  const STIMap* const mapData = SimulationRef->mMapData;
  // Added in our engine implementation (water bodies): the level where the unit
  // is.
  const float waterElevation = mapData->GetWaterElevationAt(GetPosition().x, GetPosition().z);

  const RUnitBlueprint* const blueprint = GetBlueprint();
  const fa::vector<fa::string>& targetBones = blueprint->AI.TargetBones;
  const std::int32_t targetBoneCount = static_cast<std::int32_t>(targetBones.size());
  if (targetBoneCount > 0) {
    fa::vector<std::int32_t> candidateIndices{};
    for (std::int32_t targetIndex = 0; targetIndex < targetBoneCount; ++targetIndex) {
      if (GetTargetPoint(targetIndex).y < waterElevation) {
        candidateIndices.push_back(targetIndex);
      }
    }

    if (!candidateIndices.empty()) {
      const std::uint32_t randomValue = SimulationRef->mRngState->twister.NextUInt32();
      const std::int32_t pick =
        PickUniformIndexFromU32(randomValue, static_cast<std::uint32_t>(candidateIndices.size()));
      outTargetPoint = candidateIndices[static_cast<std::size_t>(pick)];
      return true;
    }

    return false;
  }

  // `comiss water, pos.y` / `ja` -- strictly below the surface.
  return GetPosition().y < waterElevation;
}

/**
 * Resolves one target-bone index to world position, clamping index lanes to blueprint target-bone bounds and falling
 * back to root bone (`-1`) when the request is negative.
 */
moho::math::Vector3f Unit::GetTargetPoint(
  std::int32_t targetPoint
) const
{
  // FAF FA-Binary-Patches #145/#157 (Account for collision offset when picking
  // target point of unit with no target bones): a unit without target bones is
  // aimed at its collision-box centre -- the base `Entity::GetBoneWorldTransform`
  // root anchor, which adds the blueprint's CollisionOffsetX/Y/Z -- instead of
  // `Unit::GetBoneWorldTransform`'s SizeY/2 above the pending position. Only this
  // negative-index entry changes.
  if (targetPoint < 0 && SCFA_IsSimFixActive(EScfaSimFix::TargetPointCollisionCentre)) {
    return Entity::GetBoneWorldTransform(-1).pos_;
  }

  const RUnitBlueprint* const blueprint = GetBlueprint();
  if (targetPoint >= 0 && blueprint != nullptr) {
    const fa::vector<fa::string>& targetBones = blueprint->AI.TargetBones;
    const std::int32_t maxIndex = static_cast<std::int32_t>(targetBones.size()) - 1;
    if (targetPoint >= maxIndex) {
      targetPoint = maxIndex;
    }

    if (targetPoint >= 0) {
      const int boneIndex = ResolveBoneIndex(targetBones[static_cast<std::size_t>(targetPoint)].c_str());
      return GetBoneWorldTransform(boneIndex).pos_;
    }
  }

  return GetBoneWorldTransform(-1).pos_;
}

/**
 * Forwards to `Entity::SetMesh` with `allowExplicitPlaceholder=true`, then (when `rebuildAniActor` is set) recreates
 * the unit's `CAniPose` and `CAniActor` runtime chain so the visible animation tracks the new mesh's skeleton.
 */
void Unit::SetMesh(
  const RResId& meshResId,
  RMeshBlueprint* const meshBlueprint,
  const bool rebuildAniActor
)
{
  Entity::SetMesh(meshResId, meshBlueprint, true);
  if (!rebuildAniActor) {
    return;
  }

  std::shared_ptr<const CAniSkel> skeleton;
  if (RScmResource* const scmResource = mVarDat.mScmResource.get(); scmResource != nullptr) {
    skeleton = scmResource->GetSkeleton();
  }

  SSTIUnitVariableData& varDat = VarDat();
#if SCFA_ARCH_64BIT
  // Added in our engine implementation (sim_PoseDeltaRest): the pose and its use count in one block (see
  // CAniActor::UpdateManipulators).
  if (sim_PoseDeltaRest) {
    varDat.mSharedPose = std::make_shared<CAniPose>(skeleton, GetUniformScale());
  } else
#endif
  {
    CAniPose* newPose = nullptr;
    if (void* const poseStorage = ::operator new(sizeof(CAniPose)); poseStorage != nullptr) {
      const float scale = GetUniformScale();
      newPose = ::new (poseStorage) CAniPose(skeleton, scale);
    }
    varDat.mSharedPose.reset(newPose);
  }
  varDat.mSharedPose->SetWorldTransform(GetCurrentTransform());
  varDat.mPriorSharedPose = varDat.mSharedPose;

  CAniActor* const newActor = new CAniActor(varDat.mSharedPose, varDat.mPriorSharedPose);

  CAniActor* const oldActor = AniActor;
  AniActor = newActor;
  DropUnreadPoses();
  if (oldActor != nullptr) {
    delete oldActor; // its own operator delete: the actor may sit in the unit's part block (sim_UnitParts)
  }
}

/**
 * Added in our engine implementation (`POSE_SetKeepClientHandles`): lets go of the poses only a client would read, as
 * the unit's sync does. Not on x86, where the moment a pose of 11 bones is freed counts.
 */
void Unit::DropUnreadPoses()
{
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
  if (!POSE_HoldClientHandles(*AniActor)) {
    VarDat().mSharedPose.reset();
    VarDat().mPriorSharedPose.reset();
  }
#endif
}

/**
 * Copies prior/current shared animation poses into variable-data lanes and
 * mirrors them into `AniActor::{mPose,mPriorPose}`.
 */
void Unit::SetPoses(
  const std::shared_ptr<CAniPose>& priorSharedPose,
  const std::shared_ptr<CAniPose>& sharedPose
)
{
  SSTIUnitVariableData& varDat = VarDat();
  varDat.mSharedPose = sharedPose;
  varDat.mPriorSharedPose = priorSharedPose;

  AniActor->AssignPoses(sharedPose, priorSharedPose);
  DropUnreadPoses();
}

/**
 * Tests whether `blueprint` is present in this unit's effective build
 * category set after army and per-unit build restrictions are applied.
 */
bool Unit::CanBuild(
  const RUnitBlueprint* const blueprint
) const
{
  return MayBuild(blueprint) && GetBlueprint()->Economy.CategoryCache.ContainsBit(blueprint->mBlueprintOrdinal);
}

bool Unit::MayBuild(
  const RUnitBlueprint* const blueprint
) const
{
  const EntityCategorySet& armyBuildCategories = ArmyRef->mVarDat.mCategoryFilterSet;
  const EntityCategorySet& unitBuildRestrictions = std::as_const(*this).GetAttributes().restrictionCategory;

  const std::uint32_t categoryBitIndex = blueprint->mBlueprintOrdinal;
  return armyBuildCategories.ContainsBit(categoryBitIndex) && !unitBuildRestrictions.ContainsBit(categoryBitIndex);
}

/**
 * Returns true when this unit's army economy can start a build tick from
 * stored resources or by satisfying required income gates.
 */
bool Unit::CanStartBuilding(
  const float energyCost,
  const float massCost
) const
{
  constexpr float kBuildResourceEpsilon = 0.001f;

  if (ArmyRef == nullptr) {
    return false;
  }

  const CEconomy* const economyInfo = ArmyRef->GetEconomy();
  if (economyInfo == nullptr) {
    return false;
  }

  const SEconTotals& totals = economyInfo->mTotals;
  if (!(kBuildResourceEpsilon >= totals.mStored.ENERGY) && !(kBuildResourceEpsilon >= totals.mStored.MASS)) {
    return true;
  }

  const bool hasEnergyBudget = !(energyCost > 0.0f) || !(kBuildResourceEpsilon > totals.mIncome.ENERGY);
  const bool hasMassBudget = !(massCost > 0.0f) || !(kBuildResourceEpsilon > totals.mIncome.MASS);
  return hasEnergyBudget && hasMassBudget;
}

LuaPlus::LuaObject Unit::GetLuaObject()
{
  return mLuaObj;
}

/**
 * Decrements the non-negative captor reference count `CaptorCount`, clamped at zero. Returns the new count.
 */
std::int32_t Unit::DecrementCapturers()
{
  if (CaptorCount > 0) {
    --CaptorCount;
  }
  return CaptorCount;
}

/**
 * Returns the larger side length of this unit's footprint (`sizeX`/`sizeZ`).
 */
int Unit::GetMaxFootprintSize() const
{
  const SFootprint& footprint = GetFootprint();
  const int sizeX = static_cast<int>(footprint.mSizeX);
  const int sizeZ = static_cast<int>(footprint.mSizeZ);
  return (sizeX >= sizeZ) ? sizeX : sizeZ;
}

/**
 * Rebinds the focus-entity weak reference, runs the `OnAssignedFocusEntity` Lua callback when the slot now
 * holds a live target (non-null, non-sentinel), then unconditionally marks the unit dirty for sync replication.
 */
void Unit::SetFocusEntity(
  Entity* const focusEntity
)
{
  FocusEntityRef.ResetFromObject(focusEntity);

  const WeakPtr<Entity>& focusLane = FocusEntityRef;
  if (focusLane.HasValue()) {
    RunScript(kUnitOnAssignedFocusEntityScript);
  }

  NeedSyncGameData = true;
}

/**
 * Rebinds target-blip weak-reference ownership and marks unit sync state
 * dirty for replication.
 */
void Unit::SetTargetBlipEntity(
  Entity* const blipEntity
)
{
  TargetBlipEntityRef.Set(blipEntity);
  NeedSyncGameData = true;
}

// `IsDead`, `DestroyQueued` and `IsBeingBuilt` are in the header.

bool Unit::IsMobile() const
{
  return UnitMotion != nullptr;
}

/**
 * Returns display uniform scale from the unit blueprint lane.
 */
float Unit::GetUniformScale() const
{
  return GetBlueprint()->Display.UniformScale;
}

/**
 * Returns motion velocity when a unit-motion lane is active on non-air layers; otherwise computes per-tick position
 * delta scaled by `mVelocityScale`.
 */
moho::math::Vector3f Unit::GetVelocity() const
{
  if (UnitMotion != nullptr && mVarDat.mLayerMask != LAYER_Air) {
    moho::math::Vector3f velocity{};
    (void)UnitMotion->GetVelocity(&velocity);
    return velocity;
  }

  moho::math::Vector3f velocity{};
  velocity.x = (mVarDat.mCurTransform.pos_.x - mVarDat.mLastTransform.pos_.x) * mVarDat.mCurImpactValue;
  velocity.y = (mVarDat.mCurTransform.pos_.y - mVarDat.mLastTransform.pos_.y) * mVarDat.mCurImpactValue;
  velocity.z = (mVarDat.mCurTransform.pos_.z - mVarDat.mLastTransform.pos_.z) * mVarDat.mCurImpactValue;
  return velocity;
}

/**
 * Forwards unit health adjustments to the shared `Entity` health mutation
 * path.
 */
void Unit::AdjustHealth(
  Entity* const instigator,
  const float delta
)
{
  Entity::AdjustHealth(instigator, delta);
}

/**
 * Samples terrain type under this unit's footprint-centered cell, updates `CurrentTerrainType`, and dispatches
 * terrain-change script data when it changes.
 */
void Unit::UpdateTerrainType(
  const moho::math::Vector3f& position
)
{
  STIMap* const mapData = SimulationRef->mMapData;
  const std::uint8_t previousTerrainType = CurrentTerrainType;
  const std::uint8_t nextTerrainType = ground::TerrainTypeUnder(
    *mapData->mHeightField, mapData->mTerrainType.data, mapData->mTerrainType.width, GetFootprint(), position
  );

  CurrentTerrainType = nextTerrainType;
  if (nextTerrainType == previousTerrainType) {
    return;
  }

  LuaPlus::LuaObject previousTerrain = mapData->GetTerrainType(previousTerrainType);
  LuaPlus::LuaObject currentTerrain = mapData->GetTerrainType(CurrentTerrainType);
  RunScriptOnTerrainTypeChange(currentTerrain, previousTerrain);
}
