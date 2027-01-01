// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of Sim.cpp, included there: unit creation and running Lua in the sim.

/**
 * Applies army unit-cap checks and creates a Unit when caps allow.
 */
Unit* Sim::CreateUnit(
  const SUnitConstructionParams& params,
  const bool doCallback
)
{
  if (!params.mArmy || !params.mBlueprint) {
    return nullptr;
  }

  if (!params.mArmy->IgnoreUnitCap()) {
    const float unitCap = params.mArmy->GetUnitCap();
    if (params.mArmy->GetArmyUnitCostTotal() + params.mBlueprint->General.CapCost > unitCap) {
      if (doCallback) {
        if (CAiBrain* const brain = params.mArmy->GetArmyBrain()) {
          brain->CallbackStr("OnUnitCapLimitReached");
        }
      }
      return nullptr;
    }
  }

  return new Unit(params);
}

Unit* Sim::CreateUnitForScript(
  const SUnitConstructionParams& params,
  const bool doCallback
)
{
  return CreateUnit(params, doCallback);
}

/**
 * The inlined construction in `cfunc_CreateInitialArmyUnitL`; see the declaration in Sim.h for the evidence that no
 * unit-cap gate stands in front of it.
 */
Unit* Sim::CreateInitialArmyUnit(
  const SUnitConstructionParams& params
)
{
  if (!params.mArmy || !params.mBlueprint) {
    return nullptr;
  }

  return new Unit(params);
}

/**
 * Recursively transfers `unit` (plus its transport-carried cargo and attached child units) to `newArmy`. Drains the
 * transport storage, detaches child units (splicing each child's `TransportedByRef` weak link out of its chain).
 */
