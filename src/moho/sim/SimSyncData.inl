// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of Sim.cpp, included there: sync data, blips and logging.

SSyncSizes SSyncData::GetSizes() const
{
  SSyncSizes sizes{};
  sizes.mAudioRequests = static_cast<std::int32_t>(mAudioRequests.Size());
  sizes.mArmyUpdates = static_cast<std::int32_t>(mArmyUpdates.size());
  sizes.mEntityUpdates = static_cast<std::int32_t>(mEntityUpdates.size());
  sizes.mUnitUpdates = static_cast<std::int32_t>(mUnitUpdates.size());
  sizes.mCommandPackets = static_cast<std::int32_t>(mPublishedCommandPackets.size());
  return sizes;
}

void SSyncData::ReserveSizes(
  const SSyncSizes& sizes
)
{
  mAudioRequests.Reserve(static_cast<std::size_t>(sizes.mAudioRequests));
  mArmyUpdates.reserve(static_cast<std::size_t>(sizes.mArmyUpdates));
  mEntityUpdates.reserve(static_cast<std::size_t>(sizes.mEntityUpdates));
  mUnitUpdates.reserve(static_cast<std::size_t>(sizes.mUnitUpdates));
  mPublishedCommandPackets.reserve(static_cast<std::size_t>(sizes.mCommandPackets));
}

void moho::SimSerializerLoadThunk(
  scfa::ReadArchive* archive,
  void* objectPtr,
  int,
  scfa::RRef*
)
{
  if (objectPtr == 0) {
    return;
  }

  static_cast<Sim*>(objectPtr)->SerializeLoadBody(archive);
}

void moho::SimSerializerSaveThunk(
  scfa::WriteArchive* archive,
  void* objectPtr,
  int,
  scfa::RRef*
)
{
  if (objectPtr == 0) {
    return;
  }

  static_cast<Sim*>(objectPtr)->SerializeSaveBody(archive);
}

/**
 * Returns the cached Sim convar instance for `var->mIndex`, creating it on first access.
 */
CSimConVarInstanceBase* Sim::GetSimVar(
  CSimConVarBase* var
)
{
  if (!var) {
    return nullptr;
  }

  const std::size_t index = static_cast<std::size_t>(var->mIndex);
  if (mSimVars.size() <= index) {
    mSimVars.resize(index + 1u, nullptr);
  }

  CSimConVarInstanceBase* instance = mSimVars[index];
  if (instance) {
    return instance;
  }

  instance = var->CreateInstance();
  mSimVars[index] = instance;
  return instance;
}

#if SCFA_SERVER_MODE
namespace moho
{
  CSyncObserver* sSyncObserver = nullptr;
  /**
   * Held by `Sync` from its walk to `OnSyncWalkDone`, so a caller that removes the observer
   * knows no call into it is still running on the sim's thread.
   */
  std::mutex sSyncObserverLock;
  ISyncRouting* sSyncRouting = nullptr;
} // namespace moho

namespace
{
  /**
   * A command source's Lua runs under its army's focus while the routing is on (plan WP6.2).
   */
  struct SSyncRoutingCommand
  {
    Sim& sim;
    ISyncRouting* routing;
    explicit SSyncRoutingCommand(
      Sim& owner
    )
      : sim(owner)
      , routing(sSyncRouting)
    {
      if (routing != nullptr) {
        routing->EnterCommand(sim);
      }
    }
    ~SSyncRoutingCommand()
    {
      if (routing != nullptr) {
        routing->LeaveCommand(sim);
      }
    }
  };
} // namespace

void Sim::SetSyncRouting(
  ISyncRouting* const routing
) noexcept
{
  sSyncRouting = routing;
}

void Sim::SetSyncObserver(
  CSyncObserver* const observer
) noexcept
{
  const std::lock_guard<std::mutex> guard(sSyncObserverLock);
  sSyncObserver = observer;
}

CSyncObserver* Sim::SyncObserver() noexcept
{
  const std::lock_guard<std::mutex> guard(sSyncObserverLock);
  return sSyncObserver;
}
#endif

/**
 * Added in our engine implementation (sim_SkipUnreadSync). On x86 the memory that the records and their poses take is
 * part of the simulation, so they are always written there.
 */
bool moho::SYNC_WritesRecords()
{
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
  if (!sim_SkipUnreadSync || SYNC_RecordsRead() || sim_SyncWalkCheck || sim_SyncUnitDeltaCheck) {
    return true;
  }
#if SCFA_SERVER_MODE
  return Sim::SyncObserver() != nullptr;
#else
  return false;
#endif
#else
  return true;
#endif
}

