// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/MotionPrepass.h"
#include "moho/unit/core/TargetGathers.h"
#include "moho/path/PathAhead.h"
#include "moho/ai/NavigatorsAhead.h"
#include "moho/ai/ReconTickAhead.h"
#include "moho/sim/SimPrivate2.h"
#include "moho/sim/SimEditorHook.h"
#include "moho/sim/SimStateVote.h"
#include "legacy/math/X87Math.h"
#include "platform/NanSign.h"
#include "lua/LuaGcEventLog.h"
#include "lua/LuaGcSweepAfter.h"
#include "moho/sim/SimBeatTimes.h"
#include "moho/particles/MovementDust.h"
#include "moho/sim/SyncWalkChunks.h"
#include <vector>
#include <algorithm>
#include <span>
#include <functional>
#include "moho/sim/CIntelGrid.h"
#include <mutex>
#include <chrono>
#include "moho/core/PartSlab.h"
#include "moho/render/environment/EnvironmentLua.h"
#include "moho/render/lights/SimLights.h"
#include "moho/unit/UnitTickAhead.h"

namespace moho
{
  bool sim_DirtyWalkPrefetch = true;
  TConVar<bool> gTConVar_sim_DirtyWalkPrefetch(
    "sim_DirtyWalkPrefetch",
    "The walks over the dirty entities (coordinates, sync, resource counters, threat map) ask for the next entities' "
    "lines while the current one is handled (same walks, same sim, same packet).",
    &sim_DirtyWalkPrefetch
  );

  bool sim_LogfGate = true;
  TConVar<bool> gTConVar_sim_LogfGate(
    "sim_LogfGate",
    "Sim::Logf skips its variadic call when neither the /synclog file nor a recording desync recorder wants the "
    "text (same log, same sim).",
    &sim_LogfGate
  );
  TConVar<bool> gTConVar_sim_SseIntRounding(
    "sim_SseIntRounding",
    "x86/x64: float-to-int rounding, floor and ceil (map cells, grid positions, tick counts) convert with SSE instead "
    "of an x87 routine and a libm call (the same value for every float).",
    &fa::gSseIntRounding
  );
  TConVar<bool> gTConVar_sim_FmaMath(
    "sim_FmaMath",
    "x64 processors with FMA: sine, cosine, arctangent, power, logarithm and remainder come from the software x87's "
    "fast paths instead of the x87 unit's instructions (an Intel x87 unit's bits, in a fraction of the time).",
    &fa::gFmaMath.wanted
  );
  TConVar<bool> gTConVar_sim_KnownMathAnswers(
    "sim_KnownMathAnswers",
    "An angle plus an offset, the difference of two angles, the scaled logarithm of a quotient and the remainder "
    "answer a zero angle, equal operands and a dividend below its divisor by the x87 instruction's rule, in front of "
    "the x87 unit or its software (the same bits).",
    &fa::gKnownMathAnswers
  );
#if SCFA_X87_KERNELS // sim_SseBoxRadius
  TConVar<bool> gTConVar_sim_SseBoxRadius(
    "sim_SseBoxRadius",
    "x64: the collision of two boxes projects them on four axes at once in SSE arithmetic instead of one axis in "
    "each call of the x87 unit (the same bits for every box).",
    &fa::gSseBoxRadius
  );
#endif

  bool sim_ParallelIntel = true;
  TConVar<bool> gTConVar_sim_ParallelIntel(
    "sim_ParallelIntel",
    "With sim_ParallelCoords: each moved entity's intel refresh runs on the sim workers with its own half, its grid "
    "writes are held and then made one grid per worker next to the relinks (same grids: the writes are additions).",
    &sim_ParallelIntel
  );
} // namespace moho

namespace
{

  /**
   * sim_ReconOverlap: the light refreshes still running next to the heavy ReconTick.
   */
  struct SReconOverlap
  {
    Sim* mSim = nullptr;
    std::size_t mEnd = 0;                                     // armies [0, mEnd) are being refreshed
    std::span<const CAiReconDBImpl::SRefreshTarget> mTargets; // those armies, when refreshed blip by blip
    std::size_t mAheadParts = 0;                              // the job's first parts: sim_ReconTickAhead
    std::size_t mRefreshParts = 0;                            // the job's parts that refresh: blip chunks or armies
    bool mPending = false;
    std::uint64_t mStarted = 0;
    std::uint64_t mEndedEarly = 0;
  } sReconOverlap;
} // namespace

namespace
{
  /**
   * Placeholder owner id stamped into a freshly appended extra-data record
   * before the unit fills it in; the engine-wide "no entity" EntId marker.
   */
  constexpr EntId kUnsetExtraUnitDataOwnerId = static_cast<EntId>(0xF0000000u);

  /**
   * Updates one MD5 context with a nullable C-string lane, hashing either the source text including terminator or the
   * literal `"<NULL>"` fallback.
   */
  template <class TChecksumSink>
  void UpdateChecksumWithNullableCString(
    TChecksumSink& context,
    const char* const text
  )
  {
    if (text != nullptr) {
      context.Update(text, std::strlen(text) + 1u);
    } else {
      context.Update("<NULL>", 6u);
    }
  }
  bool IsDebugWindowEnabled()
  {
    return moho::SCR_IsDebugWindowActive();
  }

  lua_Hook GetDebugLuaHook()
  {
    return &moho::DebugLuaHook;
  }

  void RulesUpdateLuaState(
    RRuleGameRules* rules,
    LuaPlus::LuaState* luaState
  )
  {
    if (!rules) {
      return;
    }

    rules->UpdateLuaState(luaState);
  }

  void TickTaskStage(
    CTaskStage* stage
  )
  {
    if (!stage) {
      return;
    }

    stage->UserFrame();
  }

  void UpdatePaths(
    PathTables* pathTables,
    const int budget
  )
  {
    if (!pathTables) {
      return;
    }

    int pathBudget = budget;
    pathTables->UpdateBackground(&pathBudget);
  }

  void TickEffectManager(
    CEffectManagerImpl* effectManager
  )
  {
    if (!effectManager) {
      return;
    }

    effectManager->Tick();
  }

  void PurgeDestroyedEffects(
    CEffectManagerImpl* effectManager
  )
  {
    if (!effectManager) {
      return;
    }

    effectManager->PurgeDestroyedEffects();
  }

  void UpdateFormationDb(
    CAiFormationDBImpl* formationDb
  )
  {
    if (!formationDb) {
      return;
    }

    formationDb->Update();
  }

  /**
   * sim_ParallelIntel: while it lives, the intel grids this thread writes to hold the writes back in `writes`.
   */
  struct SDeferIntelScope
  {
    explicit SDeferIntelScope(
      std::vector<CIntelGrid::SDeferredWrite>* const writes
    ) noexcept
    {
      CIntelGrid::DeferWrites(writes);
    }
    ~SDeferIntelScope()
    {
      CIntelGrid::DeferWrites(nullptr);
    }
  };

  /**
   * sim_ParallelIntel: starts making the held grid writes of `chunks` on the workers, one group per grid (groups share
   * no cells, and a grid's writes are additions and set bits). True when `FinishAsync` is due.
   */
  bool StartHeldIntelWrites(
    const std::vector<std::vector<CIntelGrid::SDeferredWrite>>& chunks
  )
  {
    static std::vector<CIntelGrid::SDeferredWrite> sWrites;
    static std::vector<std::size_t> sGroupStarts;
    sWrites.clear();
    for (const std::vector<CIntelGrid::SDeferredWrite>& chunk : chunks) {
      sWrites.insert(sWrites.end(), chunk.begin(), chunk.end());
    }
    std::stable_sort(
      sWrites.begin(), sWrites.end(), [](const CIntelGrid::SDeferredWrite& a, const CIntelGrid::SDeferredWrite& b) {
      return std::less<const CIntelGrid*>{}(a.mGrid, b.mGrid);
    }
    );
    sGroupStarts.clear();
    for (std::size_t index = 0; index < sWrites.size(); ++index) {
      if (index == 0u || sWrites[index].mGrid != sWrites[index - 1u].mGrid) {
        sGroupStarts.push_back(index);
      }
    }
    sGroupStarts.push_back(sWrites.size());
    if (sGroupStarts.size() <= 1u) {
      return false;
    }
    return CSimWorkerPool::Get().StartAsync(
      sGroupStarts.size() - 1u, 1u, [](void*, const std::size_t begin, const std::size_t end) {
      for (std::size_t group = begin; group < end; ++group) {
        for (std::size_t index = sGroupStarts[group]; index < sGroupStarts[group + 1u]; ++index) {
          CIntelGrid::ApplyDeferred(sWrites[index]);
        }
      }
    }, nullptr
    );
  }

#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (`sim_DirtyEntityOrder`): the coordinate pass over the array beside the dirty
   * list. The jobs take ranges of it; this thread only makes the grid relinks they held back, in list order.
   */
  bool AdvanceCoordsInOrder(
    Sim& sim
  )
  {
    constexpr std::size_t kMinParallelEntities = 256u;
    constexpr std::size_t kGrain = 64u;
    constexpr std::size_t kAhead = 4u;
    if (sim_SyncWalkCheck) {
      CheckDirtyOrder(sim, "the array differs from the list before the coordinate pass");
    }
    const std::span<Entity* const> entities = sim.mDirtyOrder.Compact();
    const bool prefetch = sim_DirtyWalkPrefetch;
    if (entities.size() < kMinParallelEntities || !sim_ParallelCoords || !CSimWorkerPool::ParallelEnabled()) {
      for (std::size_t index = 0; index < entities.size(); ++index) {
        if (prefetch && index + kAhead < entities.size()) {
          entities[index + kAhead]->PrefetchCoords();
        }
        entities[index]->mDirtyPlace = static_cast<std::uint32_t>(index + 1u);
        AdvanceCoords(entities[index]);
      }
      return true;
    }

    // Each chunk packs the relinks it holds back at the start of its own range.
    static std::vector<CollisionShapeBase::DeferredRelink> sRelinks;
    static std::vector<std::uint32_t> sRelinkCounts;
    static std::vector<std::vector<CIntelGrid::SDeferredWrite>> sIntelWrites;
    const std::size_t chunkCount = (entities.size() + kGrain - 1u) / kGrain;
    if (sRelinks.size() < entities.size()) {
      sRelinks.resize(entities.size());
    }
    if (sRelinkCounts.size() < chunkCount) {
      sRelinkCounts.resize(chunkCount);
    }
    const bool intelOnWorkers = sim_ParallelIntel;
    if (intelOnWorkers) {
      if (sIntelWrites.size() < chunkCount) {
        sIntelWrites.resize(chunkCount);
      }
      for (std::vector<CIntelGrid::SDeferredWrite>& chunk : sIntelWrites) {
        chunk.clear();
      }
    }
    ++gUnitPlacesVersion; // as AdvanceCoords for each of them
    CSimWorkerPool::Get().ParallelFor(
      entities.size(), kGrain, [entities, prefetch, intelOnWorkers](const std::size_t begin, const std::size_t end) {
      const SDeferIntelScope defer(intelOnWorkers ? &sIntelWrites[begin / kGrain] : nullptr);
      std::size_t relinks = begin;
      for (std::size_t index = begin; index < end; ++index) {
        if (prefetch && index + kAhead < end) {
          entities[index + kAhead]->PrefetchCoords();
        }
        Entity& entity = *entities[index];
        if (const auto place = static_cast<std::uint32_t>(index + 1u); entity.mDirtyPlace != place) {
          entity.mDirtyPlace = place;
        }
        CollisionShapeBase::DeferredRelink relink;
        entity.AdvanceCoordsOwn(relink);
        if (relink.shape != nullptr) {
          sRelinks[relinks++] = relink;
        }
        if (intelOnWorkers) {
          entity.AdvanceCoordsIntel();
        }
      }
      sRelinkCounts[begin / kGrain] = static_cast<std::uint32_t>(relinks - begin);
    }
    );

    const bool asyncStarted = intelOnWorkers && StartHeldIntelWrites(sIntelWrites);
    for (std::size_t chunk = 0; chunk < chunkCount; ++chunk) {
      const CollisionShapeBase::DeferredRelink* const relinks = &sRelinks[chunk * kGrain];
      for (std::uint32_t index = 0; index < sRelinkCounts[chunk]; ++index) {
        CollisionShapeBase::ApplyDeferredRelink(relinks[index]);
      }
    }
    if (asyncStarted) {
      CSimWorkerPool::Get().FinishAsync();
    }
    if (!intelOnWorkers) {
      for (Entity* const entity : entities) {
        entity->AdvanceCoordsIntel();
      }
    }
    return true;
  }
#endif

