// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of Sim.cpp, included there: Sim setup, creation and post-initialization.

/**
 * New-game initialization pass, populating the subsystems the constructor left null and running the Lua
 * `SetupSession`/`BeginSession` callbacks around `CreateArmies`/`PostInitialize`.
 */
void Sim::Setup(
  LaunchInfoNew* const info
)
{
  mCheatsEnabled = info->mCheatsEnabled;
  SIM_ResetFlattenLog(); // Added in our engine implementation (replay keyframes)

  // Disk-watcher task, staged on the disk-watcher task stage.
  (void)CTask::CreateTaskThread(new ScrDiskWatcherTask(mLuaState), &mDiskWatcherTaskStage, true);

  // Decal buffer.
  {
    auto* const newDecalBuffer = new CDecalBuffer(this);
    CDecalBuffer* const previousDecalBuffer = mDecalBuffer;
    mDecalBuffer = newDecalBuffer;
    if (previousDecalBuffer) {
      delete previousDecalBuffer;
    }
  }

  // Per-run RNG stream seeded from the launch info.
  {
    auto* const newRng = new CRandomStream(static_cast<std::uint32_t>(info->mInitSeed));
    CRandomStream* const previousRng = mRngState;
    mRngState = newRng;
    if (previousRng) {
      delete previousRng;
    }
  }

  // Physics constants (gravity = (0, -4.9, 0)).
  {
    auto* const newPhys = new SPhysConstants();
    SPhysConstants* const previousPhys = mPhysConstants;
    mPhysConstants = newPhys;
    delete previousPhys;
  }

  // Build the ScenarioInfo.ArmySetup Lua table from the army name/setup strings.
  // The scenario table is deserialized from the launch info's ScenarioInfo blob,
  // and each army's setup table from its entry in the army-setup string vector.
  LuaPlus::LuaObject scenarioInfo{};
  (void)SCR_FromString(&scenarioInfo, info->mScenarioInfo, mLuaState);

  fa::vector<LuaPlus::LuaObject> armySetupObjects{};
  LuaPlus::LuaObject armySetupTable{};
  armySetupTable.AssignNewTable(mLuaState, 0, 0);

  const std::size_t armyCount = info->mStrVec.size();
  for (std::size_t armyIndex = 0; armyIndex < armyCount; ++armyIndex) {
    LuaPlus::LuaObject armySetup{};
    (void)SCR_FromString(&armySetup, info->mStrVec.begin()[armyIndex], mLuaState);
    armySetup.SetInteger("ArmyIndex", static_cast<std::int32_t>(armyIndex + 1));
    armySetupObjects.push_back(armySetup);

    // Added in our engine implementation: the host chose this table. An
    // ArmyName that is not a string made GetString raise a Lua error out of sim
    // construction; such an army is named by its slot the way FAF names armies.
    const LuaPlus::LuaObject armyNameObject = armySetup["ArmyName"];
    const fa::string armyName = armyNameObject.IsString()
      ? fa::string(armyNameObject.GetString())
      : scfa::STR_Printf("ARMY_%d", static_cast<int>(armyIndex + 1));
    armySetupTable.SetObject(armyName.c_str(), armySetup);
  }
  scenarioInfo.SetObject("ArmySetup", armySetupTable);
  mLuaState->GetGlobals().SetObject("ScenarioInfo", scenarioInfo);

  // Added in our engine implementation (.plans/water-levels/PLAN.md): the map's water bodies,
  // before any script asks for a water level. Sea only unless the session has
  // EScfaSimFix::WaterBodies on.
  mMapData->InstallWaterBodies(scenarioInfo);

  // SetupSession() Lua callback. Only the call is guarded (runtime_error).
  {
    const LuaPlus::LuaFunction<> setupSession(mLuaState->GetGlobal("SetupSession"));
    try {
      setupSession.Call();
    } catch (const fa::runtime_error& error) {
      scfa::Warnf("Error calling SetupSession in SimInit.lua: %s", error.what());
    }
  }

  // Refresh heightfield bounds to the full grid.
  {
    CHeightField* const heightField = mMapData->mHeightField.get();
    const scfa::Rect2i fullBounds{0, 0, 0x7FFFFFFF, 0x7FFFFFFF};
    heightField->UpdateBounds(fullBounds);
  }

  // Formation database.
  {
    auto* const newFormationDB = new CAiFormationDBImpl();
    newFormationDB->mSim = this;
    CAiFormationDBImpl* const previousFormationDB = mFormationDB;
    mFormationDB = newFormationDB;
    if (previousFormationDB) {
      delete previousFormationDB;
    }
  }

  mSimResources.reset(new CSimResources());

  // Resolve ScenarioInfo.Options for the army/post-init callbacks.
  LuaPlus::LuaObject scenarioInfoOptions = mLuaState->GetGlobals().Lookup("ScenarioInfo.Options");

  // Entity database.
  {
    auto* const newEntityDB = new EntityDB();
    EntityDB* const previousEntityDB = mEntityDB;
    mEntityDB = newEntityDB;
    if (previousEntityDB) {
      delete previousEntityDB;
    }
  }

  // Command database.
  {
    auto* const newCommandDB = new CCommandDB(this);
    CCommandDB* const previousCommandDB = mCommandDB;
    mCommandDB = newCommandDB;
    if (previousCommandDB) {
      delete previousCommandDB;
    }
  }

  // Effect manager (interface-owned).
  {
    auto* const newEffectManager = new CEffectManagerImpl(this);
    CEffectManagerImpl* const previousEffectManager = mEffectManager;
    mEffectManager = newEffectManager;
    if (previousEffectManager) {
      delete previousEffectManager;
    }
  }

  // Create the armies from the scenario launch info.
  CreateArmies(info->mArmyLaunchInfo, armySetupObjects, scenarioInfoOptions);

  // Optional sound manager: only when a non-empty engine list is configured and
  // sound is not disabled. Added in our engine implementation (plan WPL.4): the
  // configuration is the client's, tested through SimHasSounds
  // (CSimSoundManager.h).
  if (SimHasSounds()) {
    auto* const newSoundManager = new CSimSoundManager(this);
    CSimSoundManager* const previousSoundManager = mSoundManager;
    mSoundManager = newSoundManager;
    if (previousSoundManager) {
      delete previousSoundManager;
    }
  }

  // Spawn scenario props unless /noprops was requested. Each record's blueprint
  // id is resolved through the rules and instantiated at its stored transform.
  if (!CFG_GetArgOption("/noprops", 0u, nullptr)) {
    CWldProps* const props = info->mProps;
    int propCount = 0;
    if (props != nullptr && !props->mEntries.empty()) {
      propCount = static_cast<int>(props->mEntries.size());
      for (const CWldPropEntry* entry = props->mEntries.begin(); entry != props->mEntries.end(); ++entry) {
        (void)PROP_Create(this, entry->mTransform, entry->mBlueprintPath.c_str());
      }
    }
    scfa::Warnf(" PROPS NUM = %d", propCount);
  }

  // Added in our engine implementation (dedicated-server plan WPL.18): the Lua pairs()
  // order, for headless --lua-pairs. Off by default.
  if (sim_LuaPairsDumpPath != nullptr) {
    DumpLuaPairsOrder(mLuaState->m_state, sim_LuaPairsDumpPath);
  }

  // BeginSession() Lua callback: lookup and call are both guarded
  // (std::exception).
  try {
    const LuaPlus::LuaFunction<> beginSession(mLuaState->GetGlobal("BeginSession"));
    beginSession.Call();
  } catch (const std::exception& error) {
    scfa::Warnf("BeginSession() choked: %s", error.what());
  }

  // Final post-initialization pass (prebuilt units, etc.).
  PostInitialize(scenarioInfoOptions);
}

