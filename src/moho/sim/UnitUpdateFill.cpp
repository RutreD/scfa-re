// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/UnitUpdateFill.h"

#include "moho/animation/CAniPose.h"
#include "moho/console/CConCommand.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/unit/core/Unit.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

#include "scfa/core/utils/Logging.h"

namespace moho
{
  bool sim_SyncFillsOneDispatch = true;
  TConVar<bool> gTConVar_sim_SyncFillsOneDispatch(
    "sim_SyncFillsOneDispatch",
    "With sim_ParallelSync, unit-update and entity-update record copies go to the workers in one "
    "dispatch instead of one after the other (same packet).",
    &sim_SyncFillsOneDispatch
  );

  namespace
  {
    /**
     * One deferred record: where it is, and what completes it.
     */
    struct SUnitUpdateFill
    {
      std::size_t mIndex;                  // into SSyncData::mUnitUpdates
      const SSTIUnitVariableData* mSource; // the payload passed to the queue call
      SUnitUpdateOverrides mOverrides;
      bool mHeapDeferred; // sim_ParallelSyncHeap: the allocating half too
      bool mConstruct = false; // sim_ParallelSyncWalk: the record itself too, for entity mEntityId
      EntId mEntityId = 0;
    };

    /**
     * Static, so recording a fill never allocates (that would shift the sim heap). A packet with
     * more records than this sends the rest down the serial path.
     */
    constexpr std::size_t kMaxUnitUpdateFills = 1u << 16;
    SUnitUpdateFill sUnitUpdateFills[kMaxUnitUpdateFills];
    std::size_t sUnitUpdateFillCount = 0;
    const CUnitUpdateFills* sActiveUnitUpdateFills = nullptr;

    /**
     * One deferred entity-update record (sim_ParallelEntitySync).
     */
    struct SEntityUpdateFill
    {
      std::size_t mIndex;                    // into SSyncData::mEntityUpdates
      const SSTIEntityVariableData* mSource; // the payload passed to the queue call
      std::uint8_t mRequestRefreshUI;        // the source's value when queued
      bool mHasScrollOverride;               // endpoints captured in the queued record
      const SPerArmyReconInfo* mReconOverrides;
      bool mConstruct = false; // sim_ParallelSyncWalk: the record itself too, for entity mEntityId
      EntId mEntityId = 0;
      bool mHasIntelOverride = false; // intel attributes captured in the queued record
    };
    SEntityUpdateFill sEntityUpdateFills[kMaxUnitUpdateFills];
    std::size_t sEntityUpdateFillCount = 0;
    SSyncData* sActiveSyncData = nullptr;

    /**
     * Records per worker chunk. Fills are independent, so this only sets the dispatch overhead;
     * it never depends on the worker count.
     */
    constexpr std::size_t kUnitUpdateFillGrain = 128;
  } // namespace

  CUnitUpdateFills::CUnitUpdateFills(
    SSyncData* const syncData
  )
  {
    if (
      syncData == nullptr || sActiveUnitUpdateFills != nullptr || !sim_ParallelSync ||
      !CSimWorkerPool::ParallelEnabled()
    ) {
      return;
    }
    mSyncData = syncData;
    sActiveUnitUpdateFills = this;
    sActiveSyncData = syncData;
    sUnitUpdateFillCount = 0;
    sEntityUpdateFillCount = 0;
  }

  CUnitUpdateFills::~CUnitUpdateFills()
  {
    if (mSyncData == nullptr) {
      return;
    }
    FillRange(0, sUnitUpdateFillCount);
    FillEntityRange(0, sEntityUpdateFillCount);
    for (std::size_t chunk = 0; chunk < mChunkCount; ++chunk) {
      mChunkFill(*mSyncData, chunk);
    }
    sUnitUpdateFillCount = 0;
    sEntityUpdateFillCount = 0;
    sActiveUnitUpdateFills = nullptr;
    sActiveSyncData = nullptr;
  }