  /**
   * Added in our engine implementation (`sim_ParallelCoords`): the coordinate pass over `mCoordEntities` with each
   * entity's own half (`Entity::AdvanceCoordsOwn`: transform copies, position history, collision primitive and bounds).
   */
  bool AdvanceCoordsParallel(
    Sim& sim
  )
  {
    constexpr std::size_t kMinParallelEntities = 256u;
    constexpr std::size_t kGrain = 64u;
#if SCFA_ARCH_64BIT
    if (sim_DirtyEntityOrder) {
      return AdvanceCoordsInOrder(sim);
    }
    if (sim.mDirtyOrder.MostlyGaps()) { // still kept, so that the switch may change in a game
      std::uint32_t place = 0u;
      for (Entity* const entity : sim.mDirtyOrder.Compact()) {
        entity->mDirtyPlace = ++place;
      }
    }
#endif
    if (!sim_ParallelCoords || !CSimWorkerPool::ParallelEnabled()) {
      return false;
    }

    static std::vector<Entity*> sEntities;
    static std::vector<CollisionShapeBase::DeferredRelink> sRelinks;
    sEntities.clear();
    for (auto* entity : sim.mCoordEntities.owners()) {
      sEntities.push_back(entity);
    }
    constexpr std::size_t kAhead = 4u; // sim_DirtyWalkPrefetch
    const bool prefetch = sim_DirtyWalkPrefetch;
    if (sEntities.size() < kMinParallelEntities) {
      for (std::size_t index = 0; index < sEntities.size(); ++index) {
        if (prefetch && index + kAhead < sEntities.size() && sEntities[index + kAhead] != nullptr) {
          sEntities[index + kAhead]->PrefetchCoords();
        }
        AdvanceCoords(sEntities[index]);
      }
      return true;
    }

    sRelinks.resize(sEntities.size());
    // sim_ParallelIntel: the grid writes each chunk's intel refreshes held back.
    static std::vector<std::vector<CIntelGrid::SDeferredWrite>> sIntelWrites;
    const bool intelOnWorkers = sim_ParallelIntel;
    if (intelOnWorkers) {
      const std::size_t chunkCount = (sEntities.size() + kGrain - 1u) / kGrain;
      if (sIntelWrites.size() < chunkCount) {
        sIntelWrites.resize(chunkCount);
      }
      // Every list, also those past this pass's chunks: the merge below reads them all.
      for (std::vector<CIntelGrid::SDeferredWrite>& chunk : sIntelWrites) {
        chunk.clear();
      }
    }
    ++gUnitPlacesVersion; // as AdvanceCoords for each of them
    CSimWorkerPool::Get().ParallelFor(
      sEntities.size(), kGrain, [prefetch, intelOnWorkers](const std::size_t begin, const std::size_t end) {
      const SDeferIntelScope defer(intelOnWorkers ? &sIntelWrites[begin / kGrain] : nullptr);
      for (std::size_t index = begin; index < end; ++index) {
        if (prefetch && index + kAhead < end && sEntities[index + kAhead] != nullptr) {
          sEntities[index + kAhead]->PrefetchCoords();
        }
        if (sEntities[index] != nullptr) {
          sEntities[index]->AdvanceCoordsOwn(sRelinks[index]);
          if (intelOnWorkers) {
            sEntities[index]->AdvanceCoordsIntel();
          }
        }
      }
    }
    );

    // Made on the workers while this thread relinks.
    const bool asyncStarted = intelOnWorkers && StartHeldIntelWrites(sIntelWrites);
    for (std::size_t index = 0; index < sEntities.size(); ++index) {
      if (sEntities[index] != nullptr) {
        sEntities[index]->AdvanceCoordsShared(sRelinks[index], !intelOnWorkers);
      }
    }
    if (asyncStarted) {
      CSimWorkerPool::Get().FinishAsync();
    }
    return true;
  }

  /**
   * Added in our engine implementation (`sim_ParallelUnitSyncRefresh`): `Unit::RefreshSyncBlock` for every unit the
   * sync walk is about to reach, on the sim workers, before the walk.
   */
  bool RefreshUnitSyncBlocksParallel(
    std::vector<Unit*>& units
  )
  {
    constexpr std::size_t kMinParallelUnits = 128u;
    constexpr std::size_t kGrain = 32u;
    if (units.size() < kMinParallelUnits) {
      return false; // the walk refreshes them as it goes
    }
    // The pose handles each refresh replaces, dropped below on this thread in unit order.
    struct SReleasedPoses
    {
      std::shared_ptr<CAniPose> mPose;
      std::shared_ptr<CAniPose> mPriorPose;
    };
    static std::vector<SReleasedPoses> sReleased;
    if (sReleased.size() < units.size()) {
      sReleased.resize(units.size());
    }
    CSimWorkerPool::Get().ParallelFor(units.size(), kGrain, [&units](const std::size_t begin, const std::size_t end) {
      for (std::size_t index = begin; index < end; ++index) {
        units[index]->RefreshSyncBlock(&sReleased[index].mPose, &sReleased[index].mPriorPose);
      }
    });
    for (std::size_t index = 0; index < units.size(); ++index) {
      sReleased[index].mPose.reset();
      sReleased[index].mPriorPose.reset();
    }
    return true;
  }

  /**
   * One entity of the sync walk, in walk order (sim_ParallelSyncWalk).
   */
  struct SSyncWalkItem
  {
    Entity* mEntity = nullptr;
    Unit* mUnit = nullptr;
    ReconBlip* mBlip = nullptr;
    SSyncWalkResult mResult;
  };
  std::vector<SSyncWalkItem> sSyncWalk;
#if SCFA_ARCH_64BIT
  std::size_t sLastHotUpdates = 0;       // sim_SyncUnitDelta: short records in the last packet
  std::size_t sLastEntityHotUpdates = 0; // sim_SyncEntityDelta: short entity records in the last packet
#endif

  /**
   * Added in our engine implementation (`sim_ParallelSyncWalk`): fills `sSyncWalk` with the entities the sync walk will
   * reach, the units' and hidden blips' own part of it done on the workers.
   */
  void PrepareSyncWalkParallel()
  {
    constexpr std::size_t kGrain = 64u;
    CSimWorkerPool::Get().ParallelFor(sSyncWalk.size(), kGrain, [](const std::size_t begin, const std::size_t end) {
      for (std::size_t index = begin; index < end; ++index) {
        SSyncWalkItem& item = sSyncWalk[index];
        if (item.mUnit != nullptr) {
          item.mUnit->PrepareSyncWalk(item.mResult);
        } else if (item.mBlip != nullptr) {
          item.mBlip->PrepareSyncWalk(item.mResult);
        }
      }
    });
  }

  void CleanupDecals(
    CDecalBuffer* decalBuffer
  )
  {
    if (decalBuffer) {
      decalBuffer->CleanupTick();
    }
  }

  void TickDebugOverlay(
    RDebugOverlay* overlay,
    Sim* sim
  )
  {
    if (!overlay || !sim) {
      return;
    }
    overlay->Tick(sim);
  }
  void AppendLegacyStringToStd(
    std::string& out,
    const fa::string& value
  )
  {
    out.append(value.c_str(), value.size());
  }

  /**
   * Publishes how many entities the beat's sync walk visited. The stat handle is looked up once and cached in a file
   * static, released to zero on first acquisition, and the count is then stored through `StatItem::SetInt`.
   */
  void StoreSyncEntityCountStat(
    const std::int32_t syncedEntityCount
  )
  {
    static moho::StatItem* sEngineStatSyncEntityCount = nullptr;
    if (sEngineStatSyncEntityCount == nullptr) {
      if (moho::EngineStats* const stats = moho::GetEngineStats(); stats != nullptr) {
        sEngineStatSyncEntityCount = stats->GetItem2("Sync_Entity_Count");
        if (sEngineStatSyncEntityCount != nullptr) {
          (void)sEngineStatSyncEntityCount->Release(0);
        }
      }
    }

    if (sEngineStatSyncEntityCount != nullptr) {
      (void)sEngineStatSyncEntityCount->SetInt(&syncedEntityCount);
    }
  }
} // namespace

namespace
{
  /**
   * sim_DirtyWalkPrefetch: a linked list is read one link at a time, so the next entity's link and its first line
   * (the type table the calls go through) are fetched while this one is synced, not one after the other.
   */
  template <class TIterator>
  void PrefetchDirtyEntity(
    const TIterator& next,
    const TIterator& end
  ) noexcept
  {
    if (moho::sim_DirtyWalkPrefetch && next != end) {
      __builtin_prefetch(next.pos);
      __builtin_prefetch(*next);
    }
  }
} // namespace

/**
 * Produces one sync packet from current Sim state and requested filter values.
 */