Unit* Sim::TransferUnit(
  Unit* const unit,
  CArmyImpl* const newArmy
)
{
  if (!unit || unit->IsDead() || unit->DestroyQueued()) {
    return nullptr;
  }

  // Cargo transferred out of this unit's transport storage (parallel to
  // transferredCargo below), and the children transferred after detach.
  fa::vector<Unit*> transferredCargo;    // result of recursive transfer of stored units
  fa::vector<Unit*> transferredChildren; // result of recursive transfer of attached units
  fa::vector<Unit*> detachedChildren;    // mobile attached units, pre-detach
  fa::vector<int> childParentBones;      // each child's mParentBoneIndex, captured pre-detach
  fa::vector<int> childChildBones;       // each child's mChildBoneIndex, captured pre-detach

  // --- Phase A: drain transport storage and recursively transfer the cargo ---
  if (IAiTransport* const transport = unit->AiTransport) {
    fa::vector<Unit*> storedCargo; // a2a

    EntitySetTemplate<Unit> storedUnits = transport->TransportGetStoredUnits();
    for (Unit* const storedUnit : storedUnits) {
      VTransform storedTransform{};
      storedTransform.orient_.w = 1.0f; // scratch out-transform (identity), receives the removed pose
      storedTransform.orient_.x = 0.0f;
      storedTransform.orient_.y = 0.0f;
      storedTransform.orient_.z = 0.0f;
      storedTransform.pos_.x = 0.0f;
      storedTransform.pos_.y = 0.0f;
      storedTransform.pos_.z = 0.0f;
      unit->AiTransport->TransportRemoveFromStorage(storedUnit, storedTransform);
      storedCargo.push_back(storedUnit);
    }

    for (Unit* const storedUnit : storedCargo) {
      Unit* const transferred = TransferUnit(storedUnit, newArmy);
      transferredCargo.push_back(transferred);
    }

    const fa::vector<Entity*>& attached = unit->GetAttachedEntities();
    for (Entity* const attachedEntity : attached) {
      if (!attachedEntity) {
        continue;
      }
      Unit* const child = attachedEntity->IsUnit();
      if (
        !child || !attachedEntity->IsMobile() || attachedEntity->mVarDat.mIsDead || attachedEntity->DestroyQueuedFlag
      ) {
        continue;
      }
      detachedChildren.push_back(attachedEntity->IsUnit());
      childChildBones.push_back(attachedEntity->mAttachInfo.mChildBoneIndex);
      childParentBones.push_back(attachedEntity->mAttachInfo.mParentBoneIndex);
    }

    // --- Phase C: detach each captured child and unlink its transport weak-ref ---
    for (Unit* const child : detachedChildren) {
      child->DetachFrom(unit, true);
      child->TransportedByRef.UnlinkFromOwnerChain();
    }

    // --- Phase D: recursively transfer the detached children ---
    for (Unit* const child : detachedChildren) {
      Unit* const transferred = TransferUnit(child, newArmy);
      transferredChildren.push_back(transferred);
    }
  }

  // --- Phase F: construct the replacement unit under the new army ---
  const ELayer sourceLayer = unit->mVarDat.mLayerMask;
  const VTransform sourceTransform = unit->GetTransform();
  const RUnitBlueprint* const sourceBlueprint = unit->GetBlueprint();

  SUnitConstructionParams params(
    std::to_underlying(sourceLayer), sourceTransform, newArmy, sourceBlueprint, nullptr, true
  );
  // The transfer path forces fixed-elevation on unconditionally (the layer==0 gate
  // that the shared ctor applies is not present in the shipped transfer code).
  params.mFixElevation = 1;

  Unit* const newUnit = CreateUnit(params, false);
  if (!newUnit) {
    // --- Phase H: creation failed (unit cap) — notify the army's brain script ---
    if (!newArmy->IgnoreUnitCap()) {
      if (CAiBrain* const brain = newArmy->GetArmyBrain()) {
        brain->RunScript("OnFailedUnitTransfer");
      }
    }
    return nullptr;
  }

  // --- Phase G: migrate pose, health, and custom name onto the replacement ---
  newUnit->SetPoses(unit->AniActor->GetPriorPoseShared(), unit->AniActor->GetPoseShared());

  if (unit->mVarDat.mHealth != newUnit->mVarDat.mHealth) {
    newUnit->SetHealth(unit->mVarDat.mHealth);
  }

  newUnit->SetCustomName(unit->GetCustomName());

  // --- Phase G (transport): re-populate storage and re-attach children ---
  if (newUnit->AiTransport) {
    for (Unit* const cargo : transferredCargo) {
      if (cargo) {
        newUnit->AiTransport->TransportAddToStorage(cargo);
      }
    }

    const std::size_t childCount = transferredChildren.size();
    for (std::size_t i = 0; i < childCount; ++i) {
      Unit* const child = transferredChildren[i];
      if (!child) {
        continue;
      }

      const int parentBoneIndex = childParentBones[i];
      const int childBoneIndex = childChildBones[i];

      // Re-attach the transferred child to the replacement unit. The attach payload
      // reuses the captured bone indices with an identity relative transform.
      SEntAttachInfo attachInfo(newUnit, childBoneIndex, parentBoneIndex, VTransform{});

      child->AttachTo(attachInfo);
      // Detach the temporary attach node from the replacement's weak chain; the
      // durable linkage now lives in the child's own mAttachInfo.
      attachInfo.mAttachTargetWeak.UnlinkFromOwnerChain();

      newUnit->AiTransport->TransportAssignSlot(child, parentBoneIndex);

      if (newUnit->AiTransport) {
        // Resolve the attach bone's name and fire the child's OnTransportAttach
        // script, matching the transport attach path.
        const std::shared_ptr<const CAniSkel> skeleton = newUnit->AniActor->GetSkeleton();
        const CAniSkel* const skel = skeleton.get();
        const char* boneName = nullptr;
        if (skel) {
          const SAniSkelBone* const bones = skel->mBones.begin();
          const std::size_t boneCount = static_cast<std::size_t>(skel->mBones.end() - bones);
          if (bones && static_cast<std::size_t>(parentBoneIndex) < boneCount) {
            boneName = bones[static_cast<std::size_t>(parentBoneIndex)].mBoneName;
          }
        }
        if (boneName) {
          newUnit->RunScriptStringUnit("OnTransportAttach", boneName, child);
        }
      }
    }
  }

  // --- Phase G (finalize): clear source footprint occupancy for static units ---
  if (!newUnit->IsMobile()) {
    unit->FootprintDown = false;
  }

  unit->Destroy();
  return newUnit;
}

/**
 * Cheat-gated unit creation entrypoint; resolves unit blueprint, builds construction params,
 * and forwards into Sim::CreateUnit(const SUnitConstructionParams&, bool).
 */