  void CUnitUpdateFills::Finish()
  {
    if (mSyncData == nullptr) {
      return;
    }
    // Stop deferring before the fills run: nothing may append while workers write records.
    sActiveUnitUpdateFills = nullptr;
    sActiveSyncData = nullptr;
    const std::size_t count = sUnitUpdateFillCount;
    const std::size_t entityCount = sEntityUpdateFillCount;
    if (mChunkCount != 0u) {
      // sim_SyncWalkChunks: the chunks first (most of the work), then the records queued one by one.
      const std::size_t ranges = (count + entityCount + kUnitUpdateFillGrain - 1u) / kUnitUpdateFillGrain;
      CSimWorkerPool::Get().ParallelFor(
        mChunkCount + ranges, 1u, [this, count, entityCount](const std::size_t first, const std::size_t last) {
        for (std::size_t task = first; task < last; ++task) {
          if (task < mChunkCount) {
            mChunkFill(*mSyncData, task);
            continue;
          }
          const std::size_t begin = (task - mChunkCount) * kUnitUpdateFillGrain;
          const std::size_t end = std::min(begin + kUnitUpdateFillGrain, count + entityCount);
          if (begin < count) {
            FillRange(begin, end < count ? end : count);
          }
          if (end > count) {
            FillEntityRange(begin > count ? begin - count : 0u, end - count);
          }
        }
      }
      );
      sUnitUpdateFillCount = 0;
      sEntityUpdateFillCount = 0;
      mSyncData = nullptr;
      return;
    }
    if (sim_SyncFillsOneDispatch) {
      // Unit fills first, then entity fills, as one index range. They write different record
      // vectors and only read their sources, so a chunk may hold the end of one and the start of
      // the other.
      CSimWorkerPool::Get().ParallelFor(
        count + entityCount, kUnitUpdateFillGrain, [this, count](const std::size_t begin, const std::size_t end) {
        if (begin < count) {
          FillRange(begin, end < count ? end : count);
        }
        if (end > count) {
          FillEntityRange(begin > count ? begin - count : 0u, end - count);
        }
      }
      );
      sUnitUpdateFillCount = 0;
      sEntityUpdateFillCount = 0;
      mSyncData = nullptr;
      return;
    }
    CSimWorkerPool::Get().ParallelFor(
      count, kUnitUpdateFillGrain, [this](const std::size_t begin, const std::size_t end) {
      FillRange(begin, end);
    }
    );
    CSimWorkerPool::Get().ParallelFor(
      entityCount, kUnitUpdateFillGrain, [this](const std::size_t begin, const std::size_t end) {
      FillEntityRange(begin, end);
    }
    );
    sUnitUpdateFillCount = 0;
    sEntityUpdateFillCount = 0;
    mSyncData = nullptr;
  }

  void CUnitUpdateFills::FillRange(
    const std::size_t begin,
    const std::size_t end
  ) const
  {
    for (std::size_t i = begin; i < end; ++i) {
      const SUnitUpdateFill& fill = sUnitUpdateFills[i];
      if (fill.mConstruct) {
        SUnitVariableUpdateEntry* const entry =
          std::construct_at(&mSyncData->mUnitUpdates[fill.mIndex], fill.mEntityId, SSTIUnitVariableData::SUnfilled{});
        entry->mReconFlags = 28;
      }
      SSTIUnitVariableData& payload = mSyncData->mUnitUpdates[fill.mIndex].mVariableData;
      if (fill.mHeapDeferred) {
        payload.AssignHeapMembersFrom(*fill.mSource);
      }
      payload.AssignInlineMembersFrom(*fill.mSource);

      const SUnitUpdateOverrides& overrides = fill.mOverrides;
      if (overrides.mPose != nullptr) {
        payload.mSharedPose = *overrides.mPose;
        payload.mPriorSharedPose = *overrides.mPriorPose;
      }
      if (overrides.mHasStunTicks) {
        payload.mStunTicks = overrides.mStunTicks;
      }
      if (overrides.mHasAllyOverrides) {
        ApplyAlliedBlipUnitOverrides(payload, overrides.mScriptbits, overrides.mToggleCapsMask);
      }
    }
  }