/**
 * Builds one checksum-log file path as `<prefix>beat%05d.log`.
 */
[[nodiscard]] static fa::string FormatBeatLogFilePath(
  const fa::string& logFilePrefix,
  const int beat
)
{
  return scfa::STR_Printf("%sbeat%05d.log", logFilePrefix.c_str(), beat);
}

/**
 * Closes the active checksum log file, trims retained stale log files,
 * and opens the current beat log file.
 */
void Sim::FlushLog()
{
  // Added in our engine implementation (issue #216): the recorder closes the same beat,
  // the one just retired.
  if (CDesyncRecorder* const recorder = CDesyncRecorder::For(this)) {
    recorder->EndBeat(*this, static_cast<int>(mCurBeat) - 1);
  }

  if (!mLog) {
    return;
  }

  std::fclose(mLog);
  mLog = nullptr;

  if (!sim_KeepAllLogFiles && mIsDesyncFree) {
    mDesyncLogLines.push_back(mDesyncLogLine);
  }

  const int checksumPeriod = ReadSimConVarInt(this, &gSimConVar_sim_ChecksumPeriod, 0);
  const int retainedLogCount = checksumPeriod + 20;
  while (static_cast<int>(mDesyncLogLines.size()) > retainedLogCount) {
    const fa::string staleLogPath = mDesyncLogLines.front();
    mDesyncLogLines.erase(mDesyncLogLines.begin());

    if (!DeleteFileA(staleLogPath.c_str())) {
      scfa::Warnf("Error removing sim log file: %s", staleLogPath.c_str());
    }
  }

  mDesyncLogLine = FormatBeatLogFilePath(mLogFilePrefix, static_cast<int>(mCurBeat));
  if (fopen_s(&mLog, mDesyncLogLine.c_str(), "w") != 0) {
    mLog = nullptr;
  }
  mIsDesyncFree = true;
}
namespace
{
  /**
   * EntId family nibble 3 is the recon-blip family (EntityDb.cpp's
   * kAllUnitsMidFamilyBoundaryKey / kAllUnitsShieldFamilyBoundaryKey pair).
   */
  constexpr std::uint32_t kReconBlipFamilyBeginId = 0x30000000u;
  constexpr std::uint32_t kReconBlipFamilyEndId = 0x40000000u;
} // namespace

namespace moho
{
  /**
   * Added in our engine implementation: switch for MD5UpdateBatch (batched checksum updates).
   * Live; same digests.
   */
  bool sim_ParallelCoords = true;
  /**
   * The trace is text only: the checksum is the same with it or without it.
   */
  bool dbg_RulesTraceAlways = false;

  bool sim_ReconOverlap = true;

  bool sim_ParallelUnitSyncRefresh = true;

  bool sim_ChecksumBatching = true;
} // namespace moho

namespace moho
{
  TConVar<bool> gTConVar_dbg_RulesTraceAlways(
    "dbg_RulesTraceAlways",
    "Write the rules checksum's text trace to a temporary file at every session start (1), or only when a desync "
    "recorder is recording (0, the default), since no one else reads it.",
    &dbg_RulesTraceAlways
  );

  TConVar<bool> gTConVar_sim_ParallelCoords(
    "sim_ParallelCoords",
    "Advance entity coordinates (transforms, history, collision bounds) on sim workers; relinks and intel stay serial "
    "(needs sim_Workers > 0).",
    &sim_ParallelCoords
  );
  TConVar<bool> gTConVar_sim_ReconOverlap(
    "sim_ReconOverlap",
    "With sim_ParallelRecon, refresh the recon blips of the armies before the beat's ReconTick army on sim workers "
    "while that ReconTick runs; any engine call from its Lua waits for them first (same recon).",
    &sim_ReconOverlap
  );
  TConVar<bool> gTConVar_sim_ParallelUnitSyncRefresh(
    "sim_ParallelUnitSyncRefresh",
    "Refresh each synced unit's own sync block (weapon info, silo counts, target ids, poses) on sim workers before the "
    "sync walk (needs sim_Workers > 0; same packet).",
    &sim_ParallelUnitSyncRefresh
  );
  TConVar<bool> gTConVar_sim_ChecksumBatching(
    "sim_ChecksumBatching",
    "Feed each entity's checksum bytes to MD5 in one run instead of field by field (same digests).",
    &sim_ChecksumBatching
  );

  TConVar<bool> gTConVar_sim_MD5Unrolled(
    "sim_MD5Unrolled",
    "Run MD5 blocks unrolled instead of as the table-driven loop (same digests).",
    &scfa::md5_UnrolledBlocks
  );

