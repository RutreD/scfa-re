// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of Unit.cpp, included there: lifetime stats and guard formations.

void DecrementUnitArmyLifetimeStats(
  Unit& unit
)
{
  CArmyImpl* const army = unit.ArmyRef;
  if (army == nullptr) {
    return;
  }

  const RUnitBlueprint* const blueprint = unit.GetBlueprint();
  if (blueprint == nullptr) {
    return;
  }

  CArmyStats* const armyStats = army->GetArmyStats();
  if (armyStats == nullptr) {
    return;
  }

  if (unit.IsBeingBuilt()) {
    IncrementArmyBlueprintFloatStat(armyStats, "Units_BeingBuilt", blueprint, -1.0f);
    return;
  }

  if (blueprint->General.CapCost > 0.0f) {
    IncrementArmyBlueprintFloatStat(armyStats, "Units_Active", blueprint, -1.0f);
    const std::int32_t delta = -1;
    (void)armyStats->UpdateUnitStat("Units_Active", &delta);
  }
}

void DetachAndDestroyUnitTransport(
  Unit& unit
)
{
  if (unit.AiTransport == nullptr) {
    return;
  }

  EntitySetTemplate<Unit> detachedUnits = unit.AiTransport->TransportDetachAllUnits(true);
  (void)detachedUnits;
  DeleteAndNull(unit.AiTransport);
}

void ClearUnitOwnedSidecars(
  Unit& unit
)
{
  DeleteAndNull(unit.AiCommandDispatch);

  if (unit.CommandQueue != nullptr) {
    unit.CommandQueue->ClearCommandQueue();
  }

  DeleteAndNull(unit.AiAttacker);
  DetachAndDestroyUnitTransport(unit);
  DeleteAndNull(unit.AiNavigator);
  DeleteAndNull(unit.AiSteering);
  DeleteAndNull(unit.UnitMotion);
  DeleteAndNull(unit.AiBuilder);
  DeleteAndNull(unit.AiSiloBuild);
  DeleteAndNull(unit.CommandQueue);
  DeleteAndNull(unit.AniActor);
}
/**
 * Clamps `desired` to what remains in `request.mGranted` (component-wise min), writes the clamped amount into `dest`,
 * then reduces `request.mGranted` by that withdrawn amount (floored at zero).
 */
SEconValue& WithdrawFromGrantedEconValue(
  SEconValue& dest,
  CEconRequest& request,
  const SEconValue& desired
)
{
  dest = economy_math::Withdraw(request.mGranted, desired);
  return dest;
}
}

void Unit::SetExtraStorage(
  CEconStorage* const newStorage
)
{
  DestroyUnitExtraStorage(mExtraStorage);
  mExtraStorage = newStorage;
  UNIT_NoteOwnInput(*this);
}

/**
 * Per-tick economy step. Consumes this unit's request lane (throttling its own production by the consumption
 * fulfillment ratio when it is not a natural producer), then - while alive, not under construction.
 */
