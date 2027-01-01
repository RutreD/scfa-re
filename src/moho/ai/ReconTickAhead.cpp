// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/ReconTickAhead.h"

#if SCFA_ARCH_64BIT // sim_ReconTickAhead

#include <algorithm>
#include <exception>
#include <thread>
#include <utility>

#include "moho/ai/CAiReconDBImpl.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/EntityDb.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/memory/MemoryRefusal.h"

namespace
{
  using moho::CReconTickAhead;
  using EKind = CReconTickAhead::EKind;

  enum EPartState : std::uint8_t
  {
    PART_Free,
    PART_Taken, // a worker is at it, or the sim thread does it the ordinary way
    PART_Done,
    PART_Skipped, // a worker gave up
  };

  constexpr int kSpinsBeforeYield = 256;

  struct SUnitAnswer
  {
    EKind mKind = EKind::Nothing;
    moho::EReconFlags mFlags{};
    moho::ReconBlip* mBlip = nullptr;
    std::uint32_t mDetected = 0u; // the flags word before what this turn adds
    std::uint32_t mKept = 0u;     // the record's flags, before and after
  };

  /**
   * One unit's turn in `db`'s ReconTick, as far as it can be told without writing.
   */
  [[nodiscard]] SUnitAnswer LookAtUnit(
    const moho::CAiReconDBImpl& db,
    moho::Unit& unit
  )
  {
    if (
      unit.DestroyQueued() || unit.BluePrint == nullptr || unit.ArmyRef == db.mArmy ||
      !db.mVisibleToReconCategory.ContainsBit(unit.BluePrint->mBlueprintOrdinal)
    ) {
      return {};
    }

    const std::int32_t army = db.mArmy->mConstDat.mArmyIndex;
    SUnitAnswer answer;
    answer.mFlags = db.ReconCanDetect(&unit, unit.GetCurrentPosition(), moho::RECON_AnySense);

    // The blips of a living unit that the army's map holds are those with its mark.
    std::size_t known = 0u;
    for (moho::ReconBlip* const blip : unit.mReconBlips) {
      if (blip == nullptr) {
        continue;
      }
      if (const auto* const record = blip->GetPerArmyReconInfo(army); record != nullptr && record->mNeedsFlush != 0u) {
        answer.mBlip = blip;
        ++known;
      }
    }
    if (known == 0u && answer.mFlags == moho::RECON_None) {
      return answer;
    }

    answer.mKind = EKind::Visit;
    if (known != 1u || answer.mBlip->IsFake() || moho::RECON_JammerBlips(unit) > 0) {
      return answer;
    }
    const std::uint32_t held = answer.mBlip->GetPerArmyReconInfo(army)->mReconFlags;
    if (
      answer.mFlags == moho::RECON_None &&
      ((held & static_cast<std::uint32_t>(moho::RECON_LOSEver)) == 0u || unit.IsMobile())
    ) {
      return answer; // the blip goes
    }

    answer.mDetected = static_cast<std::uint32_t>(answer.mFlags) | (held & 0x30u);
    answer.mKept = answer.mDetected;
    if ((answer.mDetected & static_cast<std::uint32_t>(moho::RECON_LOSNow)) != 0u) {
      answer.mKept |= static_cast<std::uint32_t>(moho::RECON_LOSEver);
      // A blip that holds its unit's name has neither name read (sim_BlipHotFlags), as in UpdateBlip.
      const moho::ReconBlip& blip = *answer.mBlip;
      if (
        (!moho::sim_BlipHotFlags || blip.mNameCurrent == 0u || blip.GetCreator() != &unit) &&
        blip.mUnitVarDat.mCustomName.view() != unit.mUnitVarDat.mCustomName.view()
      ) {
        return answer;
      }
    }
    if (answer.mKept == held) {
      answer.mKind = moho::RECON_RecordIsFresh(*answer.mBlip, unit, army) ? EKind::Same : EKind::Refresh;
    }
    return answer;
  }
} // namespace

namespace moho
{
  bool sim_ReconTickAhead = true;
  TConVar<bool> gTConVar_sim_ReconTickAhead(
    "sim_ReconTickAhead",
    "64-bit, with sim_ReconOverlap: while an army's recon tick runs, sim workers compare each unit with what the "
    "army's blip holds, and the sim thread only handles the units where something changed (same recon).",
    &sim_ReconTickAhead
  );
  bool sim_ReconTickAheadCheck = false;
  TConVar<bool> gTConVar_sim_ReconTickAheadCheck(
    "sim_ReconTickAheadCheck",
    "With sim_ReconTickAhead, every unit also gets its ordinary turn, and what was prepared is compared with it "
    "(RECONAHEAD wrong lines; slow, for tests).",
    &sim_ReconTickAheadCheck
  );
  int sim_ReconTickAheadMin = 256;
  TConVar<int> gTConVar_sim_ReconTickAheadMin(
    "sim_ReconTickAheadMin",
    "64-bit: sim_ReconTickAhead is only used from this many units on.",
    &sim_ReconTickAheadMin
  );

  CReconTickAhead gReconTickAhead;