void Sim::CreateUnit(
  const uint32_t armyIndex,
  const RResId& blueprintId,
  const SCoordsVec2& pos,
  const float heading
)
{
  if (!CheatsEnabled()) {
    return;
  }

  if (armyIndex >= mArmiesList.size()) {
    return;
  }

  CArmyImpl* const army = mArmiesList[armyIndex];
  if (!army || army->mVarDat.mIsOutOfGame) {
    return;
  }

  const RUnitBlueprint* const blueprint = ResolveUnitBlueprint(mRules, blueprintId);
  if (!blueprint) {
    Logf(
      "CreateUnit: unresolved blueprint '%s' requested by %s.\n",
      blueprintId.name.c_str(),
      GetCurrentCommandSourceName()
    );
    return;
  }

  SUnitConstructionParams params(0, BuildUnitSpawnTransform(pos, heading), army, blueprint, nullptr, true);
  params.mFixElevation = 0;

  (void)CreateUnit(params, true);
}

/**
 * `ICommandSink` slot 7, a cheat command: creates prop `blueprint` at `loc`,
 * unrotated. Formerly split into a free `SpawnPropByBlueprint`.
 */
void Sim::CreateProp(
  const char* const blueprint,
  const moho::math::Vector3f& loc
)
{
  if (!CheatsEnabled()) {
    return;
  }

  // Identity orientation, then the position.
  VTransform transform;
  transform.pos_ = loc;
  (void)PROP_Create(this, transform, blueprint);
}

/**
 * Looks up an entity by id, validates command-source ownership, then
 * destroys the entity through `Entity::Destroy()`.
 */
void Sim::DestroyEntity(
  const EntId entityId
)
{
  Entity* entity = FindEntityById(mEntityDB, entityId);
  if (!entity || !OkayToMessWith(entity)) {
    return;
  }

  entity->Destroy();
}

void Sim::WarpEntity(
  const EntId entityId,
  const VTransform& transform
)
{
  if (!CheatsEnabled()) {
    return;
  }

  Entity* entity = FindEntityById(mEntityDB, entityId);
  if (!entity) {
    return;
  }

  ApplyWarpTransform(entity, transform);
}

/**
 * Applies one UI/info key-value command lane to a controllable live unit.
 */
void Sim::ProcessInfoPair(
  const EntId entityId,
  const scfa::StrArg key,
  const scfa::StrArg val
)
{
  Entity* const entity = FindEntityById(mEntityDB, entityId);
  if (!entity || !OkayToMessWith(entity) || entity->mVarDat.mIsDead != 0u) {
    return;
  }

  if (scfa::STR_EqualsNoCase(key, "SetFireState")) {
    Unit* const unit = entity->IsUnit();
    if (!unit) {
      return;
    }

    EFireState fireState = static_cast<EFireState>(0);
    scfa::RRef fireStateRef{};
    fireStateRef = scfa::MakeRRef<moho::EFireState>(&fireState);
    (void)fireStateRef.SetLexical(val);
    if (static_cast<std::uint32_t>(fireState) <= 2u) {
      unit->SetFireState(static_cast<int>(fireState));
    }

    return;
  }

  if (scfa::STR_EqualsNoCase(key, "SetAutoMode")) {
    Unit* const unit = entity->IsUnit();
    bool value = false;
    if (unit && ParseBoolLiteral(val, value)) {
      unit->SetAutoMode(value);
    }

    return;
  }

  if (scfa::STR_EqualsNoCase(key, "SetAutoSurfaceMode")) {
    Unit* const unit = entity->IsUnit();
    bool value = false;
    if (unit && ParseBoolLiteral(val, value)) {
      unit->SetAutoSurfaceMode(value);
    }

    return;
  }

  if (scfa::STR_EqualsNoCase(key, "SetRepeatQueue")) {
    Unit* const unit = entity->IsUnit();
    bool value = false;
    if (unit && ParseBoolLiteral(val, value)) {
      unit->SetRepeatQueue(value);
    }

    return;
  }

  if (scfa::STR_EqualsNoCase(key, "SetPaused")) {
    Unit* const unit = entity->IsUnit();
    bool value = false;
    if (unit && ParseBoolLiteral(val, value)) {
      unit->SetPaused(value);
    }

    return;
  }

  if (scfa::STR_EqualsNoCase(key, "SiloBuildTactical")) {
    Unit* const unit = entity->IsUnit();
    if (unit && scfa::STR_EqualsNoCase(val, "add")) {
      QueueSiloBuildRequest(unit, 0);
    }

    return;
  }

  if (scfa::STR_EqualsNoCase(key, "SiloBuildNuke")) {
    Unit* const unit = entity->IsUnit();
    if (unit && scfa::STR_EqualsNoCase(val, "add")) {
      QueueSiloBuildRequest(unit, 1);
    }

    return;
  }

  if (scfa::STR_EqualsNoCase(key, "CustomName")) {
    Unit* const unit = entity->IsUnit();
    if (unit) {
      unit->SetCustomName(std::string(val ? val : ""));
    }

    return;
  }

  if (scfa::STR_EqualsNoCase(key, "ToggleScriptBit")) {
    Unit* const unit = entity->IsUnit();
    if (unit) {
      unit->ToggleScriptBit(platform::ReadInt(val));
    }

    return;
  }

  if (scfa::STR_EqualsNoCase(key, "PlayNoStagingPlatformsVO")) {
    Unit* const unit = entity->IsUnit();
    if (!unit) {
      return;
    }

    (void)unit->ArmyRef->GetArmyBrain()->RunScript("OnPlayNoStagingPlatformsVO");
    return;
  }

  if (scfa::STR_EqualsNoCase(key, "PlayBusyStagingPlatformsVO")) {
    Unit* const unit = entity->IsUnit();
    if (!unit) {
      return;
    }

    (void)unit->ArmyRef->GetArmyBrain()->RunScript("OnPlayBusyStagingPlatformsVO");
    return;
  }
}