/**
 * Factory entry point and coupling hub for the Sim construction chain. Allocates one Sim,
 * constructs it from the launch info, publishes it as the `sInstance` singleton.
 */
Sim* Sim::Create(
  const std::shared_ptr<LaunchInfoBase>& launchInfo
)
{
  LaunchInfoBase* const info = launchInfo.get();

  // Allocate + placement-construct the Sim.
  Sim* const sim = new Sim(info);
  Sim::sInstance = sim;

  if (LaunchInfoNew* const newInfo = info->GetNew(); newInfo != nullptr) {
    sim->Setup(newInfo);
    return sim;
  }

  if (LaunchInfoLoad* const loadInfo = info->GetLoad(); loadInfo != nullptr) {
    sim->Load(loadInfo);
    return sim;
  }

  const fa::string message = scfa::STR_Printf("Foreign subclass of LaunchInfoBase: %s", typeid(*info).name());
  throw std::runtime_error(message.c_str());
}

/**
 * Reverse-construction teardown. Stops the task stages.
 */
Sim::~Sim()
{
  // Added in our engine implementation (issue #216): a dump still owed is taken while the state
  // it describes exists.
  CDesyncRecorder::Detach(*this);

  lights::SimLightsOnSimDestroyed(this); // Lua dynamic lights (visual only, docs/graphics/DYNAMIC_LIGHTS.md)
  environment::SimOnDestroyed(this);     // what its scripts asked of the map environment (visual only)

#if SCFA_ARCH_64BIT
  UNIT_ReportSplitTicks(); // sim_UnitComputeCheck
  UNIT_ReportTicksAhead(); // sim_UnitTicksAhead
  STEER_ReportAhead();     // sim_SteeringAhead
  NAV_ReportAhead();       // sim_NavigatorsAhead
#endif

  // Stop the three task stages (disk-watcher + two sim task stages).
  mDiskWatcherTaskStage.Teardown();
  mTaskStageA.Teardown();
  mTaskStageB.Teardown();

  // Formation DB (interface-owned; virtual delete).
  if (mFormationDB) {
    delete mFormationDB;
    mFormationDB = nullptr;
  }

  // Occupation grid.
  if (mOGrid) {
    delete mOGrid;
    mOGrid = nullptr;
  }

  // Command DB.
  if (mCommandDB) {
    delete mCommandDB;
    mCommandDB = nullptr;
  }

  // Armies (each entry owned).
  for (std::size_t i = 0; i < mArmiesList.size(); ++i) {
    if (mArmiesList[i]) {
      delete mArmiesList[i];
      mArmiesList[i] = nullptr;
    }
  }

  // Entity DB.
  if (mEntityDB) {
    delete mEntityDB;
    mEntityDB = nullptr;
    EntityMemoryManager::Instance().Clear();
  }

  // Random stream (raw storage).
  if (mRngState) {
    delete mRngState;
    mRngState = nullptr;
  }

  // Path tables.
  if (mPathTables) {
    delete mPathTables;
    mPathTables = nullptr;
  }

  // Sim convar instances (interface-owned).
  for (CSimConVarInstanceBase*& simVar : mSimVars) {
    if (simVar) {
      delete simVar;
      simVar = nullptr;
    }
  }

  // Effect manager (interface-owned).
  if (mEffectManager) {
    delete mEffectManager;
    mEffectManager = nullptr;
  }

  // Decal buffer.
  if (mDecalBuffer) {
    delete mDecalBuffer;
    mDecalBuffer = nullptr;
  }

  // Sound manager (interface-owned).
  if (mSoundManager) {
    delete mSoundManager;
    mSoundManager = nullptr;
  }

  // Close and rotate the synclog: retain the current line for desync-free runs,
  // then delete each retained log file recorded in mDesyncLogLines.
  if (mLog) {
    std::fclose(mLog);
    mLog = nullptr;
    if (mIsDesyncFree) {
      mDesyncLogLines.push_back(mDesyncLogLine);
    }
  }
  while (!mDesyncLogLines.empty()) {
    const fa::string logFile = mDesyncLogLines.front();
    (void)mDesyncLogLines.erase(mDesyncLogLines.begin());
    if (!::DeleteFileA(logFile.c_str())) {
      scfa::Warnf("Error removing sim log file: %s", logFile.c_str());
    }
  }

  // Cancel the rules Lua export, then destroy the Lua state.
  mRules->CancelExport(mLuaState);
  if (mLuaState) {
    delete mLuaState;
    mLuaState = nullptr;
  }

  // The sim resources' reference goes right after the Lua state and before the map data, as in the
  mSimResources.reset();

  // Clear the global "current sim" singleton (before member teardown).
  Sim::sInstance = nullptr;

  // `mDeletionQueue`'s destructor, at its place in the member teardown
  // order this body spells out.
  mDeletionQueue.clear_and_release();

  // Physics constants (raw storage).
  if (mPhysConstants) {
    delete mPhysConstants;
    mPhysConstants = nullptr;
  }

  // Map data.
  if (mMapData) {
    delete mMapData;
    mMapData = nullptr;
  }

  // Remaining container / shared_ptr / task-stage / sync-filter members are
  // destroyed by their own destructors after this body returns.
}