void Unit::HandleResourceManagement()
{
  ResourceConsumed = 0.0f;
  float productionRate = 1.0f;

  if (!GetBlueprint()->Economy.NaturalProducer && mConsumptionData != nullptr) {
    productionRate = mConsumptionData->LimitingRate();
  }

  if (!IsDead() && ConsumptionActive && mConsumptionData != nullptr) {
    ResourceConsumed = mConsumptionData->LimitingRate();

    SEconValue desiredConsumption = mConsumptionData->mRequested;
    desiredConsumption.energy *= ResourceConsumed;
    desiredConsumption.mass *= ResourceConsumed;

    SEconValue withdrawn{};
    WithdrawFromGrantedEconValue(withdrawn, *mConsumptionData, desiredConsumption);

    mUnitVarDat.mResourcesSpent.ENERGY += withdrawn.energy;
    mUnitVarDat.mResourcesSpent.MASS += withdrawn.mass;
    NoteBeatAccumulated(); // Added in our engine implementation, sim_UnitFlagLists
  }

  if (mVarDat.mIsBeingBuilt || IsDead() || !ProductionActive) {
    DestroyUnitExtraStorage(mExtraStorage);
    return;
  }

  const RUnitBlueprint* const blueprint = GetBlueprint();

  if (blueprint->Economy.StorageEnergy == 0.0f && blueprint->Economy.StorageMass == 0.0f) {
    DestroyUnitExtraStorage(mExtraStorage);
  } else {
    const SEconValue storageAmount{blueprint->Economy.StorageEnergy, blueprint->Economy.StorageMass};

    if (mExtraStorage != nullptr) {
      mExtraStorage->ChangeAmt(storageAmount);
    } else {
      SetExtraStorage(new CEconStorage(storageAmount, ArmyRef->GetEconomy()));
    }
  }

  const SEconValue producedThisTick = economy_math::ProducedThisTick(
    SEconValue{mUnitVarDat.mAttributes.productionPerSecondEnergy, mUnitVarDat.mAttributes.productionPerSecondMass},
    productionRate
  );

  // Added in our engine implementation (player handicap): the player's income bonus. Reclaimed and given resources
  // don't get it, or two players could multiply them by handing them back and forth. The Paragon doesn't either: its
  // script sets its output from the army's measured income, and with +100 % it would swing between two values forever.
  // The unit itself still reports its normal production, which FAF's scripts compare with the blueprint's.
  SEconValue banked = producedThisTick;
  if (ArmyRef->ProductionScale != 1.0f && !(IsInCategory("EXPERIMENTAL") && IsInCategory("ECONOMIC"))) {
    banked.energy *= ArmyRef->ProductionScale;
    banked.mass *= ArmyRef->ProductionScale;
  }

  CEconomy* const economyInfo = ArmyRef->GetEconomy();
  economyInfo->mResources.energy += banked.energy;
  economyInfo->mResources.mass += banked.mass;
  economyInfo->mPendingResources.energy += banked.energy;
  economyInfo->mPendingResources.mass += banked.mass;
  mUnitVarDat.mProduced.ENERGY += producedThisTick.energy;
  mUnitVarDat.mProduced.MASS += producedThisTick.mass;
  NoteBeatAccumulated(); // Added in our engine implementation, sim_UnitFlagLists
}

/**
 * When this unit has no guard formation yet but has guarded units and a blueprint-defined guard-formation script.
 */
void Unit::UpdateGuardFormation()
{
#if SCFA_ARCH_64BIT
  // sim_HotHints: nothing was added to the guarded-by set since it was last seen empty.
  if (GuardFormation != nullptr || (sim_HotHints && mGuardedByHint == 0u)) {
    return;
  }
  if (GuardedByList.Empty()) {
    mGuardedByHint = 0u;
    return;
  }
#else
  if (GuardFormation != nullptr || GuardedByList.Empty()) {
    return;
  }
#endif
  MakeGuardFormation();
}

void Unit::MakeGuardFormation()
{
  CAiFormationDBImpl* const formationDB = SimulationRef->mFormationDB;
  const char* const guardFormationScript = GetBlueprint()->AI.GuardFormationName.c_str();
  if (guardFormationScript == nullptr || *guardFormationScript == '\0') {
    return;
  }

  const moho::math::Vector3f& position = GetPosition();
  SCoordsVec2 formationCenter{};
  formationCenter.x = position.x;
  formationCenter.z = position.z;

  const moho::math::Quaternionf formationOrientation =
    IsMobile() ? GetTransform().orient_ : Zeroed<moho::math::Quaternionf>();

  CAiFormationInstance* const newFormation = formationDB->NewFormation(
    &GuardedByList,
    guardFormationScript,
    &formationCenter,
    formationOrientation.x,
    formationOrientation.y,
    formationOrientation.z,
    formationOrientation.w,
    15
  );

  IFormationInstance* const previousFormation = GuardFormation;
  GuardFormation = newFormation;
  UNIT_NoteSeenInput(*this); // its guards' ticks read it
  delete previousFormation;

  newFormation->SetScale(1.0f);
}

