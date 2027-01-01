// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of Sim.cpp, included there: debug and stat helpers.

[[nodiscard]] float ConvertSignedStorageLaneToFloat(
  const std::uint64_t lane
) noexcept
{
  double value = static_cast<double>(lane & kInt64MagnitudeMask);
  if ((lane & kInt64SignBitMask) != 0ull) {
    value += kSignedInt64HighBitContribution;
  }
  return static_cast<float>(value);
}

/**
 * Converts `SEconTotals::mMaxStorage` signed 64-bit ENERGY/MASS lanes into a
 * pair of float lanes using the original sign-bit split conversion path.
 */
[[nodiscard]] SEconPair* BuildSignedMaxStorageFloatPair(
  SEconPair* const outPair,
  const SEconTotals& totals
) noexcept
{
  outPair->ENERGY = ConvertSignedStorageLaneToFloat(totals.mMaxStorage.ENERGY);
  outPair->MASS = ConvertSignedStorageLaneToFloat(totals.mMaxStorage.MASS);
  return outPair;
}
}

/**
 * Increases focus-army extra storage by 10000 energy/mass and credits current
 * resources by the updated max-storage lanes.
 */
int Sim::BlingBling(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)commandArgs;
  (void)worldPos;
  (void)selectedUnits;

  if (focusArmy == nullptr) {
    if (sim != nullptr) {
      sim->Printf("No army chosen");
    }
    return 0;
  }

  CEconomy* const economyInfo = focusArmy->GetEconomy();
  CEconStorage* const storage = GetArmyEconStorage(*focusArmy);
  if (economyInfo == nullptr || storage == nullptr) {
    return 0;
  }

  (void)storage->Chng(-1);
  storage->mAmt.energy += 10000.0f;
  storage->mAmt.mass += 10000.0f;
  (void)storage->Chng(1);

  SEconPair grantedStorage{};
  (void)BuildSignedMaxStorageFloatPair(&grantedStorage, economyInfo->mTotals);
  economyInfo->mResources.energy += grantedStorage.ENERGY;
  economyInfo->mResources.mass += grantedStorage.MASS;

  return 0;
}

/**
 * Zeroes focus-army extra-storage lanes after removing and reapplying storage
 * delta contribution.
 */
int Sim::ZeroExtraStorage(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)commandArgs;
  (void)worldPos;
  (void)selectedUnits;

  if (focusArmy == nullptr) {
    if (sim != nullptr) {
      sim->Printf("No army chosen");
    }
    return 0;
  }

  CEconStorage* const storage = GetArmyEconStorage(*focusArmy);
  if (storage == nullptr) {
    return 0;
  }

  (void)storage->Chng(-1);
  storage->mAmt.energy = 0.0f;
  storage->mAmt.mass = 0.0f;
  (void)storage->Chng(1);
  return 0;
}

/**
 * Parses three impulse components, applies the impulse to each selected
 * unit's motion controller, and forces each selected unit into `LAYER_Air`.
 */
int Sim::AddImpulse(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)worldPos;
  (void)focusArmy;

  if (sim == nullptr || commandArgs == nullptr || commandArgs->size() < 4u) {
    if (sim != nullptr) {
      const int got = commandArgs != nullptr ? static_cast<int>(commandArgs->size()) : 0;
      sim->Printf("Too few arguments: got %i, expected %i", got, 4);
    }
    return 0;
  }

  const moho::math::Vector3f impulse{
    platform::ReadFloat(commandArgs->at(1).c_str()),
    platform::ReadFloat(commandArgs->at(2).c_str()),
    platform::ReadFloat(commandArgs->at(3).c_str())
  };

  ForEachSelectedUnit(selectedUnits, [&impulse](Unit& unit) {
    if (unit.UnitMotion != nullptr) {
      unit.UnitMotion->AddImpulse(impulse, false);
    }
    unit.SetCurrentLayer(LAYER_Air);
  });

  return 0;
}

