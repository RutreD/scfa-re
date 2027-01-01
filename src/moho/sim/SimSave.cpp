// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiPathNavigator.h"
#include "moho/ai/NavRangeStop.h"
#include "moho/path/FlowField.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/reflection/SerializationError.h"
#include "moho/sim/SimPrivate.h"

#include <string_view>

#include "moho/lua/SCR_String.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "scfa/core/utils/Logging.h"

namespace
{

  scfa::RType* LookupRTypeWithTinyThreadCache(
    const std::type_info& dynamicTypeInfo
  )
  {
    struct CachedTypeInfoEntry
    {
      const std::type_info* typeInfo;
      scfa::RType* type;
    };

    thread_local std::array<CachedTypeInfoEntry, 3> cache{};

    for (std::size_t i = 0; i < cache.size(); ++i) {
      const CachedTypeInfoEntry& entry = cache[i];
      if (entry.typeInfo == nullptr || entry.type == nullptr) {
        continue;
      }

      if (entry.typeInfo == &dynamicTypeInfo || *entry.typeInfo == dynamicTypeInfo) {
        if (i != 0u) {
          const CachedTypeInfoEntry hit = entry;
          for (std::size_t j = i; j > 0u; --j) {
            cache[j] = cache[j - 1u];
          }
          cache[0] = hit;
        }
        return cache[0].type;
      }
    }

    scfa::RType* const resolved = scfa::LookupRType(dynamicTypeInfo);
    for (std::size_t i = cache.size() - 1u; i > 0u; --i) {
      cache[i] = cache[i - 1u];
    }
    cache[0] = CachedTypeInfoEntry{&dynamicTypeInfo, resolved};
    return resolved;
  }

  /**
   * Builds owner `RRef` for Sim serializer paths. Exact `Sim` pointers keep static type; derived runtime types are
   * resolved and back-adjusted to the complete object start.
   */
  scfa::RRef MakeSimOwnerRef(
    Sim* sim
  )
  {
    scfa::RType* const simType = scfa::RTypeOf<Sim>();

    scfa::RRef out{};
    out.mObj = sim;
    out.mType = simType;
    if (!sim) {
      return out;
    }

    const std::type_info& dynamicTypeInfo = typeid(*sim);
    if (dynamicTypeInfo == typeid(Sim)) {
      return out;
    }

    scfa::RType* const dynamicType = LookupRTypeWithTinyThreadCache(dynamicTypeInfo);

    std::int32_t baseOffset = 0;
    const bool isDerived = dynamicType && simType && dynamicType->IsDerivedFrom(simType, &baseOffset);
    SCFA_ASSERT(isDerived);
    if (!isDerived) {
      out.mType = dynamicType ? dynamicType : simType;
      return out;
    }

    out.mObj = static_cast<void*>(scfa::CompleteObject(sim, baseOffset));
    out.mType = dynamicType;
    return out;
  }

  void WriteArchiveUIntCompat(
    scfa::WriteArchive* archive,
    const std::uint32_t value
  )
  {
    if (!archive) {
      return;
    }

    if constexpr (requires(scfa::WriteArchive* a) { a->WriteUInt(0u); }) {
      archive->WriteUInt(static_cast<unsigned int>(value));
    } else {
      archive->WriteULong(static_cast<unsigned long>(value));
    }
  }

  [[nodiscard]] scfa::RType* ResolveRect2iRType()
  {
    scfa::RType* rectType = scfa::Rect2i::sType;
    if (rectType == nullptr) {
      rectType = scfa::LookupRType(typeid(scfa::Rect2<int>));
      scfa::Rect2i::sType = rectType;
    }
    return rectType;
  }
} // namespace

/**
 * Serializes map playable-rect state by writing: - one `Rect2i` copied from `mMapData->mPlayableRect`; - the size of
 * `mLoadedMapRects`; - each loaded `Rect2i` element.
 */