/**
 * Cheat-gated: calls the global Lua function `functionName` with `args` and restores the stack top.
 */
void Sim::ExecuteLuaInSim(
  const char* const functionName,
  const LuaPlus::LuaObject& args
)
{
  if (!CheatsEnabled()) {
    return;
  }

#if SCFA_SERVER_MODE
  const SSyncRoutingCommand routingCommand(*this);
#endif
  try {
    lua_State* const state = mLuaState->m_state;
    const int savedTop = lua_gettop(state);
    const LuaPlus::LuaFunction<> function{mLuaState->GetGlobal(functionName)};
    function.Call_Object(args);
    lua_settop(state, savedTop);
  } catch (const std::exception& error) {
    scfa::Warnf("Failed to run global lua function '%s':\n%s", functionName, error.what());
  }
}

/**
 * Imports `/lua/SimCallbacks.lua`, resolves `DoCallback`, builds an optional
 * selected-unit table, then executes `DoCallback(callbackName,args,units)`.
 */
void Sim::LuaSimCallback(
  const char* callbackName,
  const LuaPlus::LuaObject& args,
  const BVSet<EntId, EntIdUniverse>& entities
)
{
  LuaPlus::LuaObject selectedUnits(mLuaState);
  if (!entities.Empty()) {
    selectedUnits.AssignNewTable(mLuaState, 0, 0);

    // `end()` is re-evaluated every pass.
    int luaIndex = 1;
    for (BVSet<EntId, EntIdUniverse>::const_iterator it = entities.begin(); it != entities.end(); ++it) {
      Entity* const entity = FindEntityById(mEntityDB, *it);
      if (!entity) {
        continue;
      }

      Unit* const unit = entity->IsUnit();
      if (!unit) {
        continue;
      }

      // Added in our engine implementation: the message names the units, so another player's are left out, as orders
      // do.
      if (SCFA_IsSimFixActive(EScfaSimFix::OrderChecks) && !OkayToMessWith(unit)) {
        continue;
      }

      selectedUnits.SetObject(luaIndex, unit->GetLuaObject());
      ++luaIndex;
    }
  }

#if SCFA_SERVER_MODE
  const SSyncRoutingCommand routingCommand(*this);
#endif
  // A script error is logged. Without it one bad UI callback (e.g. a
  // wrong-arity Issue* call inside SimCallbacks.lua) unwinds out of the sim
  // thread and terminates the game.
  try {
    lua_State* const state = mLuaState->m_state;
    const int oldTop = lua_gettop(state);
    const LuaPlus::LuaObject simCallbacksModule = SCR_Import(mLuaState, "/lua/SimCallbacks.lua");
    const LuaPlus::LuaFunction<> doCallback(simCallbacksModule["DoCallback"]);
    doCallback(callbackName, args, selectedUnits);
    lua_settop(state, oldTop);
  } catch (const lua_RuntimeError& error) {
    scfa::Warnf("Failed to run sim lua callback function '%s':\n%s", callbackName, error.what());
  }
}