/**
 * Resizes `mArmiesList` to the number of scenario army-launch entries, allocates one `CArmyImpl` per slot via
 * `AllocateScenarioArmy`.
 */
void Sim::CreateArmies(
  const fa::vector<ArmyLaunchInfo>& launchInfo,
  const fa::vector<LuaPlus::LuaObject>& armySetupObjects,
  const LuaPlus::LuaObject& scenarioInfoOptions
)
{
  const std::size_t armyCount = launchInfo.size();
  mArmiesList.resize(armyCount);

  for (std::size_t armyIndex = 0; armyIndex < armyCount; ++armyIndex) {
    const bool isFocusArmy = (static_cast<std::int32_t>(armyIndex) == mSyncFilter.focusArmy);

    CArmyImpl* const army = AllocateScenarioArmy(
      this,
      static_cast<std::int32_t>(armyIndex),
      launchInfo[armyIndex],
      armySetupObjects[armyIndex],
      scenarioInfoOptions,
      isFocusArmy
    );
    mArmiesList[armyIndex] = army;

    try {
      const LuaPlus::LuaObject globals = mLuaState->GetGlobals();
      const LuaPlus::LuaFunction<> onCreateArmyBrain(globals["OnCreateArmyBrain"]);
      CAiBrain* const brain = army->GetArmyBrain();
      onCreateArmyBrain.Call_IntBrainStr2(
        static_cast<unsigned int>(armyIndex + 1),
        brain != nullptr ? &brain->mLuaObj : nullptr,
        army->mConstDat.mArmyName.c_str(),
        army->mConstDat.mPlayerName.c_str()
      );
    } catch (const std::exception& ex) {
      scfa::Warnf("Error calling OnCreateArmyBrain: %s", ex.what());
    }
  }
}