void Sim::SerMapData(
  scfa::WriteArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::Rect2i playableRect = mMapData->mPlayableRect;
  scfa::RRef nullOwnerRef{};
  archive->Write(ResolveRect2iRType(), &playableRect, nullOwnerRef);

  WriteArchiveUIntCompat(archive, static_cast<std::uint32_t>(mLoadedMapRects.size()));
  for (scfa::Rect2i& loadedRect : mLoadedMapRects) {
    scfa::RRef elementOwnerRef{};
    archive->Write(ResolveRect2iRType(), &loadedRect, elementOwnerRef);
  }
}

/**
 * Reads the playable rectangle and applies it to `mMapData`, reads the loaded map-rect list into `mLoadedMapRects`,
 * then makes `mCachedMapRects` a copy of it.
 */
void Sim::SerMapData(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  scfa::Rect2i playableRect{};
  scfa::RRef ownerRef{};
  archive->Read(ResolveRect2iRType(), &playableRect, ownerRef);
  (void)mMapData->SetPlayableMapRect(playableRect);

  std::uint32_t rectCount = 0;
  archive->ReadCount(&rectCount);

  mLoadedMapRects.resize(rectCount, scfa::Rect2i{});
  for (scfa::Rect2i& loadedRect : mLoadedMapRects) {
    scfa::RRef elementOwnerRef{};
    archive->Read(ResolveRect2iRType(), &loadedRect, elementOwnerRef);
  }

  mCachedMapRects.resize(mLoadedMapRects.size(), scfa::Rect2i{});
  (void)std::copy(mLoadedMapRects.begin(), mLoadedMapRects.end(), mCachedMapRects.begin());
}

/**
 * Serializes owned army pointers from `mArmiesList` as count + owned
 * `SimArmy` raw-pointer entries.
 */
void Sim::SerArmies(
  scfa::WriteArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const std::uint32_t armyCount = static_cast<std::uint32_t>(mArmiesList.size());
  WriteArchiveUIntCompat(archive, armyCount);

  scfa::RRef ownerRef{};
  for (CArmyImpl* const army : mArmiesList) {
    archive->WritePointer<moho::SimArmy>(army, scfa::TrackedPointerState::Owned, ownerRef);
  }
}

/**
 * Reads owned army pointers from archive into `mArmiesList` using
 * archive-count resize + per-entry owned pointer load.
 */
void Sim::SerArmies(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  unsigned int armyCount = 0u;
  archive->ReadCount(&armyCount);

  mArmiesList.resize(static_cast<std::size_t>(armyCount));

  scfa::RRef nullOwner{};
  for (std::size_t i = 0; i < static_cast<std::size_t>(armyCount); ++i) {
    SimArmy* loadedArmy = nullptr;
    archive->ReadPointerOwned(&loadedArmy, &nullOwner);
    if (loadedArmy == nullptr) {
      throw scfa::SerializationError("State check did not pass: every saved army is there");
    }
    mArmiesList[i] = static_cast<CArmyImpl*>(loadedArmy);
  }
}

/**
 * Writes one unowned entity-pointer chain from `mCoordEntities` and
 * terminates the stream with a null entity sentinel.
 */
void Sim::SerDirtyEnts(
  scfa::WriteArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef nullOwner{};
  for (Entity* const entity : mCoordEntities.owners()) {
    archive->WritePointer<moho::Entity>(entity, scfa::TrackedPointerState::Unowned, nullOwner);
  }

  archive->WritePointer<moho::Entity>(nullptr, scfa::TrackedPointerState::Unowned, nullOwner);
}

/**
 * Reads one unowned entity-pointer stream and relinks each loaded entity's
 * coord-node into `mCoordEntities` until a null sentinel is encountered.
 */
void Sim::SerDirtyEnts(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  scfa::RRef ownerRef{};
  Entity* entity = nullptr;
  (void)archive->ReadPointer(&entity, &ownerRef);
  while (entity != nullptr) {
    entity->LinkDirty(*this);
    ownerRef = scfa::RRef{};
    (void)archive->ReadPointer(&entity, &ownerRef);
  }
}
namespace
{
  /**
   * Reads (key, value) LuaObject pairs from `archive` and assigns each into `table` until a nil-key sentinel is read.
   * Used to restore the sim's Lua globals table at the end of the load-serialization pass.
   */
  void ReadLuaTableEntriesFromArchive(
    scfa::ReadArchive* const archive,
    LuaPlus::LuaObject table
  )
  {
    scfa::RType* luaObjectType = LuaPlus::LuaObject::sType;
    if (!luaObjectType) {
      luaObjectType = scfa::LookupRType(typeid(LuaPlus::LuaObject));
      LuaPlus::LuaObject::sType = luaObjectType;
    }

    while (true) {
      LuaPlus::LuaObject key;
      scfa::RRef keyRef{};
      archive->Read(luaObjectType, &key, keyRef);
      if (key.IsNil()) {
        break;
      }

      LuaPlus::LuaObject value;
      scfa::RRef valueRef{};
      archive->Read(luaObjectType, &value, valueRef);
      table.SetObject(key, value);
    }
  }