/**
 * Parses and applies the `SetArmyColor` sim-console command.
 */
int Sim::SetArmyColor(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)worldPos;
  (void)focusArmy;
  (void)selectedUnits;

  if (!sim || !commandArgs || commandArgs->size() < 5u) {
    if (sim) {
      sim->Printf(kSetArmyColorSyntaxText);
    }
    return 0;
  }

  const int armyIndex = platform::ReadInt((*commandArgs)[1].c_str());
  const int red = platform::ReadInt((*commandArgs)[2].c_str());
  const int green = platform::ReadInt((*commandArgs)[3].c_str());
  const int blue = platform::ReadInt((*commandArgs)[4].c_str());
  const std::uint32_t packedColor = PackOpaqueArmyColor(red, green, blue);

  if (armyIndex < 0 || static_cast<std::size_t>(armyIndex) >= sim->mArmiesList.size()) {
    sim->Printf(kSetArmyColorInvalidArmyText, armyIndex);
    return 0;
  }

  CArmyImpl* const army = sim->mArmiesList[static_cast<std::size_t>(armyIndex)];
  if (!army) {
    sim->Printf(kSetArmyColorInvalidArmyText, armyIndex);
    return 0;
  }

  army->mVarDat.mPlayerColorBgra = packedColor;
  army->mVarDat.mArmyColorBgra = packedColor;
  return 0;
}

/**
 * `DamageUnit <amount>` console command - see the declaration. Both are exactly `WeakPtr<T>::Set`, so they are
 * expressed through it rather than re-spelled here.
 */
int Sim::DamageUnit(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)worldPos;
  (void)focusArmy;

  if (commandArgs == nullptr || commandArgs->size() < 2u) {
    sim->Printf(kDamageUnitUsageText);
    return 0;
  }

  CDamage damage(sim);
  damage.mMethod = CDamage_SINGLE_TARGET;
  damage.mAmount = platform::ReadFloat(commandArgs->at(1).c_str());

  // The instigator the CDamage constructor installed is unlinked again, so
  // debug damage is attributed to nobody.
  damage.mInstigator.Set(nullptr);

  // The shared zero vector.
  damage.mVector = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
  damage.mType = kDamageUnitDamageType;
  damage.mDamageFriendly = 1u;

  if (selectedUnits == nullptr) {
    return 0;
  }

  for (Entity* const entity : selectedUnits->mVec) {
    damage.mTarget.Set(entity);
    SIM_Damage(sim, damage);
  }

  return 0;
}

/**
 * Toggles one debug overlay by name, or prints available overlays and
 * prefix-match diagnostics when selection is omitted/ambiguous.
 */
int Sim::dbg(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)worldPos;
  (void)focusArmy;
  (void)selectedUnits;

  if (sim == nullptr) {
    return 0;
  }

  if (commandArgs == nullptr || commandArgs->empty()) {
    PrintAvailableDebugOverlayList(*sim);
    return 0;
  }

  if (commandArgs->size() > 2u) {
    sim->Printf(kDbgUsageText, commandArgs->front().c_str());
    return 0;
  }

  if (commandArgs->size() < 2u) {
    PrintAvailableDebugOverlayList(*sim);
    return 0;
  }

  const std::string& requestedOverlayName = commandArgs->at(1);

  scfa::RType* selectedType = TryFindExactDebugOverlayType(requestedOverlayName);
  if (selectedType == nullptr) {
    std::vector<const RDebugOverlayClass*> prefixMatches;
    CollectPrefixDebugOverlayTypes(requestedOverlayName, prefixMatches);

    if (prefixMatches.empty()) {
      sim->Printf(kDbgUnknownOverlayText, requestedOverlayName.c_str());
      PrintAvailableDebugOverlayList(*sim);
      return 0;
    }

    if (prefixMatches.size() > 1u) {
      sim->Printf(kDbgAmbiguousOverlayText, requestedOverlayName.c_str());
      sim->Printf(kDbgCouldBeAnyOfText);
      for (const RDebugOverlayClass* const overlayClass : prefixMatches) {
        if (overlayClass == nullptr) {
          continue;
        }
        sim->Printf("  %s - %s", overlayClass->GetName(), overlayClass->mOverlayDescription.c_str());
      }
      return 0;
    }

    selectedType = const_cast<RDebugOverlayClass*>(prefixMatches.front());
  }

  if (selectedType == nullptr) {
    return 0;
  }

  if (
    RDebugOverlay* const existingOverlay = FindDebugOverlayInstanceByType(*sim, *selectedType);
    existingOverlay != nullptr
  ) {
    RemoveDebugOverlayInstance(*existingOverlay);
    return 0;
  }

  sim->mDebugOverlays.push_back(&RDebugOverlay::NewPtr(*selectedType));

  return 0;
}