  SUnitVariableUpdateEntry* QueueUnitVariableUpdateDeferred(
    SSyncData* const syncData,
    const EntId entityId,
    const SSTIUnitVariableData& variableData,
    const SUnitUpdateOverrides& overrides
  )
  {
    if (syncData == nullptr || syncData != sActiveSyncData || sUnitUpdateFillCount == kMaxUnitUpdateFills) {
      return nullptr;
    }

    // QueueUnitVariableUpdate inserts a copy of a default record; constructing it in place leaves
    // the same bytes and allocates the same nothing. Growth, when the reserve falls short,
    // reallocates and copies the records exactly as the insert would.
    SUnitVariableUpdateEntry& entry = sim_SyncBuildOnce
      ? syncData->mUnitUpdates.emplace_back(entityId, SSTIUnitVariableData::SUnfilled{})
      : syncData->mUnitUpdates.emplace_back();
    entry.mEntityId = entityId;
    const bool heapDeferred = sim_ParallelSyncHeap;
    if (!heapDeferred) {
      entry.mVariableData.AssignHeapMembersFrom(variableData);
    }

    sUnitUpdateFills[sUnitUpdateFillCount++] =
      SUnitUpdateFill{syncData->mUnitUpdates.size() - 1u, &variableData, overrides, heapDeferred};
    return &entry;
  }

  void CUnitUpdateFills::FillEntityRange(
    const std::size_t begin,
    const std::size_t end
  ) const
  {
    for (std::size_t i = begin; i < end; ++i) {
      const SEntityUpdateFill& fill = sEntityUpdateFills[i];
      if (fill.mConstruct) {
        std::construct_at(&mSyncData->mEntityUpdates[fill.mIndex], fill.mEntityId, SSTIEntityVariableData::SUnfilled{});
      }
      SSTIEntityVariableData& payload = mSyncData->mEntityUpdates[fill.mIndex].mVariableData;
      // Snapshot only initialized override values; ordinary deferred records do
      // not need their default scroll or intel lanes read. Queue storage may have moved.
      if (fill.mHasScrollOverride || fill.mHasIntelOverride) {
        const auto scrollStart =
          fill.mHasScrollOverride ? payload.mScrollBeatStart : decltype(payload.mScrollBeatStart){};
        const auto scrollEnd = fill.mHasScrollOverride ? payload.mScrollBeatEnd : decltype(payload.mScrollBeatEnd){};
        const EntityAttributes intelOverride = fill.mHasIntelOverride ? payload.mIntelAttributes : EntityAttributes{};
        payload = *fill.mSource;
        if (fill.mHasScrollOverride) {
          payload.mScrollBeatStart = scrollStart;
          payload.mScrollBeatEnd = scrollEnd;
        }
        if (fill.mHasIntelOverride) {
          payload.mIntelAttributes = intelOverride;
        }
      } else {
        payload = *fill.mSource;
      }
      payload.mRequestRefreshUI = fill.mRequestRefreshUI;
      if (const SPerArmyReconInfo* const recon = fill.mReconOverrides; recon != nullptr) {
        payload.mMeshBlueprint = recon->mStiMesh;
        payload.mScmResource = recon->mMesh;
        payload.mHealth = recon->mHealth;
        payload.mMaxHealth = recon->mMaxHealth;
        payload.mFractionComplete = recon->mFractionComplete;
        payload.mIsDead = recon->mMaybeDead;
      }
    }
  }

  SEntityVariableUpdateEntry* QueueEntityVariableUpdateDeferred(
    SSyncData* const syncData,
    const EntId entityId,
    const SSTIEntityVariableData& variableData
  )
  {
    if (
      !sim_ParallelEntitySync || syncData == nullptr || syncData != sActiveSyncData ||
      sEntityUpdateFillCount == kMaxUnitUpdateFills
    ) {
      return nullptr;
    }

    // QueueEntityVariableUpdate pushes a default record, then writes the id and assigns the payload;
    // the assignment is what Finish does.
    if (sim_SyncBuildOnce) {
      syncData->mEntityUpdates.emplace_back(entityId, SSTIEntityVariableData::SUnfilled{});
    } else {
      syncData->mEntityUpdates.push_back(SEntityVariableUpdateEntry{});
    }
    SEntityVariableUpdateEntry& entry = syncData->mEntityUpdates.back();
    entry.mEntityId = entityId;
    sEntityUpdateFills[sEntityUpdateFillCount++] = SEntityUpdateFill{
      syncData->mEntityUpdates.size() - 1u, &variableData, variableData.mRequestRefreshUI, false, nullptr
    };
    return &entry;
  }