  /**
   * Names the nine objects that already exist on both ends of a sim archive before any payload moves: the sim itself,
   * its Lua state, the game rules and the footprint blueprint they own, the map, the path tables.
   */
  void CollectSimArchiveRoots(
    moho::Sim* const sim,
    scfa::RRef (&outRoots)[9]
  )
  {
    outRoots[0] = MakeSimOwnerRef(sim);
    outRoots[1] = scfa::MakeRRef<LuaPlus::LuaState>(sim->mLuaState);
    outRoots[2] = scfa::MakeRRef<moho::RRuleGameRules>(sim->mRules);
    outRoots[3] = scfa::MakeRRef<moho::SRuleFootprintsBlueprint>(
      const_cast<moho::SRuleFootprintsBlueprint*>(sim->mRules->GetFootprints())
    );
    (void)scfa::RRef_STIMap(&outRoots[4], sim->mMapData);
    outRoots[5] = scfa::MakeRRef<moho::PathTables>(sim->mPathTables);
    outRoots[6] = scfa::MakeRRef<moho::CTaskStage>(&sim->mTaskStageA);
    outRoots[7] = scfa::MakeRRef<moho::CTaskStage>(&sim->mDiskWatcherTaskStage);
    outRoots[8] = scfa::MakeRRef<moho::CTaskStage>(&sim->mTaskStageB);
  }
} // namespace

/**
 * Core Sim load-serialization routine used by Sim serializer callback.
 */