/**
 * Deserialization-construct constructor (private; invoked only by Unit::MemberConstruct). Constructs the
 * IUnit/Entity/InstanceCounter<Unit> bases on `sim`, default-constructs the const/variable stat-data subobjects.
 */
Unit::Unit(
  Sim* sim
)
  : IUnit()
  , Entity(sim, ENTITYTYPE_Unit)
{
  UnitMotion = nullptr;
  CommandQueue = nullptr;
  CreatorRef = {};
  TransportedByRef = {};
  AssignedTransportRef = {};
  FocusEntityRef = {};
  TargetBlipEntityRef = {};
  GuardedUnitRef = {};
  GuardedPos.x = 0.0f;
  GuardedPos.y = 0.0f;
  GuardedPos.z = 0.0f;

  // `GuardedByList` constructs as a member: its list node self-linked, its
  // vector on the four inline slots that end at `GuardFormation`.

  GuardFormation = nullptr;
  mNeedsKillCleanup = false;
  mCreationTick = 0;
  mExtraStorage = nullptr;
  PriorityBoost = 1;
  mConsumptionData = nullptr;
  ConsumptionActive = false;
  ProductionActive = false;
  ResourceConsumed = 0.0f;
  AniActor = nullptr;
  AiAttacker = nullptr;
  AiCommandDispatch = nullptr;
  AiNavigator = nullptr;
  AiSteering = nullptr;
  AiBuilder = nullptr;
  AiSiloBuild = nullptr;
  AiTransport = nullptr;
  FootprintDown = false;
  TransportLoadFactor = -1.0f;

  // ArmorMultipliers (fa::map<fa::string,float>) self-constructs its sentinel
  // head via its own default constructor (member init) -- see
  // legacy/containers/RbTree.h's buy_head().

  // mEconomyEventListHead self-links via its TDatListItem ctor (member init).

  CurrentTerrainType = 0;
  mDebugAIStates = false;

  mInfoCache.mFormationLayer = nullptr;
  mInfoCache.mFormationLeadRef = {};
  mInfoCache.mFormationPriorityOrder = 0;
  mInfoCache.mHasFormationSpeedData = false;
  mInfoCache.mFormationTopSpeed = 0.0f;
  mInfoCache.mFormationDistanceMetric = 0.0f;
  mInfoCache.mFormationHeadingHint.x = 0.0f;
  mInfoCache.mFormationHeadingHint.y = 0.0f;
  mInfoCache.mFormationHeadingHint.z = 0.0f;

  mReservedOgridRect.x0 = 0;
  mReservedOgridRect.z0 = 0;
  mReservedOgridRect.x1 = 0;
  mReservedOgridRect.z1 = 0;

  // mBlipsInRange (FastVectorN<WeakPtr<Entity>,20>) and mReconBlips
  // (FastVectorN<ReconBlip*,2>) bind to their inline buffers as members.
  mBlipLastUpdateTick = 0;

  mIsNotPod = false;
  mIsEngineer = false;
  mIsNaval = false;
  mIsAir = false;
  mUsesGridBasedMotion = false;
  mIsMelee = false;
  CaptorCount = 0;
  NeedSyncGameData = true;
}
namespace
{
  /**
   * Half the yaw spread a randomly-facing spawn gets, in radians (~30 degrees).
   */
  constexpr float kRandomSpawnYawLimit = 0.52359879f;

  /**
   * `SSTIUnitVariableData::mCreator` when the unit was not built by anything.
   */
  constexpr moho::EntId kNoCreatorEntityId = static_cast<moho::EntId>(0xF0000000);

  /**
   * `UnitStateMask` bit set while a unit is still under construction.
   */
  constexpr std::uint64_t kUnitStateBeingBuilt = 1ULL << 39;