void Sim::Sync(
  const SSyncFilter& filter,
  SSyncData*& outSyncData
)
{
  // The focus army is compared BEFORE the incoming filter is adopted -
  // the old value is read off `mSyncfilter` and the new one off the argument,
  // then the `SSyncFilter` copy overwrites it.
  // Copying first would make the two always equal and the flag permanently
  // false.
  const std::int32_t previousFocusArmy = mSyncFilter.focusArmy;
  mSyncFilter.CopyFrom(filter);
  const bool focusArmyChanged = previousFocusArmy != filter.focusArmy;

  if (focusArmyChanged) {
    // Lua is told about the switch with 1-based army indices, except that "no
    // focus army" stays -1 rather than becoming 0.
    const auto toLuaArmyIndex = [](const std::int32_t index) {
      return index == -1 ? -1 : index + 1;
    };
    // A script failure, or a missing global (LuaFunction's own "call" type
    // error), is logged rather than propagated.
    try {
      const LuaPlus::LuaFunction<> noteFocusArmyChanged(mLuaState->GetGlobal("NoteFocusArmyChanged"));
      noteFocusArmyChanged.Call_Int2(toLuaArmyIndex(filter.focusArmy), toLuaArmyIndex(previousFocusArmy));
    } catch (const std::exception& error) {
      scfa::Warnf("NoteFocusArmyChanged() threw:\n%s", error.what());
    }
  }

  delete outSyncData;
  outSyncData = new SSyncData{};
  outSyncData->ReserveSizes(mSyncSizes);
  // The four scalars the client reads its clocks off. Without `mCurTick` the
  // session's `mGameTick` never moves, which is what froze the game clock.
  outSyncData->mCurBeat = static_cast<int32_t>(mCurBeat);
  outSyncData->mCurTick = static_cast<int32_t>(mCurTick);
  outSyncData->mAdvanced = mAdvancedThisTick;
  outSyncData->mFocusArmy = mSyncFilter.focusArmy;

  // The camera-follow records the beat accumulated are handed to the packet by
  // SWAPPING the two vectors, not by copying: the sim comes back owning
  // whatever storage the previous packet had, which is how the lane re-uses its
  // allocation every beat.
  //
  // `CWldSession::DoBeat` already replays the packet side through
  // `CameraImpl::CameraFollow`, so until now it replayed an always-empty lane.
  // The particle buffer is *handed over*, not shared: the packet takes the
  // pointer and the sim is left with none, so the next beat starts a fresh
  // buffer.
  // Added in our engine implementation (`ren_MovementDust`): with an army in focus another army's unit is drawn as its
  // marker in that army's intel, under the marker's own id.
  if (
    const std::int32_t focus = mSyncFilter.focusArmy; mParticleBuffer != nullptr &&
    !mParticleBuffer->mGroundAttachments.empty() && focus >= 0 && static_cast<std::size_t>(focus) < mArmiesList.size()
  ) {
    movementdust::NameAsDrawn(mParticleBuffer->mGroundAttachments, [this, focus](const std::int32_t id) {
      Entity* const entity = mEntityDB->FindEntityById(static_cast<std::uint32_t>(id));
      Unit* const unit = entity != nullptr ? entity->IsUnit() : nullptr;
      if (unit == nullptr || unit->ArmyRef == nullptr) {
        return -1;
      }
      if (unit->ArmyRef->mConstDat.mArmyIndex == focus) {
        return id;
      }
      CAiReconDBImpl* const intel = mArmiesList[static_cast<std::size_t>(focus)]->GetReconDB();
      const ReconBlip* const marker = intel != nullptr ? intel->ReconGetBlip(unit) : nullptr;
      return marker != nullptr ? static_cast<std::int32_t>(marker->id_) : -1;
    });
  }
  outSyncData->mParticleBuffer = mParticleBuffer;
  mParticleBuffer.reset();

  // The decal buffer publishes both of its lanes in one call -- visible decals
  // into `mAddDecals`, pending hide ids into `mRemoveDecals` -- by swapping,
  // same as the lanes below.
  if (mDecalBuffer != nullptr) {
    mDecalBuffer->SwapVectors(&outSyncData->mAddDecals, &outSyncData->mRemoveDecals);
  }

  // The camera-shake requests the beat accumulated, swapped over like the lanes
  // below.
  mSyncCamShake.swap(outSyncData->mCamShakeParams);

  // The map rectangles flattened this beat. `FlattenMapRect` pushes each
  // clamped rect into this vector and into `mLoadedMapRects`, and only this one
  // is drained -- the loaded run is the cumulative record that stays.
  mCachedMapRects.swap(outSyncData->mPlayableRectUpdates);

  // `Sim::Printf` appends into the sim side every time sim script writes a
  // line, and nothing was carrying them across.
  mPrintField.swap(outSyncData->mPrintField);

  // The two debug canvases, published by shared ownership rather than swapped.
  // `GetDebugCanvas` returns `mDebugCanvas1`, the canvas sim script draws into;
  // `AdvanceBeat` rolls it into `mDebugCanvas2` and clears slot 1, so slot 2
  // holds the finished beat.
  outSyncData->mTickDebugCanvas = mDebugCanvas2;
  outSyncData->mBeatDebugCanvas = mDebugCanvas1;

  mSyncSerializeGroup0.swap(outSyncData->mFollowCameras);

  // The same swap idiom for the per-beat extra-unit-data records.
  // `CWldSession::DoBeat` copies the packet side
  // wholesale onto `CWldSession::mSyncExtraUnitData`, so this lane was being
  // copied every beat and had never been filled.
  mSyncSerializeGroup2.swap(outSyncData->mSyncExtraUnitData);

  // Both were blocked on the same duplicate-layout problem until SimDriver.h
  // took ownership of SUpgradeNotifyPair and SEntityPoseUpdateEntry: a
  // three-pointer swap is only well-formed between identical types.
  mAllyUpgradeNotifications.swap(outSyncData->mAllyUpgradeNotifications);
  mPendingPoseCopies.swap(outSyncData->mPoseUpdates);

  // Hand the beat's queued audio requests to the packet and reset the sim-side
  // queue back to its inline storage. Without this the packet's audio lane
  // stayed empty for every beat, so nothing the sim played ever reached
  // `CUserSoundManager::UpdateSoundRequests`.
  if (mSoundManager != nullptr) {
    mSoundManager->DrainRequests(outSyncData->mAudioRequests);
  }

  // The army roster is published exactly once, on the first sync.
  // `CWldSession::DoBeat` turns each entry into a `UserArmy` and files it by
  // army index, so until this runs the client's army run stays all-null and
  // anything reading it - `GetArmiesTable`, `IsObserver`, the score and
  // diplomacy panels - has nothing to read.
  if (!mDidSync) {
    const std::size_t armyCount = mArmiesList.size();
    outSyncData->mNewGrids.resize(armyCount);
    for (std::size_t armyIndex = 0; armyIndex < armyCount; ++armyIndex) {
      (void)mArmiesList[armyIndex]->CopyArmyConstantData(&outSyncData->mNewGrids[armyIndex]);
    }
    mDidSync = true;
  }

  // The variable half goes out every beat, positionally - the Nth record
  // belongs to the Nth army, which is how `DoBeat` reads it back.
  {
    const std::size_t armyCount = mArmiesList.size();
    outSyncData->mArmyUpdates.resize(armyCount);
    for (std::size_t armyIndex = 0; armyIndex < armyCount; ++armyIndex) {
      (void)mArmiesList[armyIndex]->CopyArmyVariableData(&outSyncData->mArmyUpdates[armyIndex]);
    }
  }

  // Publish every entity that needs it into the packet. This is what turns sim
  // entities into client-side ones at all: `Entity::Sync` calls `CreateInterface`
  // the first time it sees an entity whose interface is not yet created, and that is
  // the only producer of `mNewEntities` / `mNewUnits`. Without this walk the
  // packet's entity lanes are empty forever, so `CWldSession::DoBeat` never
  // constructs a `UserEntity`/`UserUnit`, `UserArmy::mAvatars` stays empty, and
  // `GetArmyAvatars` returns nothing.
  //
  // Two lanes, selected by whether the focus army just changed: changed -> every
  // unit in the DB is resynced, because visibility is computed against the focus
  // army and all of it just became stale; otherwise -> only the dirty run threaded
  // through the entities' dirty-list node.
  //
  // Both dispatch the same virtual, vtable slot 12, and both count into
  // `Sync_Entity_Count`. The incremental walk advances to the successor BEFORE
  // dispatching, because `Entity::Sync` unlinks the node it was reached through.
  std::int32_t syncedEntityCount = 0;
  // sim_ParallelSync: the walk leaves the allocation-free half of each unit-update copy to
  // workers, which finish it before anything else touches the packet.
  CUnitUpdateFills unitUpdateFills(outSyncData);
  bool walkPrepared = false;
  bool walkInChunks = false; // sim_SyncWalkChunks
  const bool withRecords = SYNC_WritesRecords();
#if SCFA_ARCH_64BIT
  {
    // sim_SyncUnitDelta: short unit records only for the game's own session, and not on a focus change, which
    // republishes every unit.
    // sim_SyncEntityDelta uses the same gate: the game's own session reads short entity records too.
    bool shortAllowed = withRecords && !SyncUnitDeltaBlocked() && !focusArmyChanged;
#if SCFA_SERVER_MODE
    {
      const std::lock_guard<std::mutex> deltaLock(sSyncObserverLock);
      shortAllowed = shortAllowed && sSyncObserver == nullptr;
    }
#endif
    const bool deltaAllowed = sim_SyncUnitDelta && shortAllowed;
    const bool entityDeltaAllowed = sim_SyncEntityDelta && shortAllowed;
    SetSyncUnitDeltaForPacket(deltaAllowed);
    SetSyncEntityDeltaForPacket(entityDeltaAllowed);
    // Room for as many short records as the last packet had (as `ReserveSizes` does for the whole ones), so the
    // list never grows by copying its records mid-walk.
    if (deltaAllowed && outSyncData != nullptr) {
      outSyncData->mUnitHotUpdates.reserve(sLastHotUpdates + sLastHotUpdates / 8u + 16u);
    }
    if (entityDeltaAllowed && outSyncData != nullptr) {
      outSyncData->mEntityHotUpdates.reserve(sLastEntityHotUpdates + sLastEntityHotUpdates / 8u + 16u);
    }
  }
#endif
#if SCFA_ARCH_64BIT // sim_SyncWalkChunks
  {
    bool chunksAllowed = withRecords && !focusArmyChanged && unitUpdateFills.Active();
#if SCFA_SERVER_MODE
    {
      const std::lock_guard<std::mutex> chunksLock(sSyncObserverLock); // an observer is told entity by entity
      chunksAllowed = chunksAllowed && sSyncObserver == nullptr;
    }
#endif
    walkInChunks = chunksAllowed && PrepareSyncChunks(*this);
  }
#endif
  if (withRecords && !walkInChunks && sim_ParallelUnitSyncRefresh && CSimWorkerPool::ParallelEnabled()) {
    static std::vector<Unit*> sSyncUnits;
    sSyncUnits.clear();
    sSyncWalk.clear();
    bool prepareWalk = sim_ParallelSyncWalk && sim_ParallelSync && !focusArmyChanged;
#if SCFA_SERVER_MODE
    {
      const std::lock_guard<std::mutex> walkLock(sSyncObserverLock);
      prepareWalk = prepareWalk && sSyncObserver == nullptr;
    }
#endif
    if (focusArmyChanged) {
      for (const auto& idAndEntity : mEntityDB->mAllUnits) {
        if (Entity* const entity = idAndEntity.second; entity != nullptr) {
          if (Unit* const unit = entity->IsUnit(); unit != nullptr) {
            sSyncUnits.push_back(unit);
          }
        }
      }
    } else {
      const auto dirtyList = mCoordEntities.owners();
      for (auto it = dirtyList.begin(); it != dirtyList.end();) {
        Entity* const entity = *it;
        ++it;
        PrefetchDirtyEntity(it, dirtyList.end());
        if (entity != nullptr) {
          Unit* const unit = entity->IsUnit();
          if (unit != nullptr) {
            sSyncUnits.push_back(unit);
          }
          if (prepareWalk) {
            sSyncWalk.push_back(SSyncWalkItem{entity, unit, unit == nullptr ? entity->IsReconBlip() : nullptr, {}});
          }
        }
      }
    }
    if (RefreshUnitSyncBlocksParallel(sSyncUnits) && prepareWalk) {
      PrepareSyncWalkParallel();
      walkPrepared = true;
    }
  }
#if SCFA_SERVER_MODE
  std::unique_lock<std::mutex> observerLock(sSyncObserverLock);
  CSyncObserver* const observer = sSyncObserver;
#endif
#if SCFA_ARCH_64BIT // sim_SkipUnreadSync
  if (!withRecords) {
    syncedEntityCount = SettleDirtyEntities(*this);
  } else
#endif
    if (focusArmyChanged) {
    // That also drains the dirty list for props, projectiles and script
    // entities; walking units only left those linked into the next beat, so a
    // replay viewer switching focus army changed the sim checksum.
    for (const auto& idAndEntity : mEntityDB->mAllUnits) {
      if (Entity* const entity = idAndEntity.second; entity != nullptr) {
#if SCFA_SERVER_MODE
        if (observer != nullptr) {
          observer->OnEntityWillSync(*entity);
        }
#endif
        entity->Sync(outSyncData);
        ++syncedEntityCount;
#if SCFA_SERVER_MODE
        if (observer != nullptr) {
          observer->OnEntitySynced(*entity);
        }
#endif
      }
    }
#if SCFA_ARCH_64BIT // sim_SyncWalkChunks
  } else if (walkInChunks) {
    syncedEntityCount = PlaceSyncChunks(*outSyncData, unitUpdateFills);
#endif
  } else if (walkPrepared) {
    // An entity publishes at most one record of each kind.
    outSyncData->mUnitUpdates.reserve(outSyncData->mUnitUpdates.size() + sSyncWalk.size());
    outSyncData->mEntityUpdates.reserve(outSyncData->mEntityUpdates.size() + sSyncWalk.size());
    for (const SSyncWalkItem& item : sSyncWalk) {
      switch (item.mResult.mKind) {
      case SSyncWalkResult::EKind::Nothing:
      case SSyncWalkResult::EKind::EntityOnly: // the walk in chunks only
        break;
      case SSyncWalkResult::EKind::Records:
#if SCFA_ARCH_64BIT
        if (item.mResult.mUnitHot) {
          if (item.mResult.mEntityHot) {
            // sim_SyncEntityDelta: both records short, written now (they are small).
            QueueEntityHotUpdate(
              outSyncData, item.mResult.mEntityId, *item.mResult.mEntityData, item.mResult.mRequestRefreshUI
            );
            QueueUnitHotUpdate(outSyncData, item.mResult.mEntityId, item.mUnit->VarDat());
            break;
          }
          // sim_SyncUnitDelta: the entity record as for a whole one, the short unit record now (it is small).
          if (QueueSyncWalkEntityRecord(outSyncData, item.mResult)) {
            if (SyncEntityDeltaForPacket()) {
              item.mEntity->mEntityColdSent = 1u;
              CheckSyncEntityDelta(item.mResult.mEntityId, *item.mResult.mEntityData, true);
            }
            QueueUnitHotUpdate(outSyncData, item.mResult.mEntityId, item.mUnit->VarDat());
            break;
          }
          item.mUnit->mVarDat.mRequestRefreshUI = item.mResult.mRequestRefreshUI; // no room: as without the workers
          item.mEntity->Sync(outSyncData);
          break;
        }
        if (SyncUnitDeltaForPacket()) {
          item.mUnit->mSyncColdSent = 1u;
          CheckSyncUnitDelta(item.mResult.mEntityId, *item.mResult.mUnitData, true);
        }
#endif
        if (QueueSyncWalkRecords(outSyncData, item.mResult)) {
#if SCFA_ARCH_64BIT // sim_SyncEntityDelta
          if (SyncEntityDeltaForPacket()) {
            item.mEntity->mEntityColdSent = 1u;
            CheckSyncEntityDelta(item.mResult.mEntityId, *item.mResult.mEntityData, true);
          }
#endif
          break;
        }
        item.mUnit->mVarDat.mRequestRefreshUI = item.mResult.mRequestRefreshUI; // no room: as without the workers
        item.mEntity->Sync(outSyncData);
        break;
      case SSyncWalkResult::EKind::Serial:
        item.mEntity->Sync(outSyncData);
        break;
      }
      ++syncedEntityCount;
    }
  } else {
    auto dirtyEntities = mCoordEntities.owners();
    for (auto it = dirtyEntities.begin(); it != dirtyEntities.end();) {
      Entity* const entity = *it;
      ++it;
      PrefetchDirtyEntity(it, dirtyEntities.end());
      if (entity != nullptr) {
#if SCFA_SERVER_MODE
        if (observer != nullptr) {
          observer->OnEntityWillSync(*entity);
        }
#endif
        entity->Sync(outSyncData);
        ++syncedEntityCount;
#if SCFA_SERVER_MODE
        if (observer != nullptr) {
          observer->OnEntitySynced(*entity);
        }
#endif
      }
    }
  }
  unitUpdateFills.Finish();
#if SCFA_ARCH_64BIT // sim_SyncWalkChunks
  if (walkInChunks) {
    FinishSyncChunks(*outSyncData);
  }
  if (outSyncData != nullptr) {
    sLastHotUpdates = outSyncData->mUnitHotUpdates.size();
    sLastEntityHotUpdates = outSyncData->mEntityHotUpdates.size();
  }
#endif
  StoreSyncEntityCountStat(syncedEntityCount);
#if SCFA_SERVER_MODE
  if (observer != nullptr) {
    observer->OnSyncWalkDone(*this, *outSyncData);
  }
  observerLock.unlock();
#endif

  if (mRequestXMLArmyStatsSubmit) {
    mRequestXMLArmyStatsSubmit = false;

    std::string armyStatsXml;
    armyStatsXml.append("<?xml version=\"1.0\" ?>\n");
    armyStatsXml.append(
      "<GameStats xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" "
      "xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">\n"
    );

    const fa::string armyIndent("  ");
    for (auto it = mArmiesList.begin(); it != mArmiesList.end(); ++it) {
      CArmyImpl* const army = *it;
      CArmyStats* const armyStats = army->GetArmyStats();
      AppendLegacyStringToStd(armyStatsXml, armyStats->ArmyXmlStatsNode(armyIndent));
    }
    armyStatsXml.append("</GameStats>\n");

    outSyncData->mSubmitArmyStats.assign_owned(std::string_view(armyStatsXml.data(), armyStatsXml.size()));
  }

  // Drain the entity DB's pending-destroy queue, then publish the command DB's
  // per-beat events.
  if (mEntityDB != nullptr) {
    mEntityDB->Purge();
  }
  if (mCommandDB != nullptr) {
    mCommandDB->PublishSyncData(outSyncData, focusArmyChanged, withRecords);
  }
#if SCFA_SERVER_MODE
  // Added in our engine implementation (plan WP5.14): a server's views take the beat's command records
  // from here. Only read.
  {
    const std::lock_guard<std::mutex> commandsLock(sSyncObserverLock);
    if (sSyncObserver != nullptr) {
      sSyncObserver->OnCommandsPublished(*this, *outSyncData);
    }
  }
#endif

  //     LuaState::GetGlobal(mLuaState, &syncTable, "Sync");
  //     if (mPausedBy == -1) { SetNil("PausedBy"); SetNil("TimeoutsRemaining"); }
  //     else { SetInteger("PausedBy", mPausedBy + 1);
  //            SetInteger("TimeoutsRemaining",
  //                       mCommandSources[mPausedBy].mTimeouts); }
  //     ... if (mCheaters non-empty) { t[i+1] = mCheaters[i] + 1;
  //                                    SetObject("Cheaters", t);
  //                                    mCheaters._Mylast = _Myfirst; }
  //
  // Both index lanes are published 1-based, matching every other army/source
  // index handed to Lua; the cheater run is cleared after publication so each
  // entry is reported exactly once.
  if (mLuaState != nullptr) {
    LuaPlus::LuaObject syncTable = mLuaState->GetGlobal("Sync");
    if (syncTable.IsTable()) {
      const std::int32_t pausedBy = mPausedByCommandSource;
      if (pausedBy == -1) {
        syncTable.SetNil("PausedBy");
        syncTable.SetNil("TimeoutsRemaining");
      } else {
        syncTable.SetInteger("PausedBy", pausedBy + 1);
        if (static_cast<std::size_t>(pausedBy) < mCommandSources.size()) {
          syncTable.SetInteger("TimeoutsRemaining", mCommandSources[static_cast<std::size_t>(pausedBy)].mTimeouts);
        }
      }

      // ..: the focused army's stat tree goes out as `__ArmyStats` with the
      // current tick stamped on it.
      if (mSyncArmy > -1 && static_cast<std::size_t>(mSyncArmy) < mArmiesList.size()) {
        if (CArmyImpl* const syncArmy = mArmiesList[static_cast<std::size_t>(mSyncArmy)]; syncArmy != nullptr) {
          if (CArmyStats* const armyStats = syncArmy->GetArmyStats(); armyStats != nullptr) {
            LuaPlus::LuaObject armyStatsTable{};
            STAT_GetLuaTable(mLuaState, armyStats->mItem.get(), armyStatsTable);
            armyStatsTable.SetInteger("Tick", static_cast<std::int32_t>(mCurTick));
            syncTable.SetObject("__ArmyStats", armyStatsTable);
          }
        }
      }

      if (!mCheaters.empty()) {
        LuaPlus::LuaObject cheaters(mLuaState);
        cheaters.AssignNewTable(mLuaState, 0, 0u);
        std::int32_t luaIndex = 1;
        for (auto it = mCheaters.begin(); it != mCheaters.end(); ++it, ++luaIndex) {
          cheaters.SetInteger(luaIndex, *it + 1);
        }
        // The flag rides on the same table as the cheater run, not on `Sync`.
        cheaters.SetBoolean("CheatsEnabled", mCheatsEnabled);
        syncTable.SetObject("Cheaters", cheaters);
        mCheaters.clear();
      }
    }

    // Flatten the table just written into the beat's packet. This is the sim ->
    // UI data channel - everything set on `Sync` above only reaches the client
    // because it is serialised here, so a beat that skips this step publishes
    // an empty payload no matter what the table holds.
    //
    // The serialisation runs on the same object the setters above wrote, and is
    // not guarded by the table check: a non-table `Sync` still emits its tagged
    // payload. The previous stream is released only when it is not the one
    // being installed; the packet is freshly built each beat so it is normally
    // null.
#if SCFA_SERVER_MODE
    if (sSyncRouting != nullptr) {
      sSyncRouting->OnSyncTable(*this, syncTable, *outSyncData);
    }
#endif
    auto* const beatStream = new scfa::MemBufferStream(256u);
    if (beatStream != outSyncData->mStream && outSyncData->mStream != nullptr) {
      delete outSyncData->mStream;
    }
    outSyncData->mStream = beatStream;

    (void)syncTable.ToByteStream(*outSyncData->mStream);

    // The table is emptied the instant it has been published, by running the
    // sim-side Lua helper.
    //
    // Nothing in lua/ clears `Sync` per beat - `ResetSyncTable` is called from
    // `SetupSession` exactly once and otherwise only from here. Without this
    // call every entry ever written to `Sync` is re-serialised on every
    // subsequent beat: `CWldSession::DoBeat` keeps handing the UI the same
    // `Sync.Voice` cue, so a single "commander under attack" VO replays every
    // beat forever, and the table grows without bound for the whole session.
    (void)SCR_LuaDoString("ResetSyncTable()", mLuaState);
  }

  // The desync run is moved, not copied: the sim hands its accumulated
  // reports to the packet and takes the packet's (empty) run in exchange, so
  // each report is published exactly once.
  if (!mDesyncs.empty()) {
    mDesyncs.swap(outSyncData->mDesyncs);
  }

  // `CWldSession:: DoBeat` reads every one of these each beat -- `mPausedBy`
  // into `mSessionPauseStateA`, `mFogOfWar` into `ren_FogOfWar`,
  // `mSimResources` through `ReseatSharedLane` -- but nothing here wrote them,
  // so they were pinned at their default-constructed values for the whole
  // session.
  outSyncData->mPausedBy = mPausedByCommandSource;
  outSyncData->mGameOver = mGameOver;

  // Fog of war is read off the FIRST army only, not the focused one, and is
  // false when there are no armies at all.
  bool fogOfWar = false;
  if (!mArmiesList.empty()) {
    if (CArmyImpl* const firstArmy = mArmiesList[0]; firstArmy != nullptr) {
      if (CAiReconDBImpl* const reconDb = firstArmy->GetReconDB(); reconDb != nullptr) {
        fogOfWar = reconDb->ReconGetFogOfWar();
      }
    }
  }
  outSyncData->mFogOfWar = fogOfWar;

  // The terrain the client renders. `DoBeat` feeds this straight to
  // `terrainRes->SyncTerrain(beat.mTerrainUpdate.get())`, so leaving it unset
  // handed the terrain renderer a null height field every beat.
  if (mMapData != nullptr) {
    outSyncData->mTerrainUpdate = mMapData->mHeightField;
  }

  outSyncData->mSimResources = mSimResources;

  // Close this beat's checksum. On a checksum beat (the same
  // `sim_ChecksumPeriod` test `AdvanceBeat` used to feed `mContext`) the digest
  // goes into the 128-beat ring and the context restarts; any other beat stores
  // a zero digest, which `SimDriver` treats as "nothing to send".
  // `VerifyChecksum` compares every peer's report against this ring.
  const std::uint32_t beat = mCurBeat;
  scfa::MD5Digest& beatHash = mSimHashes[beat & 0x7Fu];
  const int checksumPeriod = ReadSimConVarInt(this, &gSimConVar_sim_ChecksumPeriod, 1);
  if ((beat % static_cast<std::uint32_t>(checksumPeriod)) == 0u) {
    beatHash = mContext.Digest();
    mContext.Reset();
  } else {
    beatHash = scfa::MD5Digest{};
  }
  Logf("beat %d final checksum: %s\n", static_cast<int>(beat), beatHash.ToString().c_str());

  // The beat is published, so retire it. The advanced-this-tick latch is
  // consumed with it, and the game-over flag the rules layer raised becomes the
  // one the client is told about.
  mDidProcess = false;
  ++mCurBeat;
  FlushLog();
  mAdvancedThisTick = false;
  mGameOver = mGameEnded;

  // Remember this packet's sizes for the next beat's reserve.
  mSyncSizes = outSyncData->GetSizes();
}
namespace
{
  /**
   * Added in our engine implementation (https://github.com/Draiget/scfa-re/issues/978): the economy as a PC holds it.
   * The storage is no float, so it stays out of this.
   */
  [[nodiscard]] SEconTotals NansToPc(
    SEconTotals economy
  ) noexcept
  {
    for (SEconPair* const pair : {
           &economy.mStored, &economy.mIncome, &economy.mReclaimed, &economy.mLastUseRequested, &economy.mLastUseActual
         }) {
      *pair = platform::NansToPc(*pair);
    }
    return economy;
  }