/**
 * Flushes every army recon database currently attached to this sim.
 */
int Sim::ReconFlush(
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

  if (!sim) {
    return 0;
  }

  for (CArmyImpl* const army : sim->mArmiesList) {
    if (!army) {
      continue;
    }

    CAiReconDBImpl* const reconDb = army->GetReconDB();
    if (reconDb) {
      reconDb->Flush();
    }
  }

  return 0;
}

/**
 * Purges entities by category token and optional army filter.
 */
int Sim::Purge(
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

  if (!sim || !sim->mEntityDB || !commandArgs || commandArgs->size() < 2u) {
    return 0;
  }

  const std::string& categoryToken = commandArgs->at(1);
  const PurgeCategory category = ParsePurgeCategory(categoryToken);
  if (category == PurgeCategory::Unknown) {
    sim->Printf("Invalid type %s", categoryToken.c_str());
    return 0;
  }

  int armyFilter = -1;
  if (commandArgs->size() > 2u) {
    armyFilter = platform::ReadInt(commandArgs->at(2).c_str());
  }

  std::vector<Entity*> targets;
  for (const auto& [entityId, entity] : sim->mEntityDB->mAllUnits) {
    if (!entity) {
      continue;
    }

    if (!EntityMatchesPurgeCategory(*entity, category)) {
      continue;
    }

    if (!EntityMatchesPurgeArmyFilter(*entity, armyFilter)) {
      continue;
    }

    if (!ShouldDestroyEntityForPurge(*entity)) {
      continue;
    }

    targets.push_back(entity);
  }

  for (Entity* const entity : targets) {
    if (entity) {
      entity->Destroy();
    }
  }

  return 0;
}

/**
 * Kills every unit in the requested armies, or every army when no army
 * indexes are supplied.
 */
int Sim::KillAll(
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

  ForEachTargetArmyUnit(sim, commandArgs, [](Unit& unit) {
    unit.Kill(nullptr, "", 0.0f);
  });
  return 0;
}

/**
 * Destroys every unit in the requested armies, or every army when no army
 * indexes are supplied.
 */
int Sim::DestroyAll(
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

  ForEachTargetArmyUnit(sim, commandArgs, [](Unit& unit) {
    static_cast<Entity&>(unit).Destroy();
  });
  return 0;
}

/**
 * Returns the effect-manager pointer lane stored on one `Sim` runtime object.
 */
[[nodiscard]] CEffectManagerImpl* ReadEffectManagerLane(
  const Sim* const sim
)
{
  return sim->mEffectManager;
}

/**
 * Creates one emitter at the cursor world position when a blueprint name is
 * provided.
 */
int Sim::efx_NewEmitter(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)focusArmy;
  (void)selectedUnits;

  if (!sim || !worldPos || !moho::math::Vector3f::IsntNaN(worldPos) || !commandArgs) {
    return 0;
  }

  CEffectManagerImpl* const effectManager = ReadEffectManagerLane(sim);
  if (effectManager == nullptr) {
    return 0;
  }

  if (commandArgs->size() < 2u) {
    return 0;
  }

  const std::string& blueprintName = commandArgs->at(1);
  effectManager->CreateEmitter(*worldPos, blueprintName.c_str(), -1);
  return 0;
}

/**
 * Uses command arg #1 as the target bone name and command args #2..N as emitter blueprint tokens, then attaches each
 * emitter token to each selected unit when the primary emitter blueprint resolves in rules.
 */