  TConVar<bool> gTConVar_mem_SmallBlockIndexTable(
    "mem_SmallBlockIndexTable",
    "x86 allocator: find a block's size class by table instead of a binary search (same class).",
    &scfa::mem_SmallBlockIndexTable
  );
} // namespace moho

namespace moho
{
  bool sim_UnitFlagLists = true;
  TConVar<bool> gTConVar_sim_UnitFlagLists(
    "sim_UnitFlagLists",
    "64-bit: the per-tick clear of units' beat accumulators and the kill-cleanup pass visit only the units that need "
    "them (kept in lists as they are flagged), not every unit; same order, same result.",
    &sim_UnitFlagLists
  );

  bool sim_ParallelBlipRefresh = true;
  TConVar<bool> gTConVar_sim_ParallelBlipRefresh(
    "sim_ParallelBlipRefresh",
    "Recon blips are refreshed from their units on sim workers (when sim_Workers > 0); the result is the serial one.",
    &sim_ParallelBlipRefresh
  );
} // namespace moho

namespace
{
  /**
   * sim_BlipRefreshPrefetch: how many blips ahead the walk asks for a blip's own lines, and for its unit's (which
   * needs the blip's source link in cache already).
   */
  constexpr std::size_t kBlipRefreshFar = 8u;
  constexpr std::size_t kBlipRefreshNear = 4u;

  /**
   * Added in our engine implementation (`sim_ParallelBlipRefresh`): the walk of `Sim::RefreshBlips` on the sim workers.
   * A refresh reads its source unit and writes its blip; the ones that reach further run here, in walk order.
   */
  void RefreshBlipsParallel(
    const CEntityFlatList& flat,
    std::vector<ReconBlip*>& walk
  )
  {
    constexpr std::size_t kGrain = 64u;
    using EReach = ReconBlip::ERefreshReach;
    static std::vector<std::pair<std::uint32_t, Entity*>> sBlips;
    static std::vector<EReach> sReach;

    std::uint32_t behind = 0u;
    for (;;) {
      sBlips.clear();
      flat.CollectAfter(behind, sBlips);
      if (sBlips.empty()) {
        return;
      }
      sReach.resize(sBlips.size());
      CSimWorkerPool::Get().ParallelFor(sBlips.size(), kGrain, [](const std::size_t begin, const std::size_t end) {
        const bool prefetch = sim_BlipRefreshPrefetch;
        for (std::size_t i = begin; i < end; ++i) {
          if (prefetch && i + kBlipRefreshFar < end) {
            static_cast<const ReconBlip*>(sBlips[i + kBlipRefreshFar].second)->PrefetchRefresh();
          }
          if (prefetch && i + kBlipRefreshNear < end) {
            static_cast<const ReconBlip*>(sBlips[i + kBlipRefreshNear].second)->PrefetchRefreshSource();
          }
          sReach[i] = static_cast<ReconBlip*>(sBlips[i].second)->RefreshReach();
        }
      });
      const std::size_t script =
        static_cast<std::size_t>(std::find(sReach.begin(), sReach.end(), EReach::Script) - sReach.begin());
      CSimWorkerPool::Get().ParallelFor(script, kGrain, [](const std::size_t begin, const std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
          if (sReach[i] == EReach::Own) {
            static_cast<ReconBlip*>(sBlips[i].second)->Refresh();
          }
        }
      });
      for (std::size_t i = 0u; i < script; ++i) {
        ReconBlip* const blip = static_cast<ReconBlip*>(sBlips[i].second);
        if (sReach[i] == EReach::Shared) {
          blip->Refresh();
        }
        walk.push_back(blip);
      }
      if (script == sBlips.size()) {
        return;
      }
      behind = sBlips[script].first;
      ReconBlip* const blip = static_cast<ReconBlip*>(sBlips[script].second);
      blip->Refresh();
      walk.push_back(blip);
    }
  }
} // namespace

/**
 * Refreshes command/visibility blips for the active sim frame.
 */