  /**
   * Collects consecutive checksum byte spans bound for one `scfa::MD5Context`
   * and hands them to `MD5Context::Update` in large runs.
   *
   * Exact: MD5 digests a byte stream, and `MD5Context::Update` carries partial
   * blocks across calls, so feeding the same bytes in the same order through
   * fewer, larger `Update` calls leaves the context in the identical state
   * (`size`, `pos`, block bytes and digest words). `Flush` must run before
   * anything reads the context (`Digest`) or updates it directly.
   */
  class MD5UpdateBatch
  {
  public:
    explicit MD5UpdateBatch(
      scfa::MD5Context& context
    ) noexcept
      : mContext(context)
    {}

    MD5UpdateBatch(const MD5UpdateBatch&) = delete;
    MD5UpdateBatch& operator=(const MD5UpdateBatch&) = delete;

    ~MD5UpdateBatch()
    {
      Flush();
    }

    void Update(
      const void* const data,
      const std::size_t size
    )
    {
      if (!sim_ChecksumBatching) {
        Flush();
        mContext.Update(data, size);
        return;
      }
      if (size > mBytes.size() - mUsed) {
        Flush();
        if (size > mBytes.size()) {
          mContext.Update(data, size);
          return;
        }
      }

      // Raw hash byte IO: append the span to the pending run.
      std::memcpy(mBytes.data() + mUsed, data, size);
      mUsed += size;
    }