  /**
   * Floor the two minima and ceil the two maxima of a skirt rectangle onto the
   * occupancy grid.
   */
  [[nodiscard]] scfa::Rect2i SkirtRectToOgridRect(
    const scfa::Rect2f& skirt
  ) noexcept
  {
    return scfa::Rect2i{
      fa::FloorToIntX87(skirt.x0),
      fa::FloorToIntX87(skirt.z0),
      fa::CeilToIntX87(skirt.x1),
      fa::CeilToIntX87(skirt.z1),
    };
  }
}

/**
 * The gameplay constructor - what `Sim::CreateUnit` calls, and the only way a unit comes into existence outside a
 * savegame load.
 */
Unit::Unit(
  const SUnitConstructionParams& params
)
  : IUnit()
  , Entity(
      const_cast<REntityBlueprint*>(static_cast<const REntityBlueprint*>(params.mBlueprint)),
      params.mArmy->GetSim(),
      static_cast<EntId>(params.mArmy->GetSim()->mEntityDB->DoReserveId(
        static_cast<std::uint32_t>(params.mArmy->mConstDat.mArmyIndex) << 20
      )),
      ENTITYTYPE_Unit
    )
{
  // Added in our engine implementation (sim_UnitParts): the intel manager, motion and command queue go to the
  // block behind this unit. Only those three allocations open it: the scripts this constructor runs make objects
  // other entities own.
#if SCFA_ARCH_64BIT
  mPartNext = sim_UnitParts ? reinterpret_cast<char*>(this) + PartOffset() : nullptr;
  char* const partEnd = PartEnd();
#define SCFA_UNIT_PART(statement)                                                                                      \
  {                                                                                                                    \
    const CPartSlab::CScope partScope(mPartNext, partEnd);                                                             \
    statement;                                                                                                         \
  }
#else
#define SCFA_UNIT_PART(statement) statement;
#endif
  Sim* const sim = SimulationRef;
  const RUnitBlueprint& blueprint = *params.mBlueprint;

  // --- runtime lanes: the same zeroing the deserialization ctor above does --
  UnitMotion = nullptr;
  CommandQueue = nullptr;
  CreatorRef = {};
  CreatorRef.Set(params.mLinkSourceUnit);
  TransportedByRef = {};
  AssignedTransportRef = {};
  FocusEntityRef = {};
  TargetBlipEntityRef = {};
  GuardedUnitRef = {};
  GuardedPos.x = 0.0f;
  GuardedPos.y = 0.0f;
  GuardedPos.z = 0.0f;

  GuardFormation = nullptr;
  mNeedsKillCleanup = false;
  mCreationTick = sim->mCurTick;
  mExtraStorage = nullptr;
  PriorityBoost = 1;
  mConsumptionData = nullptr;
  ConsumptionActive = false;
  ProductionActive = false;
  ResourceConsumed = 0.0f;
  AniActor = nullptr;
  AiAttacker = nullptr;
  AiCommandDispatch = nullptr;
  AiNavigator = nullptr;
  AiSteering = nullptr;
  AiBuilder = nullptr;
  AiSiloBuild = nullptr;
  AiTransport = nullptr;
  FootprintDown = false;
  TransportLoadFactor = -1.0f;

  // ArmorMultipliers (fa::map<fa::string,float>) self-constructs its
  // sentinel head via its own default constructor (member init); see the
  // sibling constructor above for the full citation.

  CurrentTerrainType = 0;
  mDebugAIStates = false;

  mInfoCache.mFormationLayer = nullptr;
  mInfoCache.mFormationLeadRef = {};
  mInfoCache.mFormationPriorityOrder = 0;
  mInfoCache.mHasFormationSpeedData = false;
  mInfoCache.mFormationTopSpeed = 0.0f;
  mInfoCache.mFormationDistanceMetric = 0.0f;
  mInfoCache.mFormationHeadingHint.x = 0.0f;
  mInfoCache.mFormationHeadingHint.y = 0.0f;
  mInfoCache.mFormationHeadingHint.z = 0.0f;

  mReservedOgridRect.x0 = 0;
  mReservedOgridRect.z0 = 0;
  mReservedOgridRect.x1 = 0;
  mReservedOgridRect.z1 = 0;

  mBlipLastUpdateTick = 0;

  mIsNotPod = false;
  mIsEngineer = false;
  mIsNaval = false;
  mIsAir = false;
  mUsesGridBasedMotion = false;
  mIsMelee = false;
  NeedSyncGameData = true;
  CaptorCount = 0;

  // It pins the unit in `Sim::mCoordEntities` for life. `Entity::Sync` unlinks
  // the node it was reached through *unless* this flag is set, and `Sim::Sync`
  // publishes exactly the entities on that run -- so a unit that is never
  // unlinked is republished on every sync, whether or not anything relinked it.
  // That is what makes a value which changes with no other side effect reach
  // the client at all: `Unit::WorkProgress` is written by
  // `CBuildTaskHelper::UpdateWorkProgress` and by the `SetWorkProgress` Lua
  // binding as a bare `fstp`, with no dirty mark and no relink anywhere.
  // Without this line a stationary builder published once and then froze: a
  // factory's build bar never moved, and neither did the intel-recharge bar Lua
  // drives the same way. Props, projectiles and blips keep the base default and
  // stay change-driven.
  mQueueRelinkBlocked = 1u;

  // --- blueprint-derived health and attributes ---------------------------
  mVarDat.mMaxHealth = blueprint.Defense.MaxHealth;
  mVarDat.mHealth = params.mComplete != 0 ? blueprint.Defense.Health : 1.0f;
  mVarDat.mFractionComplete = static_cast<float>(params.mComplete);
  mVarDat.mIsBeingBuilt = 0;
#if SCFA_ARCH_64BIT
  NoteEntityColdChanged(); // sim_SyncEntityDelta
#endif
  mVarDat.mIntelAttributes.Initialize(&blueprint);

  VarDat().mCreator = params.mLinkSourceUnit != nullptr ? params.mLinkSourceUnit->id_ : kNoCreatorEntityId;
  // Constructed in place over the unit's own attribute lane.
  new (&mUnitVarDat.mAttributes) UnitAttributes(&blueprint, static_cast<const RRuleGameRulesImpl*>(sim->mRules));
  VarDat().mCreationTick = sim->mCurTick;

  SetAutoMode(blueprint.AI.InitialAutoMode != 0);
  RunScript("OnPreCreate");

  // --- intel manager -----------------------------------------------------
  // The slot was nulled by the Entity base a moment ago.
  SCFA_UNIT_PART(mIntelManager = new CIntel(&blueprint.Intel, sim, ArmyRef->GetReconDB()))

  // --- spawn transform ---------------------------------------------------
  VTransform spawnTransform = params.mTransform;
  if (params.mUseLayerOverride == 0) {
    // No caller-supplied orientation. Mobile units whose blueprint asks for it
    // get a facing within +/-30 degrees of default so a batch of them does not
    // spawn perfectly aligned; everything else faces the default direction.
    if (blueprint.Display.SpawnRandomRotation != 0 && blueprint.IsMobile()) {
      const float yaw = sim->mRngState->FRand(-kRandomSpawnYawLimit, kRandomSpawnYawLimit);
      const moho::math::Vector3f yawAxis{0.0f, 1.0f, 0.0f};
      moho::math::Quaternionf spawnRotation{};
      (void)EulerRollToQuat(&yawAxis, &spawnRotation, yaw);
      spawnTransform.orient_ = spawnRotation;
    } else {
      spawnTransform.orient_.w = 1.0f;
      spawnTransform.orient_.x = 0.0f;
      spawnTransform.orient_.y = 0.0f;
      spawnTransform.orient_.z = 0.0f;
    }
  }

  // --- placeholder mesh --------------------------------------------------
  RMeshBlueprint* placeholderMesh = nullptr;
  const fa::string placeholderName = scfa::STR_ToLower(blueprint.Display.PlaceholderMeshName.c_str());
  if (!placeholderName.empty()) {
    const fa::string meshPath = scfa::STR_Printf("/units/%s/%s_mesh", placeholderName.c_str(), placeholderName.c_str());
    fa::string meshFileName{};
    (void)scfa::STR_CopyFilename(&meshFileName, &meshPath);

    RResId placeholderId{};
    placeholderId.name.assign_owned(meshFileName.view());
    placeholderMesh = sim->mRules->GetMeshBlueprint(placeholderId);
  }

  // A null pointee means nothing has claimed the mesh lane yet.
  if (mVarDat.mScmResource.get() == nullptr) {
    SCFA_UNIT_PART(
      SetMesh(blueprint.Display.MeshBlueprint, placeholderMesh, true)
    ) // the actor goes into the part block
  }

  // --- layer, terrain type and spawn elevation ---------------------------
  SetCurrentLayer(GetStartingLayer(spawnTransform.pos_, static_cast<ELayer>(params.mLayer)));
  UpdateTerrainType(spawnTransform.pos_);
  if (params.mFixElevation == 0) {
    spawnTransform.pos_.y =
      IUnit::CalcSpawnElevation(sim->mMapData, mVarDat.mLayerMask, spawnTransform, VarDat().mAttributes);
  }

  // Word-for-word copy. Getting the quaternion one lane off rotates it and flips
  // every spawned unit upside-down on the user side (its skinned mesh draws as
  // an unlit black blob), which is what happened while the quaternion was spelled
  // as a `moho::Vector4f` naming (x,y,z,w) over its (w,x,y,z) words.
  mPendingTransform = spawnTransform;
  // Twice, so the unit does not interpolate in from wherever that lane happened
  // to point.
  AdvanceCoords();
  AdvanceCoords();

  AniActor->GetPriorPoseShared()->SetWorldTransform(GetCurrentTransform());
  AniActor->GetPoseShared()->SetWorldTransform(GetCurrentTransform());
  VarDat().mPriorSharedPose = AniActor->GetPriorPoseShared();
  VarDat().mSharedPose = AniActor->GetPoseShared();
  DropUnreadPoses();

  // --- motion, navigator, steering ---------------------------------------
  // RULEUMT_None and RULEUMT_Special both leave the unit immobile; every value
  // between them gets a navigator, and only RULEUMT_Air gets the air one.
  const ERuleBPUnitMovementType motionType = blueprint.Physics.MotionType;
  if (motionType >= RULEUMT_Land && motionType <= RULEUMT_AmphibiousFloating) {
    SCFA_UNIT_PART(UnitMotion = new CUnitMotion(this))
    SCFA_UNIT_PART(
      AiNavigator = motionType == RULEUMT_Air ? AI_CreateAirNavigator(this) : AI_CreatePathingNavigator(this)
    )
    SCFA_UNIT_PART(AiSteering = AI_CreateSteering(this, UnitMotion, mVarDat.mLayerMask))
  } else {
    // Immobile units claim their footprint at spawn. Ferry beacons and in-place
    // upgrades are the exceptions: both sit on ground another unit already owns.
    if (!IsInCategory("FERRYBEACON") && !IsInCategory("UPGRADE")) {
      ExecuteOccupyGround();
      FootprintDown = true;
    }
  }

  // --- weapons -----------------------------------------------------------
  for (const RUnitBlueprintWeapon& weaponBlueprint : blueprint.Weapons.WeaponBlueprints) {
    if (weaponBlueprint.DummyWeapon != 0) {
      continue;
    }

    if (AiAttacker == nullptr) {
      SCFA_UNIT_PART(AiAttacker = AI_CreateAttacker(this))
      mConstDat.mBuildStateTag = 1;
    }
    SCFA_UNIT_PART((void)AiAttacker->CreateWeapon(const_cast<RUnitBlueprintWeapon*>(&weaponBlueprint)))
  }

  // --- builder -----------------------------------------------------------
  if (!blueprint.Economy.BuildableCategories.empty() || IsInCategory("REBUILDER")) {
    SCFA_UNIT_PART(AiBuilder = AI_CreateBuilder(this))

    if (IsInCategory("FACTORY")) {
      AiBuilder->BuilderSetIsFactory(true);
      if (UnitMotion == nullptr) {
        const moho::math::Vector3f& position = GetPosition();
        const SCoordsVec2 origin{position.x, position.z};
        ReserveOgridRect(SkirtRectToOgridRect(GetBlueprint()->GetSkirtRect(origin)));
      }
    }
  }

  // --- silo builder and transport ----------------------------------------
  if (IsInCategory("SILO")) {
    SCFA_UNIT_PART(AiSiloBuild = static_cast<CAiSiloBuildImpl*>(AI_CreateSiloBuilder(this)))
  }

  if ((VarDat().mAttributes.commandCapsMask & RULEUCC_Transport) != 0 || IsInCategory("PODSTAGINGPLATFORM")) {
    SCFA_UNIT_PART(AiTransport = AI_CreateTransport(this))
  }

  // --- command plumbing --------------------------------------------------
  SCFA_UNIT_PART(CommandQueue = new CUnitCommandQueue(this))
  SCFA_UNIT_PART(AiCommandDispatch = static_cast<IAiCommandDispatchImpl*>(AI_CreateCommandDispatch(this)))
#undef SCFA_UNIT_PART

  // --- publish into the army pool ----------------------------------------
  {
    EntitySetTemplate<Unit> spawnedSet{};
    (void)spawnedSet.Add(this);
    ArmyRef->AssignUnitsToPlatoon(&spawnedSet, "ArmyPool");
  }

  if (AiBuilder != nullptr && AiBuilder->BuilderIsFactory()) {
    AiBuilder->BuilderSetUpInitialRally();
  }

  InitializeArmor();
  RunScript("OnCreate");

  // --- being-built vs finished -------------------------------------------
  CArmyStats* const armyStats = ArmyRef->GetArmyStats();
  const char* const layerName = LayerToString(mVarDat.mLayerMask);
  const auto makeCreatorObject = [this](Unit* const creator) -> LuaPlus::LuaObject {
    if (creator != nullptr) {
      return creator->GetLuaObject();
    }
    LuaPlus::LuaObject nilObject;
    if (LuaPlus::LuaState* const scriptState = mLuaObj.GetActiveState(); scriptState != nullptr) {
      nilObject = LuaPlus::LuaObject(scriptState);
    }
    return nilObject;
  };

  if (params.mComplete == 0) {
    moho::SIM_SharedWrite(mUnitVarDat.mUnitStates, mUnitVarDat.mUnitStates | kUnitStateBeingBuilt);
    mVarDat.mIsBeingBuilt = 1;
    if (armyStats != nullptr) {
      IncrementArmyBlueprintFloatStat(armyStats, "Units_BeingBuilt", &blueprint, 1.0f);
    }
    // Creator read from `params.mLinkSourceUnit`, fired through
    // `RunScript_ObjStr`.
    RunScriptObjectString("OnStartBeingBuilt", makeCreatorObject(params.mLinkSourceUnit), layerName);
  } else {
    if (UnitMotion == nullptr) {
      EntitySetTemplate<Unit> overlapping{};
      (void)CollectAllOverlapping(&overlapping, this);
      for (Entity* const entry : overlapping.mVec) {
        Unit* const neighbour = static_cast<Unit*>(entry);
        if (neighbour == nullptr) {
          continue;
        }
        // `RunScript_OnAdjacentTo` as this->(neighbour, this), then
        // neighbour->(this, this) -- both arguments of the second call are this
        // unit.
        RunScriptOnAdjacentTo(neighbour, this);
        neighbour->RunScriptOnAdjacentTo(this, this);
      }
    }

    // Creator read from the `CreatorRef` weak link, fired through
    // `RunScript_ObjStr`.
    RunScriptObjectString("OnStopBeingBuilt", makeCreatorObject(CreatorRef.GetObjectPtr()), layerName);

    if (blueprint.General.CapCost > 0.0f && armyStats != nullptr) {
      IncrementArmyBlueprintFloatStat(armyStats, "Units_Active", &blueprint, 1.0f);
      const std::int32_t delta = 1;
      (void)armyStats->UpdateUnitStat("Units_Active", &delta);
      IncrementArmyBlueprintFloatStat(armyStats, "Units_History", &blueprint, 1.0f);
      (void)armyStats->UpdateUnitStat("Units_History", &delta);
    }
  }

  if (ArmyRef != nullptr) {
    ArmyRef->AddUnitToCategorySet(this);
  }

  // --- cached category flags ---------------------------------------------
  mIsNotPod = IsInCategory("POD") || IsInCategory("STATIONASSISTPOD");
  mIsEngineer = IsInCategory("ENGINEER");
  mIsNaval = IsInCategory("NAVAL");
  mIsAir = IsInCategory("AIR");
  mIsMelee = IsInCategory("MELEE");
  mUsesGridBasedMotion = IsInCategory("GRIDBASEDMOTION");
}