void Sim::RefreshBlips()
{
  auto& entities = mEntityDB->mAllUnits;
  const auto blipsEnd = entities.lower_bound(kReconBlipFamilyEndId);
  std::vector<ReconBlip*>& walk =
    CAiReconDBImpl::RefreshWalk(); // Added in our engine implementation (sim_ReconRefreshByBlip)
  walk.clear();
  if (const CEntityFlatList* const flat = mEntityDB->FlatBlips(); flat != nullptr) {
    if (sim_ParallelBlipRefresh && CSimWorkerPool::ParallelEnabled()) {
      RefreshBlipsParallel(*flat, walk);
      return;
    }
    const auto visit = [&walk](Entity* const entity) {
      ReconBlip* const blip = static_cast<ReconBlip*>(entity);
      blip->Refresh();
      walk.push_back(blip);
      return true;
    };
    if (sim_BlipRefreshPrefetch) {
      flat->WalkPeek(kBlipRefreshFar, kBlipRefreshNear, visit, [](const Entity* const entity) {
        static_cast<const ReconBlip*>(entity)->PrefetchRefresh();
      }, [](const Entity* const entity) {
        static_cast<const ReconBlip*>(entity)->PrefetchRefreshSource();
      });
    } else {
      flat->Walk(visit);
    }
    return;
  }
  for (auto it = entities.lower_bound(kReconBlipFamilyBeginId); it != blipsEnd; ++it) {
    ReconBlip* const blip = static_cast<ReconBlip*>(it->second);
    blip->Refresh();
    walk.push_back(blip);
  }
}

void moho::SIM_DescribeStateForDesync(
  const Sim& sim,
  std::string& out
)
{
  const auto line = [&out](const char* const format, auto... args) {
    char buffer[512];
    const int written = std::snprintf(buffer, sizeof(buffer), format, args...);
    if (written > 0) {
      out.append(buffer, std::min(static_cast<std::size_t>(written), sizeof(buffer) - 1u));
    }
  };

  line("beat %u tick %u\n", sim.mCurBeat, sim.mCurTick);
  line("sim_ChecksumPeriod=%d\n", SIM_GetChecksumPeriod(sim));

  out += "Armies\n";
  for (CArmyImpl* const army : sim.mArmiesList) {
    if (army == nullptr) {
      continue;
    }
    const SEconTotals& economy = army->GetEconomy()->mTotals;
    line(
      "  %d \"%s\" [%s]\n",
      army->mConstDat.mArmyIndex,
      army->mConstDat.mPlayerName.raw_data_unsafe(),
      army->mConstDat.mArmyName.raw_data_unsafe()
    );
    line("    mStored=%.9g,%.9g\n", economy.mStored.ENERGY, economy.mStored.MASS);
    line("    mIncome=%.9g,%.9g\n", economy.mIncome.ENERGY, economy.mIncome.MASS);
    line("    mReclaimed=%.9g,%.9g\n", economy.mReclaimed.ENERGY, economy.mReclaimed.MASS);
    line("    mLastUseRequested=%.9g,%.9g\n", economy.mLastUseRequested.ENERGY, economy.mLastUseRequested.MASS);
    line("    mLastUseActual=%.9g,%.9g\n", economy.mLastUseActual.ENERGY, economy.mLastUseActual.MASS);
  }

  // `mAllUnits` holds every live entity, ordered by id, so two players' lists line up.
  out += "Entities\n";
  for (auto it = sim.mEntityDB->mAllUnits.begin(); it != sim.mEntityDB->mAllUnits.end(); ++it) {
    Entity* const entity = it->second;
    if (entity == nullptr) {
      continue;
    }
    const float health = entity->mVarDat.mHealth;
    const moho::math::Vector3f& pos = entity->mVarDat.mCurTransform.pos_;
    const moho::math::Quaternionf& rot = entity->mVarDat.mCurTransform.orient_;
    moho::math::Vector3f velocity{};
    ReadEntityVelocity(entity, &velocity);
    const char* const blueprintId = ResolveBlueprintIdCString(entity);
    line(
      "0x%08x bp=%s army=%d layer=%d health=%.9g [0x%08x]\n",
      static_cast<std::uint32_t>(entity->id_),
      blueprintId != nullptr ? blueprintId : "",
      entity->ArmyRef != nullptr ? entity->ArmyRef->mConstDat.mArmyIndex : -1,
      static_cast<int>(entity->mVarDat.mLayerMask),
      health,
      FloatBits(health)
    );
    line(
      "  pos=<%.9g,%.9g,%.9g> [0x%08x 0x%08x 0x%08x]\n",
      pos[0],
      pos[1],
      pos[2],
      FloatBits(pos[0]),
      FloatBits(pos[1]),
      FloatBits(pos[2])
    );
    line(
      "  rot=<%.9g,%.9g,%.9g,%.9g> [0x%08x 0x%08x 0x%08x 0x%08x]\n",
      rot[0],
      rot[1],
      rot[2],
      rot[3],
      FloatBits(rot[0]),
      FloatBits(rot[1]),
      FloatBits(rot[2]),
      FloatBits(rot[3])
    );
    line(
      "  vel=<%.9g,%.9g,%.9g> [0x%08x 0x%08x 0x%08x]\n",
      velocity.x,
      velocity.y,
      velocity.z,
      FloatBits(velocity.x),
      FloatBits(velocity.y),
      FloatBits(velocity.z)
    );
    if (Unit* const unit = entity->IsUnit(); unit != nullptr && unit->CommandQueue != nullptr) {
      if (const CUnitCommand* const command = unit->CommandQueue->GetCurrentCommand(); command != nullptr) {
        line(
          "  command=0x%08x type=%d\n",
          static_cast<std::uint32_t>(command->mConstDat.cmd),
          static_cast<int>(command->mVarDat.mCmdType)
        );
      }
    }
  }
}