    /**
     * The same two as in scfa::MD5Context, for the same reason.
     */
    template <typename Whole>
    void UpdateAsIs(
      const Whole& value
    )
    {
      Update(static_cast<const void*>(&value), sizeof(value));
    }

    template <typename Other>
      requires(!std::is_void_v<Other> && !std::is_integral_v<Other> && !std::is_enum_v<Other>)
    void Update(const Other* data, std::size_t size) = delete;

    void Flush()
    {
      if (mUsed != 0u) {
        mContext.Update(mBytes.data(), mUsed);
        mUsed = 0u;
      }
    }

  private:
    scfa::MD5Context& mContext;
    std::size_t mUsed = 0u;
    std::array<std::uint8_t, 1024> mBytes;
  };
} // namespace

/**
 * Rebuilds the per-beat simulation checksum digest.
 */
void Sim::UpdateChecksum()
{
  // Added in our engine implementation (issue #216): read once.
  const bool syncLog = IsSyncLogOn();
  // Added in our engine implementation (sim_DesyncDump): the hashed values, framed, also go into
  // the desync recorder's memory ring (CDesyncRecorder::StateTap documents the records); copied,
  // nothing formatted.
  CDesyncRecorder* const recorder = CDesyncRecorder::For(this);
  std::string* const stateTap = recorder != nullptr ? recorder->StateTap() : nullptr;
  const auto tap = [stateTap](const void* const data, const std::size_t size) {
    stateTap->append(static_cast<const char*>(data), size);
  };
  auto logChecksumDigest = [this, syncLog]() {
    if (!syncLog) {
      return;
    }

    const fa::string digestText = mContext.Digest().ToString();
    Logf("      %s\n", digestText.c_str());
  };

  const bool shouldUpdateReconChecksum = (mCurBeat % 100u) == 0u;

  Logf("Armies\n");
  for (auto it = mArmiesList.begin(); it != mArmiesList.end(); ++it) {
    CArmyImpl* const army = *it;
    Logf("  \"%s\" [%s]\n", army->mConstDat.mPlayerName.raw_data_unsafe(), army->mConstDat.mArmyName.raw_data_unsafe());

    const SEconTotals economy = NansToPc(army->GetEconomy()->mTotals);
    mContext.UpdateAsIs(economy);
    if (stateTap != nullptr) {
      const std::int32_t armyIndex = army->mConstDat.mArmyIndex;
      stateTap->push_back('A');
      tap(&armyIndex, sizeof(armyIndex));
      tap(&economy, sizeof(economy));
    }
    if (syncLog) {
      Logf("    mStored=%.1f,%.1f\n", economy.mStored.ENERGY, economy.mStored.MASS);
      Logf("    mIncome=%.1f,%.1f\n", economy.mIncome.ENERGY, economy.mIncome.MASS);
      Logf("    mReclaimed=%.1f,%.1f\n", economy.mReclaimed.ENERGY, economy.mReclaimed.MASS);
      Logf("    mLastUseRequested=%.1f,%.1f\n", economy.mLastUseRequested.ENERGY, economy.mLastUseRequested.MASS);
      Logf("    mLastUseActual=%.1f,%.1f\n", economy.mLastUseActual.ENERGY, economy.mLastUseActual.MASS);
      // One line per resource, index first, so the shipped trace prints nothing
      // after '='. Added in our engine implementation (dedicated-server plan
      // WPL.21): that text is written out here, since glibc's printf prints a
      // malformed "%I64" as it is.
      for (int resource = 0; resource < 2; ++resource) {
        Logf("    mMaxStorage[%d]=\n", resource);
      }
      logChecksumDigest();
    }

    if (shouldUpdateReconChecksum) {
      Logf("    CAiReconDBImpl::UpdateSimChecksum()\n");
      army->GetReconDB()->UpdateSimChecksum();
    }

    logChecksumDigest();
  }

  Logf("Dirty Entities\n");
  // The per-entity spans go through one batch (see MD5UpdateBatch): the same
  // bytes in the same order, read from the entity at the same points, reach
  // mContext in fewer Update calls. Every digest log line flushes first.
  MD5UpdateBatch entityChecksum(mContext);
  for (Entity* entity : mCoordEntities.owners()) {
    const std::uint32_t entityId = static_cast<std::uint32_t>(entity->id_);
    entityChecksum.Update(&entityId, sizeof(entityId));
    if (syncLog) {
      Logf("  0x%08x\n", entityId);
      entityChecksum.Flush();
      logChecksumDigest();
    }

    const float health = platform::NanToPc(entity->mVarDat.mHealth);
    entityChecksum.UpdateAsIs(health);
    if (syncLog) {
      Logf("    health: %.1f 0x%08x\n", health, FloatBits(health));
      entityChecksum.Flush();
      logChecksumDigest();
    }

    const char* blueprintId = ResolveBlueprintIdCString(entity);
    UpdateChecksumWithNullableCString(entityChecksum, blueprintId);
    if (syncLog) {
      Logf("    bp:%s\n", blueprintId ? blueprintId : "");
      entityChecksum.Flush();
      logChecksumDigest();
    }

    const VTransform transform = platform::NansToPc(entity->mVarDat.mCurTransform);
    static_assert(sizeof(transform) == 0x1Cu);
    entityChecksum.UpdateAsIs(transform);
    if (syncLog) {
      const moho::math::Vector3f& pos = transform.pos_;
      const moho::math::Quaternionf& rot = transform.orient_;
      Logf(
        "    pos: <%7.2f,%7.2f,%7.2f> [0x%08x 0x%08x 0x%08x]\n",
        pos[0],
        pos[1],
        pos[2],
        FloatBits(pos[0]),
        FloatBits(pos[1]),
        FloatBits(pos[2])
      );
      Logf(
        "    rot: <%7.4f,%7.4f,%7.4f,%7.4f> [0x%08x 0x%08x 0x%08x 0x%08x]\n",
        rot[0],
        rot[1],
        rot[2],
        rot[3],
        FloatBits(rot[0]),
        FloatBits(rot[1]),
        FloatBits(rot[2]),
        FloatBits(rot[3])
      );
      entityChecksum.Flush();
      logChecksumDigest();
    }

    moho::math::Vector3f velocity{};
    ReadEntityVelocity(entity, &velocity);
    velocity = platform::NansToPc(velocity);
    entityChecksum.UpdateAsIs(velocity);
    if (syncLog) {
      Logf(
        "   vel: <%7.2f,%7.2f,%7.2f> [0x%08x 0x%08x 0x%08x]\n",
        velocity.x,
        velocity.y,
        velocity.z,
        FloatBits(velocity.x),
        FloatBits(velocity.y),
        FloatBits(velocity.z)
      );
      entityChecksum.Flush();
      logChecksumDigest();
    }
    if (stateTap != nullptr) {
      const std::uint16_t blueprintLength = blueprintId != nullptr
        ? static_cast<std::uint16_t>(std::min<std::size_t>(std::strlen(blueprintId), 0xFFFEu))
        : std::uint16_t{0xFFFFu};
      stateTap->push_back('E');
      tap(&entityId, sizeof(entityId));
      tap(&health, sizeof(health));
      tap(&blueprintLength, sizeof(blueprintLength));
      if (blueprintId != nullptr) {
        tap(blueprintId, blueprintLength);
      }
      tap(&transform, sizeof(transform));
      tap(&velocity, sizeof(velocity));
    }
  }
  entityChecksum.Flush();

  constexpr std::size_t kRngMtBytes = sizeof(CMersenneTwister::StateWords);
  static_assert(kRngMtBytes == 0x9C0u, "Mt19937 payload must remain 0x9C0 bytes");
  mContext.Update(&mRngState->twister.state[0], static_cast<unsigned int>(kRngMtBytes));
  mContext.Update(&mRngState->hasMarsagliaPair, 1u);
  if (mRngState->hasMarsagliaPair) {
    mContext.UpdateFloats(mRngState->marsagliaPair);
  }
  if (stateTap != nullptr) {
    std::uint32_t pair = 0;
    if (mRngState->hasMarsagliaPair) {
      pair = std::bit_cast<std::uint32_t>(platform::NanToPc(mRngState->marsagliaPair));
    }
    stateTap->push_back('G');
    tap(&mRngState->twister.state[0], kRngMtBytes);
    tap(&mRngState->hasMarsagliaPair, 1u);
    tap(&pair, sizeof(pair));
  }
}