  bool sim_ParallelSyncWalk = true;
  TConVar<bool> gTConVar_sim_ParallelSyncWalk(
    "sim_ParallelSyncWalk",
    "With sim_ParallelSync, what the sync walk does for each unit and hidden recon blip runs on sim workers (same "
    "packet).",
    &sim_ParallelSyncWalk
  );

  bool QueueSyncWalkRecords(
    SSyncData* const syncData,
    const SSyncWalkResult& result
  )
  {
    if (
      !sim_ParallelEntitySync || syncData == nullptr || syncData != sActiveSyncData ||
      sUnitUpdateFillCount == kMaxUnitUpdateFills || sEntityUpdateFillCount == kMaxUnitUpdateFills
    ) {
      return false;
    }
    if (
      sim_ParallelSyncHeap && syncData->mUnitUpdates.size() < syncData->mUnitUpdates.capacity() &&
      syncData->mEntityUpdates.size() < syncData->mEntityUpdates.capacity()
    ) {
      // Only the places: the workers construct the records (a record is 600 bytes of memory no cache holds).
      SUnitUpdateFill& unitFill = sUnitUpdateFills[sUnitUpdateFillCount++];
      unitFill = SUnitUpdateFill{
        syncData->mUnitUpdates.append_unconstructed(), result.mUnitData, {}, true, true, result.mEntityId
      };
      SEntityUpdateFill& entityFill = sEntityUpdateFills[sEntityUpdateFillCount++];
      entityFill = SEntityUpdateFill{
        syncData->mEntityUpdates.append_unconstructed(),
        result.mEntityData,
        result.mRequestRefreshUI,
        false,
        nullptr,
        true,
        result.mEntityId
      };
      return true;
    }
    SUnitVariableUpdateEntry* const entry =
      QueueUnitVariableUpdateDeferred(syncData, result.mEntityId, *result.mUnitData);
    if (entry == nullptr) {
      return false;
    }
    entry->mReconFlags = 28;
    if (sim_SyncBuildOnce) {
      syncData->mEntityUpdates.emplace_back(result.mEntityId, SSTIEntityVariableData::SUnfilled{});
    } else {
      syncData->mEntityUpdates.emplace_back().mEntityId = result.mEntityId;
    }
    sEntityUpdateFills[sEntityUpdateFillCount++] = SEntityUpdateFill{
      syncData->mEntityUpdates.size() - 1u, result.mEntityData, result.mRequestRefreshUI, false, nullptr
    };
    return true;
  }

  bool QueueSyncWalkEntityRecord(
    SSyncData* const syncData,
    const SSyncWalkResult& result
  )
  {
    if (
      !sim_ParallelEntitySync || syncData == nullptr || syncData != sActiveSyncData ||
      sEntityUpdateFillCount == kMaxUnitUpdateFills
    ) {
      return false;
    }
    if (sim_SyncBuildOnce) {
      syncData->mEntityUpdates.emplace_back(result.mEntityId, SSTIEntityVariableData::SUnfilled{});
    } else {
      syncData->mEntityUpdates.emplace_back().mEntityId = result.mEntityId;
    }
    sEntityUpdateFills[sEntityUpdateFillCount++] = SEntityUpdateFill{
      syncData->mEntityUpdates.size() - 1u, result.mEntityData, result.mRequestRefreshUI, false, nullptr
    };
    return true;
  }