  std::size_t CReconTickAhead::Start(
    const CAiReconDBImpl& db
  )
  {
    mServed = nullptr;
    mBlockCount = 0u;
    mNextOwn = 0u;
    mKeptPlaces = {};
    if (!sim_ReconTickAhead || db.mArmy == nullptr || db.mSim == nullptr || db.mSim->mEntityDB == nullptr) {
      return 0u;
    }
    mUnits = sim_ReconUnitFlatWalk ? db.mSim->mEntityDB->FlatUnits() : nullptr;
    if (
      mUnits == nullptr || mUnits->Size() == 0u ||
      mUnits->Size() < static_cast<std::size_t>(std::max(sim_ReconTickAheadMin, 0)) || db.mSim->IsSyncLogOn()
    ) {
      return 0u;
    }

    mDb = &db;
    mUnitsVersion = mUnits->Version();
    mBlockCount = (mUnits->Size() + kBlockUnits - 1u) / kBlockUnits;
    if (mBlockCount > mBlockCapacity) {
      mBlockCapacity = mBlockCount + mBlockCount / 2u;
      mBlocks = std::make_unique_for_overwrite<SBlock[]>(mBlockCapacity);
    }
    for (std::size_t i = 0u; i < mBlockCount; ++i) {
      mBlocks[i].mState.store(PART_Free, std::memory_order_relaxed);
    }
    mServed = &db;
    mStop.store(false);
    if (++mCounts.mTicks % (sim_ReconTickAheadCheck ? 500u : 5000u) == 0u) {
      LogCounts();
    }
    return mBlockCount;
  }

  void CReconTickAhead::Prepare(
    const std::size_t block
  )
  {
    // Counted before the stop test, so that a stopper who sees nothing in progress sees every later block skip.
    mActive.fetch_add(1);
    if (!mStop.load()) {
      std::atomic<std::uint8_t>& state = mBlocks[block].mState;
      if (Take(state)) {
        try {
          const scfa::MayBeRefused without(scfa::RefusableRequest::WorkAhead);
          PrepareBlock(block);
          state.store(PART_Done, std::memory_order_release);
        } catch (const std::exception&) {
          state.store(PART_Skipped, std::memory_order_release);
        }
      }
    }
    mActive.fetch_sub(1);
  }

  void CReconTickAhead::Stop()
  {
    mServed = nullptr;
    mStop.store(true);
    WritePlaces();
  }

  void CReconTickAhead::WritePlaces()
  {
    if (const auto places = std::exchange(mKeptPlaces, {}); mPlacesMap != nullptr && !places.empty()) {
      mPlacesMap->UpdateBlipPositions(places);
    }
  }

  void CReconTickAhead::StopAndWait()
  {
    Stop();
    while (mActive.load() != 0) {
      std::this_thread::yield();
    }
  }

  bool CReconTickAhead::Take(
    std::atomic<std::uint8_t>& state
  ) const noexcept
  {
    std::uint8_t expected = PART_Free;
    return state.compare_exchange_strong(expected, PART_Taken, std::memory_order_acq_rel, std::memory_order_acquire);
  }

  const CReconTickAhead::SBlock* CReconTickAhead::TakeBlock(
    const std::size_t block
  ) noexcept
  {
    if (mServed == nullptr || Take(mBlocks[block].mState)) {
      return nullptr;
    }
    const std::atomic<std::uint8_t>& state = mBlocks[block].mState;
    mNextOwn = std::max(mNextOwn, block + 1u);
    for (int spins = 0;; ++spins) {
      const std::uint8_t now = state.load(std::memory_order_acquire);
      if (now != PART_Taken) {
        return now == PART_Done ? &mBlocks[block] : nullptr;
      }
      if (mNextOwn < mBlockCount) {
        Prepare(mNextOwn++); // returns at once when another thread has it
      } else if (spins >= kSpinsBeforeYield) {
        std::this_thread::yield();
      }
    }
  }

  void CReconTickAhead::PrepareBlock(
    const std::size_t block
  )
  {
    SBlock& out = mBlocks[block];
    const std::size_t begin = block * kBlockUnits;
    const std::size_t count = std::min(mUnits->Size() - begin, kBlockUnits);
    std::size_t kept = 0u;
    for (std::size_t i = 0u; i < count; ++i) {
      auto* const unit = static_cast<Unit*>(mUnits->At(begin + i));
      if (unit == nullptr) { // the ordinary walk ends here
        out.mKinds[i] = EKind::Visit;
        out.mFlags[i] = RECON_None;
        out.mVisited[i] = nullptr;
        continue;
      }
      const SUnitAnswer answer = LookAtUnit(*mDb, *unit);
      out.mKinds[i] = answer.mKind;
      out.mFlags[i] = answer.mFlags;
      out.mVisited[i] = answer.mBlip;
      if (answer.mKind == EKind::Same || answer.mKind == EKind::Refresh) {
        const auto id = static_cast<std::uint32_t>(answer.mBlip->id_);
        out.mWords[kept] = {4u, id, answer.mDetected, answer.mKept};
        out.mPlaces[kept] = {id, answer.mBlip->mVarDat.mCurTransform.pos_, answer.mBlip};
        ++kept;
      }
    }
  }

  void CReconTickAhead::LogCounts() const
  {
    scfa::Logf(
      "sim_ReconTickAhead: %llu ticks, %llu ended by a script; units: %llu nothing, %llu same, %llu refreshed, %llu "
      "visited (%llu needlessly), %llu not prepared, %llu wrong",
      static_cast<unsigned long long>(mCounts.mTicks),
      static_cast<unsigned long long>(mCounts.mStopped),
      static_cast<unsigned long long>(mCounts.mUnits[0]),
      static_cast<unsigned long long>(mCounts.mUnits[1]),
      static_cast<unsigned long long>(mCounts.mUnits[2]),
      static_cast<unsigned long long>(mCounts.mUnits[3]),
      static_cast<unsigned long long>(mCounts.mNeedless),
      static_cast<unsigned long long>(mCounts.mOrdinary),
      static_cast<unsigned long long>(mCounts.mWrong)
    );
  }
} // namespace moho

#endif