bool Sim::IsSyncLogOn() const noexcept
{
  if (mLog != nullptr) {
    return true;
  }
  const CDesyncRecorder* const recorder = CDesyncRecorder::For(this);
  return recorder != nullptr && recorder->IsRecording();
}

namespace
{
  /**
   * Added in our engine implementation: the recon phase of AdvanceBeat on
   * CSimWorkerPool.
   */
  constexpr std::size_t kMaxParallelReconArmies = 32u;

  /**
   * One fixup list per army slot; static so that no worker allocates (see SRefreshFixups).
   */
  CAiReconDBImpl::SRefreshFixups sReconRefreshFixups[kMaxParallelReconArmies];

  /**
   * sim_ReconRefreshByBlip: below this many armies the walk would mostly pass blips of units the armies own.
   */
  constexpr std::size_t kReconWalkMinArmies = 3u;

  CAiReconDBImpl::SRefreshTarget sReconTargets[kMaxParallelReconArmies];

  /**
   * The armies [begin, end) as RefreshByBlip's targets; none when they are refreshed army by army instead.
   */
  [[nodiscard]] std::span<const CAiReconDBImpl::SRefreshTarget> ReconWalkTargets(
    Sim& sim,
    const std::size_t begin,
    const std::size_t end
  )
  {
#if SCFA_ARCH_64BIT
    // sim_ReconRefreshSkip: the records may have changed while the switch was off; summaries made before are void.
    static bool sSkipWasOn = false;
    if (sim_ReconRefreshSkip && !sSkipWasOn && ++gReconSkipGeneration == 0u) {
      gReconSkipGeneration = 1u;
    }
    sSkipWasOn = sim_ReconRefreshSkip;
    // With the skip, the by-blip walk is the cheaper one for any number of armies (and the per-army refresh would
    // void the armies' synced bits).
    const std::size_t minArmies = sim_ReconRefreshSkip ? 1u : kReconWalkMinArmies;
#else
    const std::size_t minArmies = kReconWalkMinArmies;
#endif
    if (
      !sim_ReconRefreshByBlip || end > kMaxParallelReconArmies || end < begin + minArmies ||
      CAiReconDBImpl::RefreshWalk().size() > CAiReconDBImpl::SRefreshFixups::kCapacity
    ) {
      return {};
    }
    std::size_t count = 0u;
    for (std::size_t i = begin; i < end; ++i) {
      CArmyImpl* const army = sim.mArmiesList[i];
      if (army == nullptr || army->GetReconDB() == nullptr || army->mConstDat.mArmyIndex < 0) {
        continue;
      }
      CAiReconDBImpl::SRefreshFixups& fixups = sReconRefreshFixups[i];
      fixups.mCount = 0u;
      fixups.mOverflow = false;
      fixups.mByBlip = true;
      sReconTargets[count++] = {army->mConstDat.mArmyIndex, &fixups};
    }
    return std::span(sReconTargets).first(count);
  }

  [[nodiscard]] std::size_t ReconWalkChunks()
  {
    constexpr std::size_t kChunk = CAiReconDBImpl::SRefreshFixups::kChunk;
    return (CAiReconDBImpl::RefreshWalk().size() + kChunk - 1u) / kChunk;
  }

  /**
   * The armies' deferred handle releases, in army order, exactly where the serial loop would have made them.
   */
  void ApplyReconFixups(
    Sim& sim,
    const std::size_t begin,
    const std::size_t end
  )
  {
    for (std::size_t i = begin; i < end; ++i) {
      CArmyImpl* const army = sim.mArmiesList[i];
      if (CAiReconDBImpl* const reconDb = army ? army->GetReconDB() : nullptr; reconDb != nullptr) {
        reconDb->ApplyRefreshFixups(sReconRefreshFixups[i]);
      }
    }
  }

  /**
   * Refreshes the recon DBs of armies [begin, end) on this thread.
   */
  void RefreshReconArmiesSerially(
    Sim& sim,
    const std::size_t begin,
    const std::size_t end
  )
  {
    if (const auto targets = ReconWalkTargets(sim, begin, end); !targets.empty()) {
      const std::size_t chunks = ReconWalkChunks();
      for (std::size_t chunk = 0u; chunk < chunks; ++chunk) {
        CAiReconDBImpl::RefreshByBlip(chunk, targets);
      }
      ApplyReconFixups(sim, begin, end);
      return;
    }
    for (std::size_t i = begin; i < end; ++i) {
      CArmyImpl* const army = sim.mArmiesList[i];
      if (CAiReconDBImpl* const reconDb = army ? army->GetReconDB() : nullptr; reconDb != nullptr) {
        reconDb->ReconRefresh();
      }
    }
  }

  /**
   * Refreshes the recon DBs of armies [begin, end) on the pool, then applies their deferred
   * handle assignments on this thread in army order, exactly where the serial loop would have.
   */
  void RefreshReconArmyRange(
    Sim& sim,
    const std::size_t begin,
    const std::size_t end
  )
  {
    if (begin >= end) {
      return;
    }
    if (const auto targets = ReconWalkTargets(sim, begin, end); !targets.empty()) {
      CSimWorkerPool::Get().ParallelFor(
        ReconWalkChunks(), 1u, [targets](const std::size_t first, const std::size_t last) {
        for (std::size_t chunk = first; chunk < last; ++chunk) {
          CAiReconDBImpl::RefreshByBlip(chunk, targets);
        }
      }
      );
      ApplyReconFixups(sim, begin, end);
      return;
    }
    CSimWorkerPool::Get().ParallelFor(end - begin, 1u, [&sim, begin](const std::size_t first, const std::size_t last) {
      for (std::size_t i = begin + first; i < begin + last; ++i) {
        CArmyImpl* const army = sim.mArmiesList[i];
        if (CAiReconDBImpl* const reconDb = army ? army->GetReconDB() : nullptr; reconDb != nullptr) {
          reconDb->RefreshDeferringHandles(sReconRefreshFixups[i]);
        }
      }
    });
    ApplyReconFixups(sim, begin, end);
  }

  /**
   * Waits for the overlapped refreshes and drops their displaced handles, in army order. Called
   * before Lua can reach engine state, and when the heavy tick returns.
   */
  void FinishReconOverlap()
  {
    if (!sReconOverlap.mPending) {
      return;
    }
    sReconOverlap.mPending = false;
    LUA_SetCallGate(nullptr);
    RECON_StopQueryCache();
#if SCFA_ARCH_64BIT
    gReconTickAhead.Stop(); // sim_ReconTickAhead
#endif
    CSimWorkerPool::Get().FinishAsync();
    ApplyReconFixups(*sReconOverlap.mSim, 0u, sReconOverlap.mEnd);
  }

  /**
   * The heavy tick's Lua is about to call `function` (null: collect garbage). The Lua libraries touch only Lua values
   * and the calls that scripts answer an intel event with only read the blip or unit: those keep the overlap.
   */
  void ReconOverlapGate(
    const LuaCFunctionPtr function
  )
  {
    if (
      function != nullptr &&
      (function == &cfunc_ReconBlipGetSource || function == &cfunc_EntityGetPosition ||
       function == &cfunc_ReconBlipGetBlueprint || function == &cfunc_EntityGetBlueprint ||
       function == &cfunc_EntityGetAIBrain || LUA_IsLibraryCFunction(function))
    ) {
      return;
    }
    ++sReconOverlap.mEndedEarly;
    FinishReconOverlap();
  }

  /**
   * The serial loop refreshes every army except `mCurTick % armyCount`, which runs ReconTick instead, in army order.
   */
  void RunReconPhaseParallel(
    Sim& sim
  )
  {
    const std::size_t armyCount = sim.mArmiesList.size();
    const std::size_t reconTickIndex = static_cast<std::size_t>(sim.mCurTick) % armyCount;
    CAiReconDBImpl* const heavyDb =
      sim.mArmiesList[reconTickIndex] != nullptr ? sim.mArmiesList[reconTickIndex]->GetReconDB() : nullptr;

#if SCFA_ARCH_64BIT // sim_ReconTickAhead
    // Its parts come first: the sim thread needs them now, and the refreshes only at the end.
    const std::size_t aheadParts = (sim_ReconOverlap && heavyDb != nullptr) ? gReconTickAhead.Start(*heavyDb) : 0u;
#else
    constexpr std::size_t aheadParts = 0u;
#endif
    const std::size_t queryChunks =
      (sim_ReconOverlap && heavyDb != nullptr && aheadParts == 0u) ? RECON_StartQueryCache(heavyDb) : 0u;
    if (sim_ReconOverlap && reconTickIndex + queryChunks + aheadParts > 0u && heavyDb != nullptr) {
      sReconOverlap.mAheadParts = aheadParts;
      sReconOverlap.mSim = &sim;
      sReconOverlap.mEnd = reconTickIndex;
      sReconOverlap.mTargets = ReconWalkTargets(sim, 0u, reconTickIndex);
      sReconOverlap.mRefreshParts = sReconOverlap.mTargets.empty() ? reconTickIndex : ReconWalkChunks();
      sReconOverlap.mPending = true; // before the work: without workers it runs in StartAsync, and may throw there
      struct SFinishOnExit
      {
        ~SFinishOnExit()
        {
          try {
            FinishReconOverlap();
          } catch (...) {}
        }
      } finishOnExit;
      const bool running = CSimWorkerPool::Get().StartAsync(
        aheadParts + sReconOverlap.mRefreshParts + queryChunks,
        1u,
        [](void* const context, const std::size_t first, const std::size_t last) {
        Sim& owner = *static_cast<Sim*>(context);
        SIM_BreakAtBeat(static_cast<std::int32_t>(owner.mCurBeat), EBreakPlace::RadarWorker);
        for (std::size_t part = first; part < last; ++part) {
#if SCFA_ARCH_64BIT // sim_ReconTickAhead
          if (part < sReconOverlap.mAheadParts) {
            gReconTickAhead.Prepare(part);
            continue;
          }
#endif
          const std::size_t i = part - sReconOverlap.mAheadParts;
          if (i >= sReconOverlap.mRefreshParts) {
            RECON_FillQueryCache(i - sReconOverlap.mRefreshParts, i - sReconOverlap.mRefreshParts + 1u);
            continue;
          }
          if (!sReconOverlap.mTargets.empty()) {
            CAiReconDBImpl::RefreshByBlip(i, sReconOverlap.mTargets);
            continue;
          }
          CArmyImpl* const army = owner.mArmiesList[i];
          if (CAiReconDBImpl* const reconDb = army ? army->GetReconDB() : nullptr; reconDb != nullptr) {
            reconDb->RefreshDeferringHandles(sReconRefreshFixups[i]);
          }
        }
      },
        &sim
      );
      if (running) {
        if ((++sReconOverlap.mStarted % 5000u) == 0u) {
          scfa::Logf(
            "sim_ReconOverlap: %llu overlaps, %llu finished early by the heavy tick's Lua",
            static_cast<unsigned long long>(sReconOverlap.mStarted),
            static_cast<unsigned long long>(sReconOverlap.mEndedEarly)
          );
        }
        LUA_SetCallGate(&ReconOverlapGate);
      } else {
        FinishReconOverlap(); // ran serially: the fixups go before the heavy tick, as serial
      }
      SIM_BreakAtBeat(static_cast<std::int32_t>(sim.mCurBeat), EBreakPlace::Radar);
      heavyDb->ReconTick(static_cast<int>(armyCount));
      FinishReconOverlap();
    } else {
      RefreshReconArmyRange(sim, 0u, reconTickIndex);
      SIM_BreakAtBeat(static_cast<std::int32_t>(sim.mCurBeat), EBreakPlace::Radar);
      if (heavyDb != nullptr) {
        heavyDb->ReconTick(static_cast<int>(armyCount));
      }
    }
    RefreshReconArmyRange(sim, reconTickIndex + 1u, armyCount);
  }
} // namespace