  void OverrideEntityUpdateScroll(
    SSyncData* const syncData,
    const SSTIEntityVariableData& source
  )
  {
    if (syncData == nullptr || syncData->mEntityUpdates.empty()) {
      return;
    }
    SSTIEntityVariableData& payload = syncData->mEntityUpdates.back().mVariableData;
    payload.mScrollBeatStart = source.mScrollBeatStart;
    payload.mScrollBeatEnd = source.mScrollBeatEnd;
    if (syncData == sActiveSyncData && sEntityUpdateFillCount != 0u) {
      SEntityUpdateFill& last = sEntityUpdateFills[sEntityUpdateFillCount - 1u];
      if (last.mIndex + 1u == syncData->mEntityUpdates.size()) {
        last.mHasScrollOverride = true;
      }
    }
  }

  void OverrideEntityUpdateIntel(
    SSyncData* const syncData,
    const EntityAttributes& sourceIntel
  )
  {
    if (syncData == nullptr || syncData->mEntityUpdates.empty()) {
      return;
    }
    syncData->mEntityUpdates.back().mVariableData.mIntelAttributes = sourceIntel;
    if (syncData == sActiveSyncData && sEntityUpdateFillCount != 0u) {
      SEntityUpdateFill& last = sEntityUpdateFills[sEntityUpdateFillCount - 1u];
      if (last.mIndex + 1u == syncData->mEntityUpdates.size()) {
        last.mHasIntelOverride = true;
      }
    }
  }

  bool OverrideDeferredEntityUpdateFromRecon(
    SSyncData* const syncData,
    const SPerArmyReconInfo* const reconInfo
  )
  {
    if (syncData == nullptr || syncData != sActiveSyncData || sEntityUpdateFillCount == 0u) {
      return false;
    }
    SEntityUpdateFill& last = sEntityUpdateFills[sEntityUpdateFillCount - 1u];
    if (last.mIndex + 1u != syncData->mEntityUpdates.size()) {
      return false; // the newest record was queued serially
    }
    last.mReconOverrides = reconInfo;
    return true;
  }

  namespace
  {
    bool sSyncUnitDeltaForPacket = false;
  }

  void SetSyncUnitDeltaForPacket(
    const bool allowed
  ) noexcept
  {
    sSyncUnitDeltaForPacket = allowed;
  }

  bool SyncUnitDeltaForPacket() noexcept
  {
    return sSyncUnitDeltaForPacket;
  }

  bool sim_SyncEntityDelta = true;
  TConVar<bool> gTConVar_sim_SyncEntityDelta(
    "sim_SyncEntityDelta",
    "An entity whose mesh, underlay, sounds and intel attributes did not change since its last whole sync record, "
    "and that has no attachments, sends only the rest (same client state, 64-bit).",
    &sim_SyncEntityDelta
  );

  namespace
  {
    bool sSyncEntityDeltaForPacket = false;
  }

  void SetSyncEntityDeltaForPacket(
    const bool allowed
  ) noexcept
  {
    sSyncEntityDeltaForPacket = allowed;
  }

  bool SyncEntityDeltaForPacket() noexcept
  {
    return sSyncEntityDeltaForPacket;
  }

#if SCFA_ARCH_64BIT // sim_SyncUnitDeltaCheck
  namespace
  {
    template <class TSet>
    [[nodiscard]] bool SameCategorySet(
      const TSet& a,
      const TSet& b
    )
    {
      if (std::memcmp(&a.mUniverse, &b.mUniverse, sizeof(a.mUniverse)) != 0) {
        return false;
      }
      if (a.mBits.mFirstWordIndex != b.mBits.mFirstWordIndex || a.mBits.mWords.size() != b.mBits.mWords.size()) {
        return false;
      }
      return a.mBits.mWords.size() == 0u ||
        std::memcmp(a.mBits.mWords.begin(), b.mBits.mWords.begin(), a.mBits.mWords.size() * sizeof(unsigned int)) == 0;
    }

    template <class TVec>
    [[nodiscard]] bool SameWords(
      const TVec& a,
      const TVec& b
    )
    {
      return a.size() == b.size() &&
        (a.size() == 0u || std::memcmp(a.begin(), b.begin(), a.size() * sizeof(*a.begin())) == 0);
    }