/**
 * Enables upkeep consumption for each currently selected unit.
 */
int Sim::DebugSetConsumptionActive(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)sim;
  (void)commandArgs;
  (void)worldPos;
  (void)focusArmy;

  ForEachSelectedUnit(selectedUnits, [](Unit& unit) {
    unit.SetConsumptionActive(true);
  });
  return 0;
}

/**
 * Disables upkeep consumption for each currently selected unit.
 */
int Sim::DebugSetConsumptionInActive(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)sim;
  (void)commandArgs;
  (void)worldPos;
  (void)focusArmy;

  ForEachSelectedUnit(selectedUnits, [](Unit& unit) {
    unit.SetConsumptionActive(false);
  });
  return 0;
}

/**
 * Marks selected units as production-active and dispatches
 * `OnProductionActive`.
 */
int Sim::DebugSetProductionActive(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)sim;
  (void)commandArgs;
  (void)worldPos;
  (void)focusArmy;

  ForEachSelectedUnit(selectedUnits, [](Unit& unit) {
    unit.ProductionActive = true;
    unit.RunScript("OnProductionActive");
  });
  return 0;
}

/**
 * Marks selected units as production-inactive and dispatches
 * `OnProductionInActive`.
 */
int Sim::DebugSetProductionInActive(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)sim;
  (void)commandArgs;
  (void)worldPos;
  (void)focusArmy;

  ForEachSelectedUnit(selectedUnits, [](Unit& unit) {
    unit.ProductionActive = false;
    unit.RunScript("OnProductionInActive");
  });
  return 0;
}

/**
 * Enables per-unit AI debug-state display for currently selected units.
 */
int Sim::DebugAIStatesOn(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)sim;
  (void)commandArgs;
  (void)worldPos;
  (void)focusArmy;

  ForEachSelectedUnit(selectedUnits, [](Unit& unit) {
    unit.mDebugAIStates = true;
  });
  return 0;
}

/**
 * Disables per-unit AI debug-state display for currently selected units and
 * clears published AI debug stats.
 */
int Sim::DebugAIStatesOff(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)sim;
  (void)commandArgs;
  (void)worldPos;
  (void)focusArmy;

  ForEachSelectedUnit(selectedUnits, [](Unit& unit) {
    unit.mDebugAIStates = false;
    unit.ShowAIDebugInfo(false);
  });
  return 0;
}

/**
 * Parses `TrackStats <true|false|reset>` and either toggles selected-unit
 * tracking for the focus army or clears `RealTimeStats` for all armies.
 */
int Sim::TrackStats(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)worldPos;

  if (sim == nullptr || commandArgs == nullptr || commandArgs->size() < 2) {
    const char* const commandName =
      (commandArgs != nullptr && !commandArgs->empty()) ? commandArgs->front().c_str() : "TrackStats";
    if (sim != nullptr) {
      sim->Printf("input: %s <true|false|reset>", commandName);
    }
    return 0;
  }

  const std::string& mode = (*commandArgs)[1];
  if (mode != "reset") {
    const bool enableTracking = (mode == "true");
    ForEachSelectedUnit(selectedUnits, [focusArmy, enableTracking](Unit& unit) {
      if (unit.ArmyRef != focusArmy) {
        return;
      }

      unit.RealtimeStatsEnabled = enableTracking ? 1u : 0u;
    });
    return 0;
  }

  for (CArmyImpl* const army : sim->mArmiesList) {
    if (army == nullptr) {
      continue;
    }

    CArmyStats* const armyStats = army->GetArmyStats();
    if (armyStats != nullptr) {
      armyStats->Delete("RealTimeStats");
    }
  }

  return 0;
}
namespace
{