/**
 * Reflection construct-callback. Reads the owning `Sim*` from the archive, allocates and constructs a fresh `Unit` on
 * it, then publishes it to the `SerConstructResult` as unowned.
 */
void Unit::MemberConstruct(
  scfa::ReadArchive& archive,
  const int,
  const scfa::RRef&,
  scfa::SerConstructResult& result
)
{
  Sim* sim = nullptr;
  const scfa::RRef owner{};
  archive.ReadPointer(&sim, &owner);
  result.SetUnowned(scfa::MakeRRef(new Unit(sim)), 0u);
}

/**
 * Releases unit-owned AI, command, guard, economy, occupancy, recon, and
 * weak-link runtime lanes before base/member teardown.
 */
Unit::~Unit()
{
#if SCFA_ARCH_64BIT
  CPartSlab::ForgetCursor(
    &mPartNext
  ); // Added in our engine implementation: a scope left open on this unit's block ends with it
  // sim_UnitFlagLists: the accumulator list keeps no pointer to a deleted unit (ids in the kill list are looked up).
  if (mInBeatAccumulated && SimulationRef != nullptr) {
    std::vector<Unit*>& listed = SimulationRef->mBeatAccumulated;
    listed.erase(std::remove(listed.begin(), listed.end(), this), listed.end());
  }
#endif
  if (ArmyRef != nullptr) {
    (void)ArmyRef->ConsumeUnitFromCategorySet(this);
  }

  ClearUnitOwnedSidecars(*this);
  // ArmorMultipliers (fa::map<fa::string,float>) tears itself down via its own
  // destructor (member teardown, reverse declaration order) -- see
  // legacy/containers/RbTree.h's ~rb_tree()/destroy_subtree.
  ClearGuardFormation(this);
  DestroyUnitEconomyEvents(*this);
  ReleaseOccupyGround();
  DecrementUnitArmyLifetimeStats(*this);
  ClearGuardedByOwners(*this);

  if (ArmyRef != nullptr) {
    ArmyRef->RemoveFromPlatoon(this);
  }

  mReconBlips.ResetStorageToInline();
  ClearUnitWeakReferences(*this);
  DestroyUnitEconomyRequest(mConsumptionData);
  DestroyUnitExtraStorage(mExtraStorage);
  // After the members and `~Entity`, the `IUnit` base's `WeakObject` drops its
  // weak references.
}