int moho::SIM_GetChecksumPeriod(
  const Sim& sim
)
{
  return ReadSimConVarInt(const_cast<Sim*>(&sim), &gSimConVar_sim_ChecksumPeriod, 1);
}

void moho::SIM_ApplyDesyncTestNudge(
  Sim& sim
)
{
  // Once per sim: the first checksum beat at or after the requested one, on the lowest-id unit the
  // checksum covers that beat (the dirty entities), so the next hash differs.
  static const Sim* sNudged = nullptr;
  if (sim_DesyncTestNudgeBeat < 0 || static_cast<int>(sim.mCurBeat) < sim_DesyncTestNudgeBeat || sNudged == &sim) {
    return;
  }
  Unit* target = nullptr;
  for (Entity* const entity : sim.mCoordEntities.owners()) {
    Unit* const unit = entity->IsUnit();
    if (unit != nullptr && unit->mVarDat.mHealth > 0.0f && (target == nullptr || unit->id_ < target->id_)) {
      target = unit;
    }
  }
  if (target == nullptr) {
    return;
  }
  sNudged = &sim;
  const float before = target->mVarDat.mHealth;
  target->mVarDat.mHealth = std::nextafter(before, std::numeric_limits<float>::infinity());
  scfa::Warnf(
    "sim_DesyncTestNudgeBeat: unit 0x%08x health %.9g -> %.9g at beat %u (this client only)",
    static_cast<std::uint32_t>(target->id_),
    before,
    static_cast<double>(target->mVarDat.mHealth),
    sim.mCurBeat
  );
}
namespace
{
  template <class TDebugRecord>
  [[nodiscard]] std::size_t DebugVectorSizeThunk(
    const fa::vector<TDebugRecord>* const vec
  ) noexcept
  {
    const TDebugRecord* const first = vec ? vec->data() : nullptr;
    if (first == nullptr) {
      return 0u;
    }
    return vec->size();
  }
} // namespace

/**
 * Builds a quaternion that rotates normalized `v1` toward normalized `v2`. The half-vector construction: normalize v1
 * and v2, normalize their sum, and read the rotation off dot(add, v1) plus v1 x add.
 */
moho::math::Quaternionf* moho::QuatCrossAdd(
  moho::math::Quaternionf* const dest,
  moho::math::Vector3f v1,
  moho::math::Vector3f v2,
  const moho::math::Vector3f& fallbackAxis
)
{
  moho::math::Vector3f::Normalize(&v1);
  moho::math::Vector3f::Normalize(&v2);

  moho::math::Vector3f add{
    v2.x + v1.x,
    v1.y + v2.y,
    v1.z + v2.z,
  };

  if (!(moho::math::Vector3f::Normalize(&add) > 0.0f)) {
    // Opposed inputs: a half turn about the caller's fallback axis - scalar 0,
    // the normalised axis in the imaginary lanes.
    (void)NormalizeVectorInto(&v1, fallbackAxis);
    dest->x = v1.x;
    dest->y = v1.y;
    dest->z = v1.z;
    dest->w = 0.0f;
    return dest;
  }

  dest->w = ((add.z * v1.z) + (v1.y * add.y)) + (add.x * v1.x);
  dest->x = (add.z * v1.y) - (v1.z * add.y);
  dest->y = (v1.z * add.x) - (add.z * v1.x);
  dest->z = (add.y * v1.x) - (v1.y * add.x);
  return dest;
}

/**
 * Writes one formatted line into the active sim log stream when logging is enabled.
 */