  /**
   * `std::sort` in modern C++20 encapsulates the same heapify + partition + insertion-sort machinery with identical
   * worst-case order.
   */
  void SortDumpUnitsCountEntries(
    DumpUnitsCountEntry* const begin,
    DumpUnitsCountEntry* const end,
    const std::int32_t depthLimit,
    const std::int32_t userContext
  )
  {
    (void)depthLimit;
    (void)userContext;
    if (begin == nullptr || end == nullptr || begin >= end) {
      return;
    }

    std::sort(begin, end, [](const DumpUnitsCountEntry& lhs, const DumpUnitsCountEntry& rhs) {
      return lhs.count > rhs.count;
    });
  }
}

/**
 * Aggregates live units by blueprint owner pointer, sorts by descending
 * population, and logs one `"<blueprintId> <count>"` line per entry.
 */
int Sim::DumpUnits(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)commandArgs;
  (void)worldPos;
  (void)focusArmy;
  (void)selectedUnits;

  if (sim == nullptr || sim->mEntityDB == nullptr) {
    return 0;
  }

  // ABI: fa::vector so counts.push_back(...) names the MSVC8 STL grow lane
  // vector<DumpUnitsCountEntry>::_Insert_n on the capacity-full path;
  // std::vector would inline its own grow.
  fa::vector<DumpUnitsCountEntry> counts;
  EntityDB* const entityDb = sim->mEntityDB;
  CEntityDbAllUnitsNode* node = entityDb->AllUnitsEnd(0u);
  CEntityDbAllUnitsNode* const end = entityDb->AllUnitsEnd();
  while (node != end) {
    Unit* const unit = EntityDB::UnitFromAllUnitsNode(node);
    node = EntityDB::NextAllUnitsNode(node);
    if (unit == nullptr) {
      continue;
    }

    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    auto found = std::find_if(counts.begin(), counts.end(), [blueprint](const DumpUnitsCountEntry& entry) {
      return entry.blueprint == blueprint;
    });
    if (found == counts.end()) {
      counts.push_back(DumpUnitsCountEntry{blueprint, 1});
    } else {
      ++found->count;
    }
  }

  if (!counts.empty()) {
    DumpUnitsCountEntry* const begin = counts.data();
    DumpUnitsCountEntry* const finish = begin + counts.size();
    const auto depthLimit = static_cast<std::int32_t>(counts.size());
    SortDumpUnitsCountEntries(begin, finish, depthLimit, 0);
  }

  for (const DumpUnitsCountEntry& entry : counts) {
    if (entry.blueprint == nullptr) {
      continue;
    }

    scfa::Logf("%s %i", entry.blueprint->mBlueprintId.c_str(), entry.count);
  }

  return 0;
}

/**
 * `DebugDumpArmyStats <armyIndex>` console callback. With fewer than two tokens it prints the usage line; otherwise it
 * parses the index, looks that army up in `mArmiesList` and, when the slot holds a live army.
 */
int Sim::DebugDumpArmyStats(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)worldPos;
  (void)focusArmy;
  (void)selectedUnits;

  if (commandArgs == nullptr || commandArgs->size() < 2u) {
    sim->Printf("usage: DebugDumpArmyStats armyIndex");
    return 0;
  }

  const auto armyIndex = static_cast<std::size_t>(platform::ReadInt((*commandArgs)[1].c_str()));
  if (armyIndex >= sim->mArmiesList.size()) {
    return 0;
  }

  if (CArmyImpl* const army = sim->mArmiesList[armyIndex]; army != nullptr) {
    army->GetArmyStats()->DumpStats();
  }

  return 0;
}

/**
 * Toggles fog-of-war state across every army recon database.
 */
int Sim::SallyShears(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)commandArgs;
  (void)worldPos;
  (void)focusArmy;
  (void)selectedUnits;

  if (sim == nullptr) {
    return 0;
  }

  for (CArmyImpl* const army : sim->mArmiesList) {
    if (army == nullptr) {
      continue;
    }

    CAiReconDBImpl* const reconDb = army->GetReconDB();
    if (reconDb == nullptr) {
      continue;
    }

    reconDb->ReconSetFogOfWar(!reconDb->ReconGetFogOfWar());
  }

  return 0;
}
namespace
{
  constexpr std::uint64_t kInt64SignBitMask = 0x8000000000000000ull;
  constexpr std::uint64_t kInt64MagnitudeMask = 0x7FFFFFFFFFFFFFFFull;
  /**
   * Fild of the sign-bit-only qword, then fchs: +2^63.
   */
  constexpr double kSignedInt64HighBitContribution = 9223372036854775808.0;