void Sim::SerializeLoadBody(
  scfa::ReadArchive* archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  scfa::RRef roots[9]{};
  CollectSimArchiveRoots(this, roots);
  for (const scfa::RRef& root : roots) {
    (void)archive->TrackPointer(root);
  }

  (void)SCR_LuaDoString("ResetSyncTable()", mLuaState);
  SerMapData(archive);
  archive->ReadUInt(&mCurTick);

  CRandomStream* random = nullptr;
  archive->ReadPointerOwned(&random, &ownerRef);
  delete std::exchange(mRngState, random);
  SPhysConstants* physics = nullptr;
  archive->ReadPointerOwned(&physics, &ownerRef);
  delete std::exchange(mPhysConstants, physics);

  // The grid is constructed with this Sim; its serializer registers that
  // existing instance rather than constructing a replacement pointer.
  archive->Read(scfa::RTypeOf<COGrid>(), mOGrid, ownerRef);
  IAiFormationDB* formation = nullptr;
  archive->ReadPointerOwned(&formation, &ownerRef);
  delete std::exchange(mFormationDB, static_cast<CAiFormationDBImpl*>(formation));

  {
    std::shared_ptr<ISimResources> resources;
    archive->ReadPointerShared(&resources, &ownerRef);
    mSimResources = std::static_pointer_cast<CSimResources>(resources);
  }
  SerArmies(archive);

  CCommandDB* commands = nullptr;
  archive->ReadPointerOwned(&commands, &ownerRef);
  delete std::exchange(mCommandDB, commands);
  archive->ReadUInt(&mNextCommandSerial);

  CDecalBuffer* decals = nullptr;
  archive->ReadPointerOwned(&decals, &ownerRef);
  delete std::exchange(mDecalBuffer, decals);
  IEffectManager* effects = nullptr;
  archive->ReadPointerOwned(&effects, &ownerRef);
  delete std::exchange(mEffectManager, static_cast<CEffectManagerImpl*>(effects));
  ISoundManager* sound = nullptr;
  archive->ReadPointerOwned(&sound, &ownerRef);
  delete std::exchange(mSoundManager, static_cast<CSimSoundManager*>(sound));
  // Fixed in our engine implementation: the program that saved may have been without sound, as the replay viewer's
  // hidden copy is (`/nosound`). This game's view gets its sounds all the same.
  if (mSoundManager == nullptr && SimHasSounds()) {
    mSoundManager = new CSimSoundManager(this);
  }

  archive->Read(scfa::RTypeOf<CTaskStage>(), &mTaskStageA, ownerRef);
  archive->Read(scfa::RTypeOf<CTaskStage>(), &mDiskWatcherTaskStage, ownerRef);
  archive->Read(scfa::RTypeOf<CTaskStage>(), &mTaskStageB, ownerRef);
  SerVars(archive);
  archive->Read(scfa::RTypeOf<decltype(mShields)>(), &mShields, ownerRef);
  SerDirtyEnts(archive);
  archive->ReadBool(&mCheatsEnabled);
  archive->ReadBool(&mGameOver);

  EntityDB* entities = nullptr;
  archive->ReadPointerOwned(&entities, &ownerRef);
  delete std::exchange(mEntityDB, entities);

  LuaPlus::LuaObject globals = mLuaState->GetGlobals();
  ReadLuaTableEntriesFromArchive(archive, globals);

  // Added in our engine implementation (replay keyframes): after the entities, whose load
  // dirties these caches.
  if (gSimExactArchive.load(std::memory_order_relaxed)) {
    // Not reachable from the globals, and without it a table with holes reports a shorter length,
    // so `table.insert` writes over a live entry.
    ReadLuaTableEntriesFromArchive(archive, mLuaState->GetTableSizes());
    mPathTables->LoadExact(archive);
    mOGrid->mEntityOccupationManager.LoadBucketOrder(archive, *mEntityDB);
    // The entities' load rebuilt these bits differently from play: a prop's footprint is not
    // occupied again, and a release clears cells a neighbour also covers until something re-marks them.
    for (scfa::BitArray2D* const bits : {&mOGrid->terrainOccupation, &mOGrid->waterOccupation, &mOGrid->mOccupation}) {
      archive->ReadBytes(bits->ptr, static_cast<std::size_t>(bits->size) * sizeof(std::int32_t));
    }
    mOGrid->mFootprintFits.ForgetAll();
    // FAF's sim scripts set this at the start and after a load (SetupPathfinding, simInit.lua), and an exact load
    // runs no post-load Lua: without it a restored game's units take path nodes no farther than 50 cells ahead.
    archive->ReadFloat(&gNavigatorPersonalPosMaxDistance);
    if (SCFA_IsSimFixActive(EScfaSimFix::FlowFieldPathing)) {
      for (CArmyImpl* const army : mArmiesList) {
        FLOW_CacheFor(army->PathFinder).LoadExact(archive, *mPathTables);
      }
      NAV_LoadExact(archive);
    }
  }
#if SCFA_ARCH_64BIT
  else if (mOGrid != nullptr) {
    mOGrid->mEntityOccupationManager.RefreshUnits(); // sim_GridUnitCells
  }
#endif
}

/**
 * Writes active sim-console variables as `(name, lexical value)` string pairs
 * and terminates the lane with an empty string name sentinel.
 */
void Sim::SerVars(
  scfa::WriteArchive* archive
)
{
  if (!archive) {
    return;
  }

  const std::size_t simVarCount = mSimVars.size();
  for (std::size_t i = 0; i < simVarCount; ++i) {
    CSimConVarInstanceBase* const simVar = mSimVars[i];
    if (!simVar) {
      continue;
    }

    fa::string varName(simVar->mName ? simVar->mName : "");
    archive->WriteString(&varName);

    scfa::RRef valueRef{};
    simVar->GetValueRef(&valueRef);
    fa::string lexical = valueRef.GetLexical();
    archive->WriteString(&lexical);
  }

  fa::string endOfVars;
  archive->WriteString(&endOfVars);
}

/**
 * Load counterpart of SerVars(WriteArchive*): restores console-variable overrides.
 */