// Added in our engine implementation (moho/sim/SimEditorHook.h): the map editor's per-beat hook,
// never set in the game.
std::atomic<moho::SimBeforeBeatHook> moho::gSimBeforeBeat{nullptr};

/**
 * Added in our engine implementation (moho/sim/SimBeatTimes.h): per-beat times for
 * headless --tick-times.
 */
namespace
{
  std::atomic<bool> gBeatTimesOn{false};
  std::mutex gBeatTimesLock;
  std::vector<std::uint64_t> gBeatTimes;

  [[nodiscard]] std::uint64_t SteadyNanoseconds() noexcept
  {
    return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()
    );
  }
} // namespace

void moho::SIM_BeatTimesStart()
{
  const std::lock_guard<std::mutex> lock(gBeatTimesLock);
  gBeatTimes.clear();
  gBeatTimes.reserve(1u << 16);
  gBeatTimesOn.store(true, std::memory_order_relaxed);
}

std::vector<std::uint64_t> moho::SIM_BeatTimesTake()
{
  const std::lock_guard<std::mutex> lock(gBeatTimesLock);
  gBeatTimesOn.store(false, std::memory_order_relaxed);
  return std::move(gBeatTimes);
}

std::uint64_t moho::SIM_BeatTimeBegin() noexcept
{
  return gBeatTimesOn.load(std::memory_order_relaxed) ? SteadyNanoseconds() : 0u;
}

void moho::SIM_BeatTimeEnd(
  const std::uint64_t begin
)
{
  if (begin == 0u) {
    return;
  }
  const std::uint64_t elapsed = SteadyNanoseconds() - begin;
  const std::lock_guard<std::mutex> lock(gBeatTimesLock);
  if (gBeatTimesOn.load(std::memory_order_relaxed)) {
    gBeatTimes.push_back(elapsed);
  }
}

/**
 * Added in our engine implementation (moho/sim/SimBeatTimes.h): load records for headless --load-trace.
 */
namespace
{
  std::atomic<bool> gLoadTraceOn{false};
  std::atomic<std::uint32_t> gLoadTraceIndex{0};
  std::atomic<std::uint64_t> gLoadTraceOwnNs{0};
  std::mutex gLoadTraceLock;
  std::vector<moho::SSimLoadRecord> gLoadTrace;
} // namespace

void moho::SIM_LoadTraceStart()
{
  const std::lock_guard<std::mutex> lock(gLoadTraceLock);
  gLoadTrace.clear();
  gLoadTrace.reserve(1u << 16);
  gLoadTraceIndex.store(0u, std::memory_order_relaxed);
  gLoadTraceOwnNs.store(0u, std::memory_order_relaxed);
  gLoadTraceOn.store(true, std::memory_order_relaxed);
  lua::GcMeasureSimCollections(true);
}

std::vector<moho::SSimLoadRecord> moho::SIM_LoadTraceTake()
{
  const std::lock_guard<std::mutex> lock(gLoadTraceLock);
  gLoadTraceOn.store(false, std::memory_order_relaxed);
  lua::GcMeasureSimCollections(false);
  return std::move(gLoadTrace);
}

std::vector<moho::SSimLoadRecord> moho::SIM_LoadTraceDrain()
{
  std::vector<SSimLoadRecord> out;
  const std::lock_guard<std::mutex> lock(gLoadTraceLock);
  out.swap(gLoadTrace);
  return out;
}

std::uint64_t moho::SIM_LoadTraceNow() noexcept
{
  return SteadyNanoseconds();
}

bool moho::SIM_LoadTraceOn() noexcept
{
  return gLoadTraceOn.load(std::memory_order_relaxed);
}

std::uint32_t moho::SIM_LoadTraceBeatIndex() noexcept
{
  return gLoadTraceIndex.load(std::memory_order_relaxed);
}

void moho::SIM_LoadTraceNote(
  const SSimLoadRecord& record
)
{
  const std::lock_guard<std::mutex> lock(gLoadTraceLock);
  if (gLoadTraceOn.load(std::memory_order_relaxed)) {
    gLoadTrace.push_back(record);
  }
}

void moho::SIM_LoadTraceEndBeat() noexcept
{
  gLoadTraceIndex.fetch_add(1u, std::memory_order_relaxed);
}

std::uint64_t moho::SIM_LoadTraceTakeOwnNanoseconds() noexcept
{
  return gLoadTraceOwnNs.exchange(0u, std::memory_order_relaxed);
}

void Sim::NoteLoadTrace() const
{
  const std::uint32_t index = SIM_LoadTraceBeatIndex();
  if (index % kSimLoadTraceEvery != 0u) {
    return;
  }
  const std::uint64_t begin = SteadyNanoseconds();
  SSimLoadRecord record;
  record.kind = SSimLoadRecord::EKind::Load;
  record.index = index;
  record.beat = mCurBeat;
  record.tick = mCurTick;
  if (mEntityDB != nullptr) {
    record.entities = static_cast<std::uint32_t>(mEntityDB->mAllUnits.size());
    const CEntityDbAllUnitsNode* const end = mEntityDB->AllUnitsEnd();
    for (CEntityDbAllUnitsNode* node = mEntityDB->AllUnitsEnd(0u); node != end;
         node = EntityDB::NextAllUnitsNode(node)) {
      ++record.units;
    }
  }
  if (mLuaState != nullptr && mLuaState->m_state != nullptr) {
    record.luaKilobytes = static_cast<std::uint32_t>(lua_getgccount(mLuaState->m_state));
  }
  SIM_LoadTraceNote(record);
  gLoadTraceOwnNs.fetch_add(SteadyNanoseconds() - begin, std::memory_order_relaxed);
}

/**
 * Added in our engine implementation: takes back what a beat that ended with an error left with the sim workers. Each
 * wait may report that error's next one, and only the first counts.
 */
void moho::SIM_EndBrokenBeat(
  Sim& sim
) noexcept
{
  const auto quietly = [](const auto& step) {
    try {
      step();
    } catch (...) {}
  };
  quietly(&POSE_FinishStage);
  quietly(&POSE_FinishStage); // an error in a queued update ends the first call before it has cleared its lists
  quietly([&sim] {
    MOTION_EndStage(sim);
  });
  quietly([] {
    CSimWorkerPool::Get().FinishAsync();
  });
}

/**
 * int Advances one simulation beat: updates rules/lua hooks, ticks armies/tasks, advances coord entities, drains
 * deferred destroys, and runs periodic checksum/GC maintenance.
 */