int Sim::efx_AttachEmitter(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)worldPos;
  (void)focusArmy;

  if (!sim || !sim->mRules || !commandArgs || !selectedUnits) {
    return 0;
  }

  CEffectManagerImpl* const effectManager = ReadEffectManagerLane(sim);
  if (effectManager == nullptr) {
    return 0;
  }

  if (commandArgs->size() < 3u) {
    return 0;
  }

  const std::string& boneName = commandArgs->at(1);
  const std::string& primaryEmitterBlueprint = commandArgs->at(2);

  RResId emitterId{};
  scfa::STR_InitFilename(&emitterId.name, primaryEmitterBlueprint.c_str());
  if (sim->mRules->GetEmitterBlueprint(emitterId) == nullptr) {
    return 0;
  }

  ForEachSelectedUnit(selectedUnits, [&](Unit& unit) {
    Entity* const entity = static_cast<Entity*>(&unit);
    for (std::size_t index = 2u; index < commandArgs->size(); ++index) {
      const std::string& emitterBlueprint = commandArgs->at(index);
      const int boneIndex = entity->ResolveBoneIndex(boneName.c_str());
      effectManager->CreateAttachedEmitter(entity, boneIndex, emitterBlueprint.c_str(), -1);
    }
  });

  return 0;
}

/**
 * Parses optional `lifetime`, `size`, and `texture` args, then creates a light
 * particle using `ramp_white_01` as the secondary texture.
 */
int Sim::AddLightParticle(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)focusArmy;
  (void)selectedUnits;

  if (!sim || !worldPos || !moho::math::Vector3f::IsntNaN(worldPos)) {
    return 0;
  }

  CEffectManagerImpl* const effectManager = ReadEffectManagerLane(sim);
  if (effectManager == nullptr) {
    return 0;
  }

  float lifetime = 2.0f;
  float size = 1.0f;
  fa::string texturePrimary{};

  if (commandArgs && commandArgs->size() > 1u) {
    for (std::size_t i = 1u; i < commandArgs->size(); ++i) {
      const std::string& key = commandArgs->at(i);
      const std::string* value = (i + 1u < commandArgs->size()) ? &commandArgs->at(i + 1u) : nullptr;
      if (!value) {
        continue;
      }

      if (key == "lifetime") {
        lifetime = platform::ReadFloat(value->c_str());
      } else if (key == "size") {
        size = platform::ReadFloat(value->c_str());
      } else if (key == "texture") {
        texturePrimary.assign_owned(value->c_str());
      }
    }
  }

  const fa::string textureSecondary("ramp_white_01");
  effectManager->CreateLightParticle(*worldPos, texturePrimary, textureSecondary, size, lifetime, -1);
  return 0;
}

/**
 * Joins command args #1..N with spaces and logs the resulting text via
 * `scfa::Logf("%s", ...)`.
 */
int Sim::Log(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)sim;
  (void)worldPos;
  (void)focusArmy;
  (void)selectedUnits;

  std::string joined;
  if (commandArgs != nullptr && commandArgs->size() > 1u) {
    joined = commandArgs->at(1);
    for (std::size_t i = 2u; i < commandArgs->size(); ++i) {
      joined.push_back(' ');
      joined += commandArgs->at(i);
    }
  }

  scfa::Logf("%s", joined.c_str());
  return 0;
}

/**
 * Joins command args #1..N with spaces and warns using `scfa::Warnf("%s", ...)`.
 */
int Sim::SimWarn(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)sim;
  (void)worldPos;
  (void)focusArmy;
  (void)selectedUnits;

  std::string joined;
  if (commandArgs != nullptr && commandArgs->size() > 1u) {
    joined = commandArgs->at(1);
    for (std::size_t i = 2u; i < commandArgs->size(); ++i) {
      joined.push_back(' ');
      joined += commandArgs->at(i);
    }
  }

  scfa::Warnf("%s", joined.c_str());
  return 0;
}

/**
 * Joins command args #1..N with spaces and terminates with `scfa::Die("%s", ...)`. Returns `int` because it's invoked
 * as a Lua C function (which require an `int` return slot for the result count).
 */
int Sim::SimError(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)sim;
  (void)worldPos;
  (void)focusArmy;
  (void)selectedUnits;

  std::string joined;
  if (commandArgs != nullptr && commandArgs->size() > 1u) {
    joined = commandArgs->at(1);
    for (std::size_t i = 2u; i < commandArgs->size(); ++i) {
      joined.push_back(' ');
      joined += commandArgs->at(i);
    }
  }

  scfa::Die("%s", joined.c_str());
  std::abort();
}