void Sim::LogfAlways(
  const char* fmt,
  ...
)
{
  va_list args;
  va_start(args, fmt);

  // Added in our engine implementation (issue #216): the desync recorder keeps the same text in
  // memory. It formats from a copy of `args`, so the file below still gets them unread.
  if (CDesyncRecorder* const recorder = CDesyncRecorder::For(this)) {
    recorder->Append(fmt, args);
  }

  if (mLog) {
    (void)vfprintf(mLog, fmt, args);
  }

  va_end(args);
}

/**
 * Formats one line and appends it into `mPrintField`.
 */
void Sim::Printf(
  const char* fmt,
  ...
)
{
  va_list args;
  va_start(args, fmt);

  const char* format = fmt;
#if SCFA_SERVER_MODE
  if (sSyncRouting != nullptr && sSyncRouting->FocusForLua() >= 0) {
    (void)sSyncRouting->Print(scfa::STR_Va(format, args));
    va_end(args);
    return;
  }
#endif
  mPrintField.push_back(scfa::STR_Va(format, args));

  va_end(args);
}

namespace
{
  bool sim_PrepareLuaStateEarly = true;
  moho::TConVar<bool> gTConVar_sim_PrepareLuaStateEarly(
    "sim_PrepareLuaStateEarly",
    "Build the sim's Lua state (bindings and the rules' blueprints) on a helper thread while the session loads, for "
    "the sim to take (1, the default), or build it when the sim is created (0). Read when a session load reaches it.",
    &sim_PrepareLuaStateEarly
  );

  /**
   * Added in our engine implementation: the part of `Sim::Sim` that builds its Lua state from the rules alone - a fresh
   * state, the core and sim init sets, then the rules' blueprints.
   */
  LuaPlus::LuaState* BuildSimLuaState(
    RRuleGameRules* const rules
  )
  {
    const scfa::RefusalEndsGame refusals; // as on the sim's own thread
    auto* const state = new LuaPlus::LuaState(LuaPlus::LuaState::LIB_BASE);
    lua::NameLuaVm(state->m_state, "Sim"); // diagnostics label only

    if (CScrLuaInitFormSet* const coreSet = SCR_FindLuaInitFormSet("Core"); coreSet != nullptr) {
      coreSet->RunInits(state);
    }
    if (CScrLuaInitFormSet* const simSet = SCR_FindLuaInitFormSet("Sim"); simSet != nullptr) {
      simSet->RunInits(state);
    }

    scfa::LogScopeEntry luaBpScope(fa::string("RAM: %i bytes LUABP"));
    rules->ExportToLuaState(state);
    luaBpScope.Emit();
    return state;
  }

  /**
   * Added in our engine implementation: the state SIM_PrepareLuaState is building, and
   * the rules it is for.
   */
  struct PreparedSimLuaState
  {
    std::mutex lock;
    const RRuleGameRules* rules = nullptr;
    std::thread builder;
    LuaPlus::LuaState* state = nullptr; // written by `builder`, read after joining it
  };

  /**
   * Never destroyed: a thread still joinable at exit would terminate the process.
   */
  PreparedSimLuaState& Prepared()
  {
    static auto* const prepared = new PreparedSimLuaState();
    return *prepared;
  }

  /**
   * With `prepared.lock` held: waits for the builder and hands over what it built, or null.
   */
  LuaPlus::LuaState* TakePreparedLocked(
    PreparedSimLuaState& prepared
  )
  {
    if (prepared.builder.joinable()) {
      prepared.builder.join();
    }
    prepared.rules = nullptr;
    return std::exchange(prepared.state, nullptr);
  }

  /**
   * With `prepared.lock` held: drops what the builder made, export binding first.
   */
  void DiscardPreparedLocked(
    PreparedSimLuaState& prepared
  )
  {
    RRuleGameRules* const rules = const_cast<RRuleGameRules*>(prepared.rules);
    if (LuaPlus::LuaState* const state = TakePreparedLocked(prepared); state != nullptr) {
      rules->CancelExport(state);
      delete state;
    }
  }

  /**
   * The state prepared for `rules`, once its builder is done, or null.
   */
  LuaPlus::LuaState* TakePreparedLuaState(
    const RRuleGameRules* const rules
  )
  {
    PreparedSimLuaState& prepared = Prepared();
    const std::lock_guard<std::mutex> guard(prepared.lock);
    return (rules != nullptr && prepared.rules == rules) ? TakePreparedLocked(prepared) : nullptr;
  }
} // namespace