void Sim::AdvanceBeat(
  const int amt
)
{
  (void)amt; // Binary implementation does not consume this parameter.

  // Added in our engine implementation (SimBeatTimes.h, headless --tick-times): this beat's time on the sim
  // thread, when a tool asks.
  // With headless --load-trace, the beat's load is recorded after its time.
  struct SBeatTimeScope
  {
    const Sim* mSim = nullptr;
    std::uint64_t mBegin = SIM_BeatTimeBegin();
    ~SBeatTimeScope()
    {
      SIM_BeatTimeEnd(mBegin);
      if (SIM_LoadTraceOn()) {
        mSim->NoteLoadTrace();
        SIM_LoadTraceEndBeat();
      }
    }
  } beatTimeScope{this};

  CPartSlab::ResetThread(); // Added in our engine implementation (sim_UnitParts): no part scope a script error left
                            // open lives on

#if SCFA_ARCH_64BIT
  if (mOGrid != nullptr) {
    mOGrid->mEntityOccupationManager.SettleUnitCells(); // sim_GridUnitCells
  }
#endif

  // Added in our engine implementation: the map editor's edits into its solo play, between beats (null in the
  // game). Read once: the editor may clear it from its own thread at any time.
  if (const SimBeforeBeatHook beforeBeat = gSimBeforeBeat.load(std::memory_order_acquire); beforeBeat != nullptr) {
    beforeBeat(*this);
  }

  // Added in our engine implementation, test only (issue #723): this player's game takes one random number more at a
  // set beat, so its state leaves the other players'.
  if (
    const std::int32_t alterBeat = gSimTestAlterBeat.load(std::memory_order_relaxed);
    alterBeat >= 0 && static_cast<std::int32_t>(mCurBeat) == alterBeat
  ) {
    (void)mRngState->FRand();
    scfa::Warnf("Beat %d: this game's state is altered from here (test switch).", alterBeat);
  }

  Logf("********** beat %u **********\n", mCurBeat);
  {
    SCFA_PROFILE_ZONE_NAMED("Sim::RulesUpdate");
    RulesUpdateLuaState(mRules, mLuaState);
  }

  if (IsDebugWindowEnabled() && mLuaState && mLuaState->m_state) {
    lua_sethook(mLuaState->m_state, GetDebugLuaHook(), 4, 0);
  }

  if (!mGameOver && (mPausedByCommandSource == -1 || mSingleStep)) {
    ++mCurTick;
    Logf("  tick number %u\n", mCurTick);

    if (ReadSimConVarBool(this, &gSimConVar_path_BackgroundUpdate, false)) {
      SCFA_PROFILE_ZONE_NAMED("Sim::PathUpdate");
      const int pathBudget = ReadSimConVarInt(this, &gSimConVar_path_BackgroundBudget, 0);
      UpdatePaths(mPathTables, pathBudget);
    }

#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_UnitFlagLists): only the units that added to their accumulators since
    // the last tick, not every unit. Each clear writes only its own unit, so their order does not matter; dead
    // units keep theirs, as below.
    const bool flagLists = sim_UnitFlagLists && mUnitFlagListsValid;
    if (flagLists) {
      constexpr std::size_t kUnitsAhead = 12u; // sim_DirtyWalkPrefetch
      const std::size_t listed = mBeatAccumulated.size();
      for (std::size_t i = 0u; i < listed; ++i) {
        if (sim_DirtyWalkPrefetch && i + kUnitsAhead < listed) {
          const Unit* const ahead = mBeatAccumulated[i + kUnitsAhead];
          __builtin_prefetch(&ahead->mInBeatAccumulated, 1);
          __builtin_prefetch(&ahead->mVarDat.mIsDead);
          __builtin_prefetch(&ahead->mUnitVarDat.mProduced, 1);
        }
        Unit* const unit = mBeatAccumulated[i];
        unit->mInBeatAccumulated = false;
        if (!unit->IsDead()) {
          unit->ClearBeatResourceAccumulators();
        }
      }
      mBeatAccumulated.clear();
    } else {
      // The full passes this tick, and the lists start again from here: every unit's note is cleared with its list.
      for (Unit* const unit : mBeatAccumulated) {
        unit->mInBeatAccumulated = false;
      }
      mBeatAccumulated.clear();
      mKillCleanupIds.clear();
      ForEachAllArmyUnit(this, [](Unit* unit) {
        if (unit != nullptr && unit->mNeedsKillCleanup) {
          unit->NoteKillCleanup(); // flagged before the lists began (a load): the pass below handles it anyway
        }
      });
    }
    if (!flagLists)
#endif
      ForEachAllArmyUnit(this, [](Unit* unit) {
        if (!unit || unit->IsDead()) {
          return;
        }

        unit->ClearBeatResourceAccumulators();
      });

    {
      SCFA_PROFILE_ZONE_NAMED("Sim::ArmiesTick");
      GATHER_PrepareTargets(*this); // Added in our engine implementation, sim_ParallelTargetGather
      // Added in our engine implementation (sim_ParallelPath, PathAhead.h): the armies' path searches run ahead
      // on the sim workers.
      PATH_BeginArmiesPhase(*this);
      struct SPathAheadEnd
      {
        ~SPathAheadEnd()
        {
          PATH_EndArmiesPhase();
        }
      } pathAheadEnd;
      const NavigatorsAheadPhase navigatorsAhead(*this); // added in our engine implementation
      std::size_t armyIndex = 0;
      for (CArmyImpl* army : mArmiesList) {
        PATH_BeforeArmyTick(armyIndex++);
        if (army) {
          army->OnTick();
        }
      }
    }

    // Stage B (unit command threads) runs first and stage A (entity TaskTick /
    // MotionTick) last, so a goal set by a command task is acted on by motion
    // within the same beat. Ticking A first reversed that and let the air
    // navigator declare arrival from stale state (see IAiCommandDispatchImpl).
    {
      SCFA_PROFILE_ZONE_NAMED("Sim::TaskStages");
      {
        SCFA_PROFILE_ZONE_NAMED("Sim::TaskStageB");
        TickTaskStage(&mTaskStageB);
      }
      {
        // The sim Lua state's m_taskStage is this stage (Sim::Setup), so its Lua threads run here too.
        SCFA_PROFILE_ZONE_NAMED("Sim::LuaThreadsAndDiskWatcher");
        TickTaskStage(&mDiskWatcherTaskStage);
      }
      {
        SCFA_PROFILE_ZONE_NAMED("Sim::TaskStageA");
        MOTION_PrepareStage(*this); // Added in our engine implementation, sim_MotionPrepass
#if SCFA_ARCH_64BIT
        const CUnitTicksAhead ticksAhead(*this); // Added in our engine implementation, sim_UnitTicksAhead
#endif
        TickTaskStage(&mTaskStageA);
        // here, as work is out on the sim workers
        SIM_BreakAtBeat(static_cast<std::int32_t>(mCurBeat), EBreakPlace::UnitMoves);
        MOTION_EndStage(*this);
        POSE_FinishStage(); // Added in our engine implementation (sim_ParallelPose): every queued pose update done here
      }
    }
    {
      SCFA_PROFILE_ZONE_NAMED("Sim::Recon");
      {
        SCFA_PROFILE_ZONE_NAMED("Recon::RefreshBlips");
        RefreshBlips();
      }

      if (
        !mArmiesList.empty() && sim_ParallelRecon && mArmiesList.size() <= kMaxParallelReconArmies &&
        CSimWorkerPool::ParallelEnabled()
      ) {
        SCFA_PROFILE_ZONE_NAMED("Recon::Parallel");
        RunReconPhaseParallel(*this);
      } else if (!mArmiesList.empty()) {
        SCFA_PROFILE_ZONE_NAMED("Recon::Serial");
        const std::size_t armyCount = mArmiesList.size();
        const std::size_t reconTickIndex = static_cast<std::size_t>(mCurTick) % armyCount;
        RefreshReconArmiesSerially(*this, 0u, reconTickIndex);
        SIM_BreakAtBeat(static_cast<std::int32_t>(mCurBeat), EBreakPlace::Radar);
        CArmyImpl* const army = mArmiesList[reconTickIndex];
        if (CAiReconDBImpl* const reconDb = army ? army->GetReconDB() : nullptr; reconDb != nullptr) {
          reconDb->ReconTick(static_cast<int>(armyCount));
        }
        RefreshReconArmiesSerially(*this, reconTickIndex + 1u, armyCount);
      }
    }

    {
      SCFA_PROFILE_ZONE_NAMED("Sim::EffectManager");
      TickEffectManager(mEffectManager);
    }
    lights::SimLightsTick(this); // dynamic lights (visual only), docs/graphics/DYNAMIC_LIGHTS.md
    environment::SimTick(this);  // what scripts ask of the map environment (visual only), modding/MAP_ENVIRONMENT.md
    {
      SCFA_PROFILE_ZONE_NAMED("Sim::FormationDb");
      UpdateFormationDb(mFormationDB);
    }

    {
      SCFA_PROFILE_ZONE_NAMED("Sim::KillCleanup");
#if SCFA_ARCH_64BIT // sim_UnitFlagLists
      if (flagLists) {
        RunKillCleanupList();
      } else
#endif
        ForEachAllArmyUnit(this, [](Unit* unit) {
          if (unit->NeedsKillCleanup()) {
            unit->KillCleanup();
          }
        });
#if SCFA_ARCH_64BIT
      mUnitFlagListsValid = sim_UnitFlagLists;
#endif
    }

    {
      SCFA_PROFILE_ZONE_NAMED("Sim::AdvanceCoords");
      if (!AdvanceCoordsParallel(*this)) {
        const auto coordList = mCoordEntities.owners();
        for (auto it = coordList.begin(); it != coordList.end(); ++it) {
          if (sim_DirtyWalkPrefetch) {
            auto next = it;
            ++next;
            if (next != coordList.end()) {
              __builtin_prefetch(next.pos);
              (*next)->PrefetchCoords();
            }
          }
          AdvanceCoords(*it);
        }
      }
    }

    // Sync-filter extra-data packing pass. Every id in the outgoing sync filter
    // that still resolves to a live unit contributes one record.
    // `push_back(SExtraUnitData())` is `fa::vector<SExtraUnitData>:: push_back`
    // (Vector.h), so its inline pair storage is anchored inside the vector
    // element rather than aliasing a temporary that could be relocated by a
    // later grow.
    SCFA_PROFILE_ZONE_NAMED("Sim::ExtraUnitData");
    mSyncFilter.maskA.ForEachValue([this](const unsigned int entityId) {
      Entity* const entity = mEntityDB->FindEntityById(entityId);
      if (entity == nullptr) {
        return;
      }

      Unit* const unit = entity->IsUnit();
      if (unit == nullptr) {
        return;
      }

      mSyncSerializeGroup2.push_back(SExtraUnitData());
      SExtraUnitData& record = mSyncSerializeGroup2.back();
      record.unitEntityId = kUnsetExtraUnitDataOwnerId;
      unit->GetExtraData(&record);
    });

    mDebugCanvas2 = mDebugCanvas1;
    mDebugCanvas1.reset();

    mAdvancedThisTick = true;
    mSingleStep = false;
  }

  {
    SCFA_PROFILE_ZONE_NAMED("Sim::DeletionQueue");
    while (!mDeletionQueue.empty()) {
      void* queuedObject = mDeletionQueue.front();
      mDeletionQueue.pop_front();
      RunQueuedDestroy(queuedObject);
    }
  }

  {
    SCFA_PROFILE_ZONE_NAMED("Sim::EffectDecalCleanup");
    PurgeDestroyedEffects(mEffectManager);
    CleanupDecals(mDecalBuffer);
  }

  const int checksumPeriod = ReadSimConVarInt(this, &gSimConVar_sim_ChecksumPeriod, 1);
  if (checksumPeriod > 0 && (mCurBeat % static_cast<uint32_t>(checksumPeriod)) == 0u) {
    SCFA_PROFILE_ZONE_NAMED("Sim::Checksum");
    SIM_ApplyDesyncTestNudge(*this); // Added in our engine implementation (issue #216), test only, off by default
    UpdateChecksum();
  }

  for (RDebugOverlay* const overlay : mDebugOverlays.owners()) {
    TickDebugOverlay(overlay, this);
  }

  lua::SimStepEnded(mLuaState); // Added in our engine implementation: lua_GcSweepAfter
  if (mLuaState && mLuaState->m_state && (mCurTick % 70u) == 0u) {
    SCFA_PROFILE_ZONE_NAMED("Sim::LuaGC");
    lua_setgcthreshold(mLuaState->m_state, 0);
    if (SIM_LoadTraceOn()) { // Added in our engine implementation (headless --load-trace)
      SSimLoadRecord record;
      record.kind = SSimLoadRecord::EKind::Collection;
      record.index = SIM_LoadTraceBeatIndex();
      record.beat = static_cast<std::uint32_t>(mCurBeat);
      record.tick = static_cast<std::uint32_t>(mCurTick);
      SIM_LoadTraceNote(record);
    }
  }

  // Latch: set here in AdvanceBeat, cleared in Sim::Sync.
  mDidProcess = true;
}

#if SCFA_ARCH_64BIT // sim_UnitFlagLists
void Sim::RunKillCleanupList()
{
  // The full pass walks units in id order and cleans each flagged one; a cleanup may flag more units. Ids flagged
  // during the pass are taken in it when they are behind the one being cleaned, else kept for the next pass.
  static std::vector<std::uint32_t> sIds;
  sIds.swap(mKillCleanupIds);
  mKillCleanupIds.clear();
  std::sort(sIds.begin(), sIds.end());
  sIds.erase(std::unique(sIds.begin(), sIds.end()), sIds.end());
  std::vector<std::uint32_t> carry;
  std::size_t next = 0u;
  bool started = false;
  std::uint32_t current = 0u;
  for (;;) {
    if (!mKillCleanupIds.empty()) {
      for (const std::uint32_t id : mKillCleanupIds) {
        if (started && id <= current) {
          carry.push_back(id);
          continue;
        }
        const auto at = std::lower_bound(sIds.begin() + static_cast<std::ptrdiff_t>(next), sIds.end(), id);
        if (at == sIds.end() || *at != id) {
          sIds.insert(at, id);
        }
      }
      mKillCleanupIds.clear();
    }
    if (next >= sIds.size()) {
      break;
    }
    current = sIds[next++];
    started = true;
    Entity* const entity = mEntityDB != nullptr ? mEntityDB->FindEntityById(current) : nullptr;
    Unit* const unit = entity != nullptr ? entity->IsUnit() : nullptr;
    if (unit != nullptr && unit->NeedsKillCleanup()) {
      unit->KillCleanup();
    }
  }
  sIds.clear();
  mKillCleanupIds.swap(carry);
}
#endif