/**
 * moho::Sim *, std::vector<fa::string> * Prints the current gravity value, or parses a new scalar and stores it as the
 * downward gravity acceleration on the active sim.
 */
int Sim::sim_Gravity(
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

  if (sim == nullptr || commandArgs == nullptr || commandArgs->empty()) {
    if (sim != nullptr) {
      sim->Printf("input: %s [new-value]", "sim_Gravity");
      sim->Printf("    where new-value is in ogrids/(second^2)");
    }
    return 0;
  }

  if (sim->mPhysConstants == nullptr) {
    return 0;
  }

  moho::math::Vector3f& gravity = sim->mPhysConstants->mGravity;
  if (commandArgs->size() == 1u) {
    sim->Printf("Gravity at %.2f ogrids/(second^2) down.", -gravity.y);
    return 0;
  }

  if (commandArgs->size() == 2u) {
    const std::string& argument = commandArgs->at(1);
    char* end = nullptr;
    const float newGravity = static_cast<float>(platform::ReadNumber(argument.c_str(), &end));
    if (end != argument.c_str()) {
      gravity.y = platform::Minus(platform::NanFromPc(newGravity));
      sim->Printf("Altering gravity to %.2f ogrids/(second^2) down.", newGravity);
    } else {
      sim->Printf("Illegal number: %s", argument.c_str());
    }
    return 0;
  }

  sim->Printf("input: %s [new-value]", commandArgs->front().c_str());
  sim->Printf("    where new-value is in ogrids/(second^2)");
  return 0;
}

/**
 * No-op debug command callback lane.
 */
int Sim::SimAssert(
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
  (void)selectedUnits;
  return 0;
}

/**
 * Triggers an intentional null-write crash for debug fault testing.
 */
int Sim::SimCrash(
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
  (void)selectedUnits;

  *reinterpret_cast<volatile std::uint32_t*>(0) = 0u;
  return 0;
}

/**
 * Triggers an intentional null-write crash for debug fault testing.
 */
int Sim::sim_DebugCrash(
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
  (void)selectedUnits;

  *reinterpret_cast<volatile std::uint32_t*>(0) = 0u;
  return 0;
}

/**
 * Debug console-command stub for the `sim_TestFunc` test entry: prints this
 * sim instance's own address and returns.
 */
int Sim::sim_TestFunc(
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

  sim->Printf("sim=%p", static_cast<const void*>(sim));
  return 0;
}

/**
 * Looks up one scenario callback in `ScenarioInfo.Env` using command arg #1
 * and invokes it if present; warns when the callback is undefined.
 */
int Sim::ScenarioMethod(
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

  if (commandArgs == nullptr) {
    return 0;
  }

  const int argumentCount = static_cast<int>(commandArgs->size());
  if (argumentCount < 2 || sim == nullptr || sim->mLuaState == nullptr) {
    return argumentCount;
  }

  const std::string& methodName = commandArgs->at(1);
  LuaPlus::LuaObject globals = sim->mLuaState->GetGlobals();
  LuaPlus::LuaObject scenarioInfoObject = globals["ScenarioInfo"];
  LuaPlus::LuaObject scenarioEnvObject = scenarioInfoObject["Env"];
  LuaPlus::LuaObject scenarioMethodObject = scenarioEnvObject[methodName.c_str()];

  if (scenarioMethodObject) {
    LuaPlus::LuaFunction scenarioMethodFunction(scenarioMethodObject);
    scenarioMethodFunction.Call();
  } else {
    scfa::Warnf("ScenarioMethod '%s' not present", methodName.c_str());
  }

  return 0;
}

/**
 * Builds one Lua expression from sim-command args #1..N, exposes the first selected unit as global `__selected_unit`,
 * executes the expression, then clears `__selected_unit`.
 */