void moho::SIM_PrepareLuaState(
  RRuleGameRules* const rules
)
{
  // Issue #720: the one slot isn't shared between the embedded player's load and the window's; its sim builds its own.
  if (rules == nullptr || !sim_PrepareLuaStateEarly || SIM_EmbeddedRuns()) {
    return;
  }
  PreparedSimLuaState& prepared = Prepared();
  const std::lock_guard<std::mutex> guard(prepared.lock);
  DiscardPreparedLocked(prepared);
  prepared.rules = rules;
  try {
    prepared.builder = std::thread([rules, &prepared] {
      platform::SetUpSimulationThread(); // as the sim's own thread, which builds it otherwise
      scfa::SetThreadName(0xFFFFFFFFu, "Sim Lua prep");
      try {
        prepared.state = BuildSimLuaState(rules);
      } catch (const std::exception& error) {
        scfa::Warnf("Preparing the sim's Lua state failed, the sim builds its own: %s", error.what());
      }
    });
  } catch (const std::system_error& error) {
    prepared.rules = nullptr;
    scfa::Warnf("No thread to prepare the sim's Lua state, the sim builds its own: %s", error.what());
  }
}

void moho::SIM_FinishPreparingLuaState()
{
  PreparedSimLuaState& prepared = Prepared();
  const std::lock_guard<std::mutex> guard(prepared.lock);
  if (prepared.builder.joinable()) {
    prepared.builder.join();
  }
}

void moho::SIM_DiscardPreparedLuaState(
  const RRuleGameRules* const rules
)
{
  PreparedSimLuaState& prepared = Prepared();
  const std::lock_guard<std::mutex> guard(prepared.lock);
  if (rules != nullptr && prepared.rules == rules) {
    DiscardPreparedLocked(prepared);
  }
}

/**
 * Global "current sim" singleton and reflection type descriptor.
 */
Sim* Sim::sInstance = nullptr;

/**
 * Placement-constructed factory constructor. Establishes the full 0xAF8 Sim layout, seeds the command-source vector +
 * focus army from the launch info, optionally opens the synclog file, builds a fresh Lua state.
 */