    template <class T>
    [[nodiscard]] bool SameBits(
      const T& a,
      const T& b
    )
    {
      return std::memcmp(&a, &b, sizeof(T)) == 0;
    }

    /**
     * The first member a short record leaves out that differs between `a` and `b`, or nullptr.
     */
    [[nodiscard]] const char* FirstColdDifference(
      const SSTIUnitVariableData& a,
      const SSTIUnitVariableData& b
    )
    {
      if (a.mCreator != b.mCreator) {
        return "mCreator";
      }
      if (
        a.mTacticalSiloBuildCount != b.mTacticalSiloBuildCount || a.mNukeSiloBuildCount != b.mNukeSiloBuildCount ||
        a.mTacticalSiloStorageCount != b.mTacticalSiloStorageCount ||
        a.mNukeSiloStorageCount != b.mNukeSiloStorageCount ||
        a.mTacticalSiloMaxStorageCount != b.mTacticalSiloMaxStorageCount ||
        a.mNukeSiloMaxStorageCount != b.mNukeSiloMaxStorageCount
      ) {
        return "silo counts";
      }
      if (
        a.mCustomName.size() != b.mCustomName.size() ||
        std::memcmp(a.mCustomName.c_str(), b.mCustomName.c_str(), a.mCustomName.size()) != 0
      ) {
        return "mCustomName";
      }
      if (a.mFocusUnit != b.mFocusUnit || a.mGuardedUnit != b.mGuardedUnit || a.mTargetBlip != b.mTargetBlip) {
        return "focus/guarded/target ids";
      }
      if (!SameWords(a.mCommands, b.mCommands)) {
        return "mCommands";
      }
      if (!SameWords(a.mBuildQueue, b.mBuildQueue)) {
        return "mBuildQueue";
      }
      if (a.mWeaponInfo.size() != b.mWeaponInfo.size()) {
        return "mWeaponInfo size";
      }
      for (std::size_t i = 0; i < a.mWeaponInfo.size(); ++i) {
        const UnitWeaponInfo& x = a.mWeaponInfo[i];
        const UnitWeaponInfo& y = b.mWeaponInfo[i];
        if (
          !SameCategorySet(x.mCat1, y.mCat1) || !SameCategorySet(x.mCat2, y.mCat2) || !SameBits(x.mLayer, y.mLayer) ||
          !SameBits(x.mMinRadius, y.mMinRadius) || !SameBits(x.mMaxRadius, y.mMaxRadius) ||
          !SameBits(x.mEffectiveRadius, y.mEffectiveRadius) || x.mUIMinRangeVisualId != y.mUIMinRangeVisualId ||
          x.mUIMaxRangeVisualId != y.mUIMaxRangeVisualId
        ) {
          return "mWeaponInfo";
        }
      }
      const UnitAttributes& p = a.mAttributes;
      const UnitAttributes& q = b.mAttributes;
      if (!SameCategorySet(p.restrictionCategory, q.restrictionCategory)) {
        return "attributes restriction";
      }
      if (
        p.blueprint != q.blueprint || !SameBits(p.spawnElevationOffset, q.spawnElevationOffset) ||
        !SameBits(p.moveSpeedMult, q.moveSpeedMult) || !SameBits(p.accelerationMult, q.accelerationMult) ||
        !SameBits(p.turnMult, q.turnMult) || !SameBits(p.breakOffTriggerMult, q.breakOffTriggerMult) ||
        !SameBits(p.breakOffDistanceMult, q.breakOffDistanceMult) ||
        !SameBits(p.consumptionPerSecondEnergy, q.consumptionPerSecondEnergy) ||
        !SameBits(p.consumptionPerSecondMass, q.consumptionPerSecondMass) ||
        !SameBits(p.productionPerSecondEnergy, q.productionPerSecondEnergy) ||
        !SameBits(p.productionPerSecondMass, q.productionPerSecondMass) || !SameBits(p.buildRate, q.buildRate) ||
        !SameBits(p.regenRate, q.regenRate) || p.commandCapsMask != q.commandCapsMask ||
        p.toggleCapsMask != q.toggleCapsMask || p.mReclaimable != q.mReclaimable || p.mCapturable != q.mCapturable ||
        p.unknown_006A != q.unknown_006A || p.unknown_006B != q.unknown_006B || p.unknown_006C != q.unknown_006C
      ) {
        return "attributes";
      }
      return nullptr;
    }