void Sim::SerVars(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  fa::string varName;
  archive->ReadString(&varName);
  while (!varName.empty()) {
    fa::string varValue;
    archive->ReadString(&varValue);

    // Only convars are saved, but the name comes from the file, which may name a command.
    CSimConVarBase* const conVar = dynamic_cast<CSimConVarBase*>(FindRegisteredSimConCommand(varName.c_str()));
    if (!conVar) {
      Logf("Mentioned an unknown console variable: %s", varName.c_str());
    } else {
      const std::size_t index = static_cast<std::size_t>(conVar->mIndex);
      if (mSimVars.size() <= index) {
        // Binary reserves to the global convar count in one shot (not index+1).
        mSimVars.resize(static_cast<std::size_t>(GetSimConVarIndexCounter()), nullptr);
      }

      CSimConVarInstanceBase* instance = mSimVars[index];
      if (!instance) {
        instance = conVar->CreateInstance();
        mSimVars[index] = instance;
      }

      scfa::RRef valueRef{};
      instance->GetValueRef(&valueRef);
      valueRef.SetLexical(varValue.c_str());
    }

    archive->ReadString(&varName);
  }
}

/**
 * Core Sim save-serialization routine used by Sim serializer callback.
 */
void Sim::SerializeSaveBody(
  scfa::WriteArchive* archive
)
{
  NAV_AheadEnd(); // sim_NavigatorsAhead: nothing else runs while the sim is written
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  scfa::RRef roots[9]{};
  CollectSimArchiveRoots(this, roots);
  for (const scfa::RRef& root : roots) {
    (void)archive->PreCreatedPtr(root);
  }

  (void)SCR_LuaDoString("ResetSyncTable()", mLuaState);
  SerMapData(archive);
  archive->WriteUInt(mCurTick);
  archive->WritePointer(mRngState, scfa::TrackedPointerState::Owned, ownerRef);
  archive->WritePointer(mPhysConstants, scfa::TrackedPointerState::Owned, ownerRef);
  archive->Write(scfa::RTypeOf<COGrid>(), mOGrid, ownerRef);
  archive->WritePointer(static_cast<IAiFormationDB*>(mFormationDB), scfa::TrackedPointerState::Owned, ownerRef);
  archive->WritePointer(static_cast<ISimResources*>(mSimResources.get()), scfa::TrackedPointerState::Shared, ownerRef);
  SerArmies(archive);
  archive->WritePointer(mCommandDB, scfa::TrackedPointerState::Owned, ownerRef);
  archive->WriteUInt(mNextCommandSerial);
  archive->WritePointer(mDecalBuffer, scfa::TrackedPointerState::Owned, ownerRef);
  archive->WritePointer(static_cast<IEffectManager*>(mEffectManager), scfa::TrackedPointerState::Owned, ownerRef);
  archive->WritePointer(static_cast<ISoundManager*>(mSoundManager), scfa::TrackedPointerState::Owned, ownerRef);

  archive->Write(scfa::RTypeOf<CTaskStage>(), &mTaskStageA, ownerRef);
  archive->Write(scfa::RTypeOf<CTaskStage>(), &mDiskWatcherTaskStage, ownerRef);
  archive->Write(scfa::RTypeOf<CTaskStage>(), &mTaskStageB, ownerRef);
  SerVars(archive);
  archive->Write(scfa::RTypeOf<decltype(mShields)>(), &mShields, ownerRef);
  SerDirtyEnts(archive);
  archive->WriteBool(mCheatsEnabled);
  archive->WriteBool(mGameOver);
  archive->WritePointer(mEntityDB, scfa::TrackedPointerState::Owned, ownerRef);

  LuaPlus::LuaObject globals = mLuaState->GetGlobals();
  (void)func_ArchiveWriteLuaObj(archive, &globals);

  // Added in our engine implementation (replay keyframes): see
  // SerializeLoadBody.
  if (gSimExactArchive.load(std::memory_order_relaxed)) {
    LuaPlus::LuaObject tableSizes = mLuaState->GetTableSizes();
    (void)func_ArchiveWriteLuaObj(archive, &tableSizes);
    mPathTables->SaveExact(archive);
    mOGrid->mEntityOccupationManager.SaveBucketOrder(archive, *mEntityDB);
    for (scfa::BitArray2D* const bits : {&mOGrid->terrainOccupation, &mOGrid->waterOccupation, &mOGrid->mOccupation}) {
      archive->WriteBytes(bits->ptr, static_cast<std::size_t>(bits->size) * sizeof(std::int32_t));
    }
    archive->WriteFloat(gNavigatorPersonalPosMaxDistance);
    if (SCFA_IsSimFixActive(EScfaSimFix::FlowFieldPathing)) {
      for (CArmyImpl* const army : mArmiesList) {
        FLOW_CacheFor(army->PathFinder).SaveExact(archive);
      }
      NAV_SaveExact(archive);
    }
  }
}