Sim::Sim(
  LaunchInfoBase* const info
)
  : ICommandSink()
  , mLog(nullptr)
  , mIsDesyncFree(true)
  , mEffectManager(nullptr)
  , mSoundManager(nullptr)
  , mRules(info->mGameRules)
  , mMapData(nullptr)
  , mLuaState(nullptr)
  , mGameEnded(false)
  , mGameOver(false)
  , mPausedByCommandSource(-1)
  , mSingleStep(false)
  , mAdvancedThisTick(false)
  , mCheatsEnabled(false)
  , mCurBeat(0)
  , mDidProcess(true)
  , mCurTick(0)
  , mRngState(nullptr)
  , mOGrid(nullptr)
  , mCurCommandSource(255)
  , mPathTables(nullptr)
  , mFormationDB(nullptr)
  , mEntityDB(nullptr)
  , mCommandDB(nullptr)
  , mNextCommandSerial(0)
  , mDecalBuffer(nullptr)
  , mPhysConstants(nullptr)
  , mRequestXMLArmyStatsSubmit(false)
  , mSyncArmy(-1)
  , mDidSync(false)
{
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
  // Every game starts with an empty list, whatever this process played before. A keyframe being loaded has set it.
  if (!gSimKeyframeRestoring.load()) {
    SimBlockLane::SetFreeNumbers({});
  }
#endif
  mSyncReserveUnused = 0;
  mSyncSizes = SSyncSizes{};
  mContext.Reset();

  // Seed the command-source vector from the launch info block, then mark the
  // "no source" sentinel and adopt the focus army.
  (void)CopyConstructCommandSourceVector(info->mCommandSources.mSrcs, &mCommandSources);

  // Optionally open the per-beat synclog when /synclog was requested.
  fa::vector<fa::string> synclogArgs;
  if (CFG_GetArgOption("/synclog", 1u, &synclogArgs) && !synclogArgs.empty()) {
    const fa::string& synclogDir = synclogArgs.front();
    ::CreateDirectoryA(synclogDir.c_str(), nullptr);

    const fa::string filenamePrefix = LOG_GenerateFilenamePrefix();
    const fa::string prefixWithSlash = synclogDir + fa::string("/");
    mLogFilePrefix.assign(prefixWithSlash + filenamePrefix, 0, fa::string::npos);

    ::CreateDirectoryA(mLogFilePrefix.c_str(), nullptr);
    (void)mLogFilePrefix.append("/", 1u);

    const fa::string beatFile = FormatBeatLogFilePath(mLogFilePrefix, static_cast<int>(mCurBeat));
    mLog = std::fopen(beatFile.c_str(), "w");
  }

  // Added in our engine implementation (issue #216): the desync recorder starts with beat
  // 0, as the file does.
  CDesyncRecorder::Attach(*this);

  Logf("********** beat %d **********\n", mCurBeat);

  // Adopt ownership of the map data (moved out of the launch info).
  STIMap* const previousMap = mMapData;
  mMapData = info->mMap;
  info->mMap = nullptr;
  if (previousMap) {
    delete previousMap;
  }

  mSyncFilter.focusArmy = info->mCommandSources.mOriginalSource;

  // A fresh Lua state with the core + sim init form sets and the rules' blueprints, then this
  // Sim bound as its global userdata. Added in our engine implementation: the state the session
  // loader had built ahead of the sim (SIM_PrepareLuaState) when there is one, otherwise built
  // here, none of which reads them.
  {
    LuaPlus::LuaState* newState = TakePreparedLuaState(mRules);
    if (newState == nullptr) {
      newState = BuildSimLuaState(mRules);
    }
    LuaPlus::LuaState* const previousState = mLuaState;
    mLuaState = newState;
    if (previousState) {
      delete previousState;
    }
  }
  lua_setglobaluserdata(mLuaState->m_state, this);
  if (SCR_IsDebugWindowActive()) {
    lua_sethook(mLuaState->m_state, &moho::DebugLuaHook, 4, 0);
  }
  mLuaState->m_taskStage = &mDiskWatcherTaskStage;
  static_cast<RRuleGameRulesImpl*>(mRules)->OnSimHasBlueprints();

  {
    LuaPlus::LuaObject globals = mLuaState->GetGlobals();
    globals.SetString("__language", info->mLanguage.c_str());
  }

  (void)SCR_LuaDoScript(mLuaState, "/lua/simInit.lua", nullptr);
  (void)SCR_LuaDoScript(mLuaState, "/lua/system/saveload.lua", nullptr);
  mMapData->LoadTerrainTypes(mLuaState);

  // Allocate the occupation grid.
  {
    scfa::LogScopeEntry ogridScope(fa::string("RAM: %i bytes OGRID"));
    auto* const newGrid = new COGrid(this);
    COGrid* const previousGrid = mOGrid;
    mOGrid = newGrid;
    if (previousGrid) {
      delete previousGrid;
    }
    ogridScope.Emit();
  }

  // Allocate the path tables sized to the interior of the heightfield.
  {
    CHeightField* const heightField = mMapData->mHeightField.get();
    const std::int32_t interiorWidth = heightField->width - 1;
    const std::int32_t interiorHeight = heightField->height - 1;
    const SRuleFootprintsBlueprint* const footprints = mRules->GetFootprints();
    auto* const newTables = new PathTables(*footprints, mOGrid, interiorWidth, interiorHeight);
    PathTables* const previousTables = mPathTables;
    mPathTables = newTables;
    if (previousTables) {
      delete previousTables;
    }
  }

  // Seed the rolling sim checksum from the rules and log the initial digest.
  // Added in our engine implementation: a recorder that isn't recording drops the text, so with one
  // like that only the /synclog file, if any, gets the trace (dbg_RulesTraceAlways 1: every session
  // writes it, as before).
  CDesyncRecorder* const recorder = CDesyncRecorder::For(this);
  if (recorder != nullptr && (recorder->IsRecording() || dbg_RulesTraceAlways)) {
    // Added in our engine implementation (issue #216): REF_UpdateMD5 traces into a FILE*, so the
    // recorder takes the rules trace through a temporary file the CRT deletes when it is closed;
    // the /synclog file, when there is one, gets the same text. A recorder keeping checksums
    // only would drop the text, so it gets none and the checksum is taken as without a recorder.
    std::FILE* const trace = std::tmpfile();
    if (trace == nullptr) {
      scfa::Warnf("Desync recorder: no temporary file for the rules trace; beat 0 is recorded without it");
    }
    mRules->UpdateChecksum(&mContext, trace);
    if (trace != nullptr) {
      std::rewind(trace);
      char chunk[64 * 1024];
      std::size_t got = 0;
      while ((got = std::fread(chunk, 1u, sizeof(chunk), trace)) > 0u) {
        recorder->Append(chunk, got);
        if (mLog) {
          (void)std::fwrite(chunk, 1u, got, mLog);
        }
      }
      (void)std::fclose(trace);
    }
  } else {
    mRules->UpdateChecksum(&mContext, mLog);
  }
  const scfa::MD5Digest digest = mContext.Digest();
  Logf("SimChecksum after rules: %s\n", digest.ToString().c_str());
}