/**
 * Checks launch option `PrebuiltUnits`; when enabled (`"On"`), calls the global Lua function `InitializePrebuiltUnits`
 * once for each non-civilian army using the army name string.
 */
void Sim::PostInitialize(
  const LuaPlus::LuaObject& launchOptions
)
{
  const LuaPlus::LuaObject prebuiltUnitsOption = launchOptions["PrebuiltUnits"];
  if (prebuiltUnitsOption.IsNil()) {
    return;
  }

  const std::string prebuiltUnitsMode(prebuiltUnitsOption.GetString());
  if (prebuiltUnitsMode != "On") {
    return;
  }

  for (CArmyImpl* const army : mArmiesList) {
    if (army->mConstDat.mIsCivilian != 0u) {
      continue;
    }

    const LuaPlus::LuaObject globals = mLuaState->GetGlobals();
    const LuaPlus::LuaFunction<> initializePrebuiltUnits(globals["InitializePrebuiltUnits"]);
    try {
      initializePrebuiltUnits(army->mConstDat.mArmyName.c_str());
    } catch (const std::exception& ex) {
      scfa::Warnf("Error calling InitializePrebuiltUnits: %s", ex.what());
    }
  }
}

/**
 * Returns the currently bound simulation resources interface lane.
 */
const ISimResources* Sim::GetResources() const
{
  return mSimResources.get();
}

CDebugCanvas* Sim::GetDebugCanvas()
{
  if (!mDebugCanvas1) {
    mDebugCanvas1.reset(new CDebugCanvas());
  }
  return mDebugCanvas1.get();
}

/**
 * Unlinks one entity-set node from its current ring and inserts it into the
 * sim EntityDB registered-set list.
 */
void Sim::RegisterEntitySet(
  EntitySetBase* const set
)
{
  if (!set || !mEntityDB) {
    return;
  }

  mEntityDB->RegisterEntitySet(*set);
}

/*
 * Rebinds one `shared_ptr<SParticleBuffer>` from a raw pointer and releases
 * prior ownership.
 *
 * `Sim::GetParticleBuffer` calls `mParticleBuffer.reset(new SParticleBuffer())`.
 */