/**
 * Load-game initialization pass. Deserializes this Sim from the saved archive, refreshes heightfield bounds, re-arms
 * every loaded unit's intel handles and re-binds each loaded prop into the entity DB bounded-prop queue.
 */
void Sim::Load(
  LaunchInfoLoad* const loadInfo
)
{
  scfa::ReadArchive* const archive = loadInfo->mReadArchive;

  // Added in our engine implementation (.plans/water-levels/PLAN.md): the water bodies, as Setup
  // builds them for a new game, from the map's own terrain before a keyframe's flattened rects or
  // the save change it, so a client loading a game fills them exactly as the others did at its
  // start. Only a session with them on, for a scenario that names them, parses it here.
  if (
    SCFA_IsSimFixActive(EScfaSimFix::WaterBodies) &&
    std::string_view(loadInfo->mScenarioInfo.c_str(), loadInfo->mScenarioInfo.size()).contains("WaterBodies")
  ) {
    LuaPlus::LuaObject scenarioInfo{};
    (void)SCR_FromString(&scenarioInfo, loadInfo->mScenarioInfo, mLuaState);
    mMapData->InstallWaterBodies(scenarioInfo);
  }

  // Added in our engine implementation (replay keyframes): the archive keeps only the rects of
  // flattened terrain, and the beat count goes on from the recorded game's. The driver's opening
  // sync publishes the beat before the keyframe's again, and SIM_FinishKeyframeRestore puts back
  // what that sync changes.
  const SSimKeyframeHeader* const keyframe = SIM_KeyframeRestore();
  if (keyframe != nullptr) {
    CHeightField* const stamped = mMapData->mHeightField.get();
    for (const SSimFlatten& flatten : keyframe->flattens) {
      const scfa::Rect2i rect{flatten.x0, flatten.z0, flatten.x1, flatten.z1};
      stamped->SetElevationRect(rect, &flatten.elevation);
    }
    mCurBeat = keyframe->beat - 1u;
    // No collection until SIM_FinishKeyframeRestore: what the load leaves unreachable has to stay,
    // as it did in the game until its next collection.
    mLuaState->m_state->l_G->GCthreshold = 0xFFFFFFFFu;
  }

  // Deserialize this Sim instance from the saved archive. A failure is logged,
  // the archive section is closed as aborted, and the std::exception rethrown.
  scfa::RRef ownerRef{};
  try {
    if (!Sim::sType) {
      Sim::sType = scfa::LookupRType(typeid(Sim));
    }
    archive->Read(Sim::sType, this, ownerRef);
  } catch (const std::exception& error) {
    scfa::Warnf("Error opening saved game: %s", error.what());
    loadInfo->mReadArchive->EndSection(true);
    throw;
  }
  loadInfo->mReadArchive->EndSection(false);

  // Added in our engine implementation: new Lua objects take their class's metatable from the loaded
  // `__factory_objects`, numbered in the order the writing exe built its factories, which isn't this engine's (see
  // RebindLoadedFactoryObjects).
  if (const std::size_t rebound = CScrLuaObjectFactory::RebindLoadedFactoryObjects(mLuaState); rebound != 0) {
    scfa::Logf("Saved game: %zu Lua class tables numbered by another build, matched by name", rebound);
  }

  // Refresh the heightfield bounds to the full grid.
  {
    CHeightField* const heightField = mMapData->mHeightField.get();
    const scfa::Rect2i fullBounds{0, 0, 0x7FFFFFFF, 0x7FFFFFFF};
    heightField->UpdateBounds(fullBounds);
  }

  // Walk every loaded entity: re-arm its intel handles (AddViz) and re-bind any
  // prop entity into the entity DB bounded-prop priority queue.
  for (const auto& [entityId, entity] : mEntityDB->mAllUnits) {
    (void)entityId;
    if (!entity) {
      continue;
    }

    if (CIntel* const intel = entity->mIntelManager; intel != nullptr) {
      for (const IntelHandle& handle : intel->mIntelHandles) {
        if (handle) {
          handle->AddViz();
        }
      }
    }

    if (Prop* const prop = entity->IsProp(); prop != nullptr && prop->mHandleIndex != -1) {
      prop->mHandleIndex = mEntityDB->AddBoundedProp(prop);
    }
  }

  // Added in our engine implementation (replay keyframes): the rest tells a new session about
  // the loaded game, and OnPostLoad changes the sim while doing so (lua/SimPingGroup.lua forks
  // a thread). A keyframe has to continue the game as it was. What the session's start built is
  // garbage now; it goes here, or the first real collection would take it off the keyframe's
  // counters.
  if (keyframe != nullptr) {
    SIM_ResolveKeyframeFormationPointers();
    lua_collectkeepingweaktables(mLuaState->m_state);
    mLuaState->m_state->l_G->GCthreshold = 0xFFFFFFFFu;
    return;
  }

  // Re-sync the playable rectangle through /lua/SimSync.lua::SyncPlayableRect.
  // Only the call is guarded (runtime_error, try state 8).
  {
    const LuaPlus::LuaObject simSyncModule = SCR_Import(mLuaState, "/lua/SimSync.lua");
    const LuaPlus::LuaFunction<> syncPlayableRect(simSyncModule["SyncPlayableRect"]);
    try {
      const scfa::Rect2i playableRect = mMapData->mPlayableRect;
      const LuaPlus::LuaObject rectObject = SCR_ToLua<scfa::Rect2<int>>(mLuaState, playableRect);
      syncPlayableRect.Call_Object(rectObject);
    } catch (const fa::runtime_error& error) {
      scfa::Warnf("Error calling SyncPlayableRect in /lua/SimSync.lua: %s", error.what());
    }
  }

  // Fire the OnPostLoad Lua callback; lookup and call are guarded
  // (std::exception, try states 10..14).
  try {
    const LuaPlus::LuaFunction<> onPostLoad(mLuaState->GetGlobal("OnPostLoad"));
    onPostLoad.Call();
  } catch (const std::exception& error) {
    scfa::Warnf("OnPostLoad() choked: %s", error.what());
  }
}