    std::unordered_map<EntId, SSTIUnitVariableData>& LastWholeRecords()
    {
      static std::unordered_map<EntId, SSTIUnitVariableData> sRecords;
      return sRecords;
    }
    std::uint64_t sDeltaChecked = 0;
    std::uint64_t sDeltaMismatches = 0;
  } // namespace

  void CheckSyncUnitDelta(
    const EntId entityId,
    const SSTIUnitVariableData& data,
    const bool whole
  )
  {
    if (!sim_SyncUnitDeltaCheck) {
      return;
    }
    auto& records = LastWholeRecords();
    if (whole) {
      records[entityId].AssignFrom(data);
      return;
    }
    ++sDeltaChecked;
    const auto found = records.find(entityId);
    const char* const difference =
      found == records.end() ? "no whole record" : FirstColdDifference(found->second, data);
    if (difference != nullptr) {
      ++sDeltaMismatches;
      if (sDeltaMismatches <= 200u) {
        scfa::Warnf(
          "SYNCDELTA mismatch: unit 0x%08x %s (%llu of %llu short records)",
          static_cast<unsigned>(entityId),
          difference,
          static_cast<unsigned long long>(sDeltaMismatches),
          static_cast<unsigned long long>(sDeltaChecked)
        );
      }
    }
    if ((sDeltaChecked & 0xFFFFFu) == 0u) {
      scfa::Logf(
        "SYNCDELTA checked %llu short records, %llu mismatches",
        static_cast<unsigned long long>(sDeltaChecked),
        static_cast<unsigned long long>(sDeltaMismatches)
      );
    }
  }

  void QueueUnitHotUpdate(
    SSyncData* const syncData,
    const EntId entityId,
    const SSTIUnitVariableData& data
  )
  {
    SUnitHotUpdateEntry& entry = syncData->mUnitHotUpdates.emplace_back();
    entry.mEntityId = entityId;
    entry.mReconFlags = 28;
    entry.mData.CaptureFrom(data);
    CheckSyncUnitDelta(entityId, data, false);
  }

  namespace
  {
    template <class T>
    [[nodiscard]] bool SameOwner(
      const std::shared_ptr<T>& a,
      const std::shared_ptr<T>& b
    ) noexcept
    {
      return a.get() == b.get() && !a.owner_before(b) && !b.owner_before(a);
    }

    /**
     * The first member a short entity record leaves out that differs between `a` (last whole) and `b` (now).
     */
    [[nodiscard]] const char* FirstEntityColdDifference(
      const SSTIEntityVariableData& a,
      const SSTIEntityVariableData& b
    )
    {
      if (!SameOwner(a.mScmResource, b.mScmResource) || a.mMeshBlueprint != b.mMeshBlueprint) {
        return "mesh";
      }
      if (!SameOwner(a.mUnderlayTexture, b.mUnderlayTexture)) {
        return "underlay";
      }
      if (a.mAmbientSound != b.mAmbientSound || a.mRumbleSound != b.mRumbleSound) {
        return "sounds";
      }
      if (std::memcmp(&a.mIntelAttributes, &b.mIntelAttributes, sizeof(a.mIntelAttributes)) != 0) {
        return "intel attributes";
      }
      if (a.mAuxValueVector.size() != b.mAuxValueVector.size()) {
        return "attachment ids";
      }
      for (std::size_t i = 0; i < a.mAuxValueVector.size(); ++i) {
        if (a.mAuxValueVector[i].mAttachedEntityId != b.mAuxValueVector[i].mAttachedEntityId) {
          return "attachment ids";
        }
      }
      return nullptr;
    }

    std::unordered_map<EntId, SSTIEntityVariableData>& LastWholeEntityRecords()
    {
      static std::unordered_map<EntId, SSTIEntityVariableData> sRecords;
      return sRecords;
    }
    std::uint64_t sEntityDeltaChecked = 0;
    std::uint64_t sEntityDeltaMismatches = 0;
  } // namespace