int Sim::SimLua(
  Sim* const sim,
  CSimConCommand::ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f* const worldPos,
  CArmyImpl* const focusArmy,
  EntitySetTemplate<Unit>* const selectedUnits
)
{
  (void)worldPos;
  (void)focusArmy;

  if (sim == nullptr || commandArgs == nullptr || commandArgs->size() < 2u || sim->mLuaState == nullptr) {
    return 0;
  }

  auto clearSelectedUnitGlobal = [sim]() {
    lua_State* const rawState = sim->mLuaState != nullptr ? sim->mLuaState->GetCState() : nullptr;
    if (rawState == nullptr) {
      return;
    }

    lua_pushnil(rawState);
    lua_setglobal(rawState, "__selected_unit");
  };

  LuaPlus::LuaObject globals = sim->mLuaState->GetGlobals();
  Unit* selectedUnit = nullptr;
  if (selectedUnits != nullptr && selectedUnits->mVec.begin() != selectedUnits->mVec.end()) {
    selectedUnit = static_cast<Unit*>(*selectedUnits->mVec.begin());
  }

  if (selectedUnit != nullptr) {
    LuaPlus::LuaObject selectedUnitObject = selectedUnit->GetLuaObject();
    globals.SetObject("__selected_unit", selectedUnitObject);
  } else {
    clearSelectedUnitGlobal();
  }

  std::string commandText = commandArgs->at(1);
  for (std::size_t argIndex = 2u; argIndex < commandArgs->size(); ++argIndex) {
    commandText.push_back(' ');
    commandText += commandArgs->at(argIndex);
  }

  sim->Printf("%s", commandText.c_str());
  (void)SCR_LuaDoString(commandText.c_str(), sim->mLuaState);
  clearSelectedUnitGlobal();
  return 0;
}

/**
 * `DebugSetPlayableRect x0 y0 x1 y1`. Parses the four bounds with `atoi` into a `scfa::Rect2i` laid out
 * `{x0, z0, x1, z1}` (arg2 -> z0, arg3 -> x1, arg4 -> z1), asks the sim's `STIMap` to clamp and adopt it.
 */
int Sim::DebugSetPlayableRect(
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

  if (commandArgs == nullptr || commandArgs->size() < 5u) {
    sim->Printf(kDebugSetPlayableRectUsageText);
    return 0;
  }

  const scfa::Rect2i playableRect{
    platform::ReadInt(commandArgs->at(1u).c_str()),
    platform::ReadInt(commandArgs->at(2u).c_str()),
    platform::ReadInt(commandArgs->at(3u).c_str()),
    platform::ReadInt(commandArgs->at(4u).c_str())
  };

  if (!sim->mMapData->SetPlayableMapRect(playableRect)) {
    sim->Printf(kDebugSetPlayableRectInvalidText);
    return 0;
  }

  const fa::string syncCommand = scfa::STR_Printf(
    kDebugSetPlayableRectSyncFormat,
    commandArgs->at(1u).c_str(),
    commandArgs->at(3u).c_str(),
    commandArgs->at(2u).c_str(),
    commandArgs->at(4u).c_str()
  );
  (void)SCR_LuaDoString(syncCommand.c_str(), sim->mLuaState);
  return 0;
}

/**
 * Builds and executes `DebugMoveCamera(x0,y0,x1,y1)` in Sim Lua from command
 * args #1..#4.
 */
int Sim::DebugMoveCamera(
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

  if (commandArgs == nullptr || commandArgs->size() < 5u) {
    sim->Printf("usage: DebugMoveCamera x0 y0 x1 y1");
    return 0;
  }

  const fa::string commandText = scfa::STR_Printf(
    "DebugMoveCamera(%s,%s,%s,%s)",
    commandArgs->at(1).c_str(),
    commandArgs->at(2).c_str(),
    commandArgs->at(3).c_str(),
    commandArgs->at(4).c_str()
  );
  (void)SCR_LuaDoString(commandText.c_str(), sim->mLuaState);
  return 0;
}