/**
 * Checks NIS-state save gate through `/lua/cinematics.lua::IsOpEnded`,
 * then writes this `Sim` object to the supplied archive.
 */
bool Sim::SaveRefusedNow()
{
  try {
    const LuaPlus::LuaObject cinematics = SCR_Import(mLuaState, "/lua/cinematics.lua");
    const LuaPlus::LuaFunction<bool> isOpEnded{cinematics["IsOpEnded"]};
    return isOpEnded.Call_x_Bool();
  } catch (...) {
    return false;
  }
}

void Sim::SaveState(
  scfa::WriteArchive* const archive
)
{
  // No handler here: a script error, or a module without IsOpEnded (the
  // LuaFunction constructor raises that), reaches the caller like the throw.
  const LuaPlus::LuaObject cinematics = SCR_Import(mLuaState, "/lua/cinematics.lua");
  const LuaPlus::LuaFunction<bool> isOpEnded{cinematics["IsOpEnded"]};
  if (isOpEnded.Call_x_Bool()) {
    throw std::runtime_error("Tried to Save in NIS mode");
  }

  scfa::RRef ownerRef{};
  if (!Sim::sType) {
    Sim::sType = scfa::LookupRType(typeid(Sim));
  }

  // Added in our engine implementation (issue #1415): writing changes nothing in the simulation, as the script above
  // may, so the game can go on without the file.
  const scfa::MayBeRefused without(scfa::RefusableRequest::SavedGame);
  archive->Write(Sim::sType, this, ownerRef);
  archive->EndSection(false);
}