  void CheckSyncEntityDelta(
    const EntId entityId,
    const SSTIEntityVariableData& data,
    const bool whole
  )
  {
    if (!sim_SyncUnitDeltaCheck) {
      return;
    }
    auto& records = LastWholeEntityRecords();
    if (whole) {
      records.insert_or_assign(entityId, data);
      return;
    }
    ++sEntityDeltaChecked;
    const auto found = records.find(entityId);
    const char* const difference =
      found == records.end() ? "no whole record" : FirstEntityColdDifference(found->second, data);
    if (difference != nullptr) {
      ++sEntityDeltaMismatches;
      if (sEntityDeltaMismatches <= 200u) {
        scfa::Warnf(
          "SYNCDELTA mismatch: entity 0x%08x %s (%llu of %llu short entity records)",
          static_cast<unsigned>(entityId),
          difference,
          static_cast<unsigned long long>(sEntityDeltaMismatches),
          static_cast<unsigned long long>(sEntityDeltaChecked)
        );
      }
    }
    if ((sEntityDeltaChecked & 0xFFFFFu) == 0u) {
      scfa::Logf(
        "SYNCDELTA checked %llu short entity records, %llu mismatches",
        static_cast<unsigned long long>(sEntityDeltaChecked),
        static_cast<unsigned long long>(sEntityDeltaMismatches)
      );
    }
  }

  const char* UnitColdDifference(
    const SSTIUnitVariableData& a,
    const SSTIUnitVariableData& b
  )
  {
    return FirstColdDifference(a, b);
  }

  const char* EntityColdDifference(
    const SSTIEntityVariableData& a,
    const SSTIEntityVariableData& b
  )
  {
    return FirstEntityColdDifference(a, b);
  }

  void QueueEntityHotUpdate(
    SSyncData* const syncData,
    const EntId entityId,
    const SSTIEntityVariableData& data,
    const std::uint8_t requestRefreshUI
  )
  {
    SEntityHotUpdateEntry& entry = syncData->mEntityHotUpdates.emplace_back();
    entry.mEntityId = entityId;
    entry.mData.CaptureFrom(data);
    entry.mData.mRequestRefreshUI = requestRefreshUI;
    CheckSyncEntityDelta(entityId, data, false);
  }
#else
  void CheckSyncEntityDelta(
    const EntId,
    const SSTIEntityVariableData&,
    const bool
  )
  {}
  void QueueEntityHotUpdate(
    SSyncData* const,
    const EntId,
    const SSTIEntityVariableData&,
    const std::uint8_t
  )
  {}
  void CheckSyncUnitDelta(
    const EntId,
    const SSTIUnitVariableData&,
    const bool
  )
  {}
  void QueueUnitHotUpdate(
    SSyncData* const,
    const EntId,
    const SSTIUnitVariableData&
  )
  {}
#endif

  bool sim_SyncBuildOnce = true;
  TConVar<bool> gTConVar_sim_SyncBuildOnce(
    "sim_SyncBuildOnce",
    "Unit and entity records of a sync packet are written once, not as defaults first (same packet).",
    &sim_SyncBuildOnce
  );

  bool sim_SyncInPlace = true;
  TConVar<bool> gTConVar_sim_SyncInPlace(
    "sim_SyncInPlace",
    "The serial unit-update queue builds each record in place, not from a default copy (same packet).",
    &sim_SyncInPlace
  );

  bool sim_ParallelSyncHeap = true;
  TConVar<bool> gTConVar_sim_ParallelSyncHeap(
    "sim_ParallelSyncHeap",
    "With sim_ParallelSync, copy the allocating members of unit-update records on workers too (same packet).",
    &sim_ParallelSyncHeap
  );

  bool sim_ParallelEntitySync = true;
  TConVar<bool> gTConVar_sim_ParallelEntitySync(
    "sim_ParallelEntitySync",
    "With sim_ParallelSync, copy entity-update records on workers (same packet).",
    &sim_ParallelEntitySync
  );
} // namespace moho
