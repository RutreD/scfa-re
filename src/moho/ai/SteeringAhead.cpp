// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/SteeringAhead.h"

#if SCFA_ARCH_64BIT // sim_SteeringAhead

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <deque>
#include <memory>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include "legacy/algorithms/Sort.h"
#include "moho/ai/CAiSteeringImpl.h"
#include "moho/console/CConCommand.h"
#include "moho/math/GeomQueries.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimSharedField.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/UnitTickStamps.h"
#include "platform/SpinPause.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/profiling/Profiler.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
  bool sim_SteeringAhead = true;
  TConVar<bool> gTConVar_sim_SteeringAhead(
    "sim_SteeringAhead",
    "64-bit: while an army's navigators run, sim workers compute the new paths of its units that need one, and the "
    "looks "
    "for collisions along them. A unit takes them in its turn, and looks as before where another unit's turn came out "
    "otherwise than foreseen (same results). Needs more than one worker (sim_Workers).",
    &sim_SteeringAhead
  );

  bool sim_SteeringAheadCheck = false;
  TConVar<bool> gTConVar_sim_SteeringAheadCheck(
    "sim_SteeringAheadCheck",
    "Checks sim_SteeringAhead: every path and every look taken from a worker is computed again in the unit's turn and "
    "compared bit by bit (STEERAHEAD lines for differences, and the counts when the game ends).",
    &sim_SteeringAheadCheck
  );

  int sim_SteeringAheadMin = 8;
  TConVar<int> gTConVar_sim_SteeringAheadMin(
    "sim_SteeringAheadMin",
    "sim_SteeringAhead starts its workers for an army when its units looked for collisions at least this many times in "
    "the step before.",
    &sim_SteeringAheadMin
  );

  namespace
  {
    /**
     * What a unit's turn will do, as far as its own state shows before the first turn.
     */
    enum class ETurn : std::uint8_t
    {
      Steady,  // goes on along its path, if it has one
      Look,    // a collision is due: if nothing comes of it, the unit looks again along the path it has
      NewPath, // takes a new path and looks along it
      Open     // something else
    };

    /**
     * What came out otherwise than the workers took for granted, by unit.
     */
    enum : std::uint8_t
    {
      kPathChanged = 1u,
      kRecordChanged = 2u,
      kForeseenAnew = 4u // after the navigators: looks that found the unit before are worked out again
    };

    constexpr std::size_t kNotes = 1u << 16;

    /**
     * Two units with the same place only cost a look that was not needed.
     */
    [[nodiscard]] std::uint32_t NoteOf(
      const Unit& unit
    ) noexcept
    {
      const auto id = static_cast<std::uint32_t>(unit.id_);
      return (id ^ (id >> 20u) * 0x1F35u) & (kNotes - 1u);
    }

    /**
     * What a look found for a unit that gives way.
     */
    enum class EFound : std::uint8_t
    {
      Nothing,
      Cleared, // its record named the one that looks, and no longer does
      Contact,
      InTurn // its record changes before: compared in the turn
    };

    struct SHit
    {
      Unit* mUnit;
      std::uint32_t mNote;
      ELookRole mRole;
      EFound mFound;
      bool mCleared = false; // with Contact: the record named the one that looks before
      std::int32_t mTickGate = 0;
      moho::math::Vector3f mPos{};
    };

    struct STurn
    {
      CAiSteeringImpl* mSteering;
      std::uint64_t mOrderKey;
      const CAiPathSpline* mAfterPath; // once its turn is over
      std::uint32_t mAfterNode;
      ETurn mKind;
      bool mSecond;    // foreseen after the navigators
      bool mOtherPath; // the turn made itself a path that was not foreseen
      bool mPathTaken;
      bool mLookTaken;
      bool mAgain; // a unit near the path may have changed its own by then
      // NewPath
      bool mContinues;
      int mPathMode;
      moho::math::Vector3f mDestination;
      std::unique_ptr<CAiPathSpline>* mSpare;
      // Look, NewPath
      std::uint32_t mNode;
      const CAiPathSpline* mPath;
      std::vector<SHit>* mHits;
      std::uint32_t mFirstHit;
      std::uint32_t mHitCount;
      SContactRecord mRecord; // what its own record will say
    };

    /**
     * Turns that got a new waypoint from their navigators, worked out by one worker as far as no other unit counts:
     * the path, and which units are near it.
     */
    struct SEarly
    {
      static constexpr std::size_t kTurns = 4u;
      static constexpr std::int32_t kOpen = -2; // not full, not given out

      std::array<CAiSteeringImpl*, kTurns> mSteerings{}; // null: changed again since
      std::array<STurn, kTurns> mTurns{};
      std::array<std::unique_ptr<CAiPathSpline>, kTurns> mSpares;
      std::vector<SHit> mHits;
      std::size_t mCount = 0u;
      std::int32_t mTicket = kOpen;
      bool mDone = false; // all of it is worked out

      void Run() noexcept;
    };

    /**
     * The steps of the work, each done by all threads that are there before the next one starts.
     */
    enum class EWork : std::uint8_t
    {
      Collect,
      Foresee,
      Sort, // which turns need a path or a look
      Paths,
      LooksEarly, // the units near the path are known
      LooksAgain, // those of the first pass whose units were foreseen anew
      Looks,
      Done
    };
    constexpr std::size_t kWorks = static_cast<std::size_t>(EWork::Done);
    constexpr std::array<std::size_t, kWorks> kGrains{1u, 64u, 1u, 6u, 4u, 16u, 4u};
    constexpr std::size_t kLooksAChunk = kGrains[static_cast<std::size_t>(EWork::Looks)];

    struct SAhead
    {
      const CTaskStage* mStage = nullptr;
      std::uint32_t mFirstSlot = 1u;            // `CAiSteeringImpl::mAheadSlot` of the first turn of this stage
      std::uint32_t mWokenFrom = 0u;            // the turns from here on are of tasks that the navigators woke
      std::array<std::uint32_t, 2> mNextTurn{}; // the next one before and after `mWokenFrom`
      std::int32_t mTick = 0;
      bool mChecks = false;
      bool mSettled = false;     // the navigators have run
      std::vector<STurn> mTurns; // both parts in the order of the walk
      std::vector<std::uint32_t> mPaths;
      std::vector<std::uint32_t> mLooks;
      std::size_t mPathsFrom = 0u; // where those of the running pass start
      std::size_t mLooksFrom = 0u;
      std::size_t mChunksFrom = 0u;
      std::vector<std::uint32_t> mLooksEarly;
      std::deque<std::vector<SHit>> mHits;                // one for each chunk of looks
      std::vector<const CAiSteeringImpl*> mChanged;       // by the navigators
      std::deque<std::unique_ptr<CAiPathSpline>> mSpares; // their places stay when it grows
      std::uint32_t mFirstEarly = 1u; // `CAiSteeringImpl::mAheadEarly` of the first place of this stage
      std::uint32_t mEarlyCount = 0u; // of mEarly in use
      std::vector<std::unique_ptr<SEarly>> mEarly;
      std::array<std::uint8_t, kNotes> mNotes{};
      std::vector<std::uint32_t> mNoted;
      SSteeringAheadCounts mCounts;

      void Note(
        const Unit& unit,
        const std::uint8_t what
      )
      {
        const std::uint32_t note = NoteOf(unit);
        if (mNotes[note] == 0u) {
          mNoted.push_back(note);
        }
        mNotes[note] |= what;
      }

      [[nodiscard]] STurn* TurnOf(
        const CAiSteeringImpl& steering
      ) noexcept
      {
        const std::uint32_t index = steering.mAheadSlot - mFirstSlot;
        return index < mTurns.size() && mTurns[index].mSteering == &steering ? &mTurns[index] : nullptr;
      }
    };
    SAhead sAhead;

    /**
     * Where `steering` is in the work given out early: null and 0 when it is not.
     */
    [[nodiscard]] std::pair<SEarly*, std::size_t> EarlyOf(
      const CAiSteeringImpl& steering
    ) noexcept
    {
      const std::uint32_t index = steering.mAheadEarly - sAhead.mFirstEarly;
      if (index >= sAhead.mEarlyCount * SEarly::kTurns) {
        return {};
      }
      SEarly& early = *sAhead.mEarly[index / SEarly::kTurns];
      const std::size_t place = index % SEarly::kTurns;
      return early.mSteerings[place] == &steering ? std::pair{&early, place} : std::pair<SEarly*, std::size_t>{};
    }

    void FinishEarly() noexcept
    {
      for (std::uint32_t i = 0; i < sAhead.mEarlyCount; ++i) {
        SEarly& early = *sAhead.mEarly[i];
        if (early.mTicket >= 0 && !CSimJobStream::Get().TryDrop(early.mTicket)) {
          CSimJobStream::Get().Finish(early.mTicket);
        }
      }
    }

    [[nodiscard]] bool SameBits(
      const moho::math::Vector3f& a,
      const moho::math::Vector3f& b
    ) noexcept
    {
      return std::memcmp(&a, &b, sizeof(a)) == 0;
    }

    /**
     * Follows `CAiSteeringImpl::DriveToNextWaypoint` as far as the unit's own state decides it. In the first pass a
     * navigator may just give the unit a waypoint: such a turn stays open until `Ready`.
     */
    void Foresee(
      STurn& turn
    ) noexcept
    {
      turn.mOtherPath = false;
      turn.mPathTaken = false;
      turn.mLookTaken = false;
      const CAiSteeringImpl& steering = *turn.mSteering;
      const CAiPathSpline* const path = steering.mPath;
      turn.mKind = ETurn::Steady;
      turn.mAfterPath = path;
      turn.mAfterNode = path != nullptr ? path->mCurrentNodeIndex : 0u;
      if (steering.mMovementLayer == LAYER_Air || steering.mMovementLayer == LAYER_Orbit) {
        return;
      }
      const Unit* const unit = steering.mOwnerUnit;
      const CUnitMotion* const motion = steering.mUnitMotion;
      if (unit == nullptr || motion == nullptr || unit->SimulationRef == nullptr) {
        turn.mKind = ETurn::Open;
        return;
      }
      const bool held = unit->IsUnitState(UNITSTATE_Immobile) || unit->mUnitVarDat.mStunTicks != 0;
      if (motion->mIsBeingPushed != 0 || held || steering.mPausedForStateTransition != 0) {
        // Without a path nothing of that gives it one, or the turn says so at its end.
        turn.mKind = path == nullptr ? ETurn::Steady : ETurn::Open;
        return;
      }
      const SCollisionInfo& record = steering.mCollisionInfo;
      const bool due = record.mCollisionType == COLLISIONTYPE_5 ||
        (record.mCollisionType == COLLISIONTYPE_1 &&
         static_cast<std::int32_t>(unit->SimulationRef->mCurTick) >= record.mTickGate);
      const bool ends = path != nullptr && path->mCurrentNodeIndex + 1u >= path->mNodeCount;
      bool refreshes = SIM_SharedRead(steering.mNeedsWaypointRefresh) != 0; // SimSharedField.h
      refreshes =
        refreshes && SIM_SharedRead(steering.mCurrentWaypointIndex) != SIM_SharedRead(steering.mWaypointCount);
      if (refreshes && !turn.mSecond && !sAhead.mSettled) {
        turn.mKind = ETurn::Open;
        return;
      }
      const bool looks = !unit->IsDead() && !unit->IsBeingBuilt() && !unit->DestroyQueued() &&
        unit->mVarDat.mLayerMask != LAYER_Sub && unit->GetBlueprint() != nullptr;
      turn.mContinues = false;
      turn.mDestination = steering.mDestination;
      if (ends) {
        if (
          refreshes || !looks || moho::math::Vector3f::IsInvalid(steering.mDestination) ||
          unit->IsAtPosition(steering.mDestination)
        ) {
          turn.mKind = ETurn::Open;
          return;
        }
      } else if (refreshes) {
        const int index = steering.mCurrentWaypointIndex;
        if (due || !looks || index < 0 || index >= 4) {
          turn.mKind = ETurn::Open;
          return;
        }
        const moho::math::Vector3f& waypoint = steering.mWaypoints[index];
        if (!moho::math::Vector3f::IsntNaN(&waypoint)) {
          turn.mKind = ETurn::Open;
          return;
        }
        if (!unit->IsAtPosition(waypoint)) {
          turn.mDestination = CAiSteeringImpl::TrySnapPosToWaypoint(steering, index, unit->GetPosition(), 8.0f);
          if (moho::math::Vector3f::IsInvalid(turn.mDestination)) {
            turn.mKind = ETurn::Open;
            return;
          }
          turn.mContinues = true;
        }
      }
      if (ends || turn.mContinues) {
        turn.mKind = ETurn::NewPath;
        turn.mPathMode = steering.GetVal();
        return;
      }
      if (path != nullptr && path->mCurrentNodeIndex < path->mNodeCount) {
        turn.mAfterNode = path->mCurrentNodeIndex + 1u;
      }
      if (due) {
        const bool again = record.mCollisionType == COLLISIONTYPE_1 && path != nullptr && looks &&
          !moho::math::Vector3f::IsInvalid(steering.mDestination);
        turn.mKind = again ? ETurn::Look : ETurn::Open;
        turn.mPath = path;
        turn.mNode = path != nullptr ? path->mCurrentNodeIndex : 0u;
      }
    }

    void MakePath(
      STurn& turn
    )
    {
      CAiPathSpline& spare = **turn.mSpare;
      const CAiPathSpline* const old = turn.mSteering->mPath;
      if (old != nullptr) {
        spare.mContinuation = old->mContinuation;
        spare.mTailWord = old->mTailWord;
      } else {
        spare.mContinuation = CAiPathSpline{}.mContinuation;
        spare.mTailWord = 0u;
      }
      spare.Generate(turn.mSteering->mOwnerUnit, turn.mDestination, turn.mPathMode, turn.mContinues);
      turn.mPath = &spare;
      turn.mNode = 0u;
      turn.mAfterPath = &spare;
      turn.mAfterNode = spare.mNodeCount != 0u ? 1u : 0u;
    }

    [[nodiscard]] SContactRecord RecordOf(
      const CAiSteeringImpl& steering
    ) noexcept
    {
      const SCollisionInfo& info = steering.mCollisionInfo;
      return {info.mUnit.GetObjectPtr(), info.mPos, info.mCollisionType, info.mTickGate};
    }

    /**
     * The way of `unit` when the turn with the place `orderKey` comes. False when nobody knows it yet; `turned` says
     * whether its own turn, before that, touches its collision record.
     */
    [[nodiscard]] bool WayAt(
      const Unit& unit,
      const CAiSteeringImpl& steering,
      const std::uint64_t orderKey,
      SContactSide& way,
      bool& turned
    ) noexcept
    {
      turned = false;
      way.mUnit = &unit;
      if (const STurn* const turn = sAhead.TurnOf(steering); turn != nullptr && turn->mOrderKey < orderKey) {
        way.mPath = turn->mAfterPath;
        way.mNode = turn->mAfterNode;
        turned = turn->mKind != ETurn::Steady;
        return turn->mKind != ETurn::Open;
      }
      way.mPath = steering.mPath;
      way.mNode = steering.mPath != nullptr ? steering.mPath->mCurrentNodeIndex : 0u;
      return true;
    }

    /**
     * Compares the ways of a turn's unit and those found near its path, as `CAiSteeringImpl::CheckCollisions` will.
     */
    void Compare(
      STurn& turn,
      const std::span<SHit> hits
    )
    {
      const CAiSteeringImpl& steering = *turn.mSteering;
      const Unit& owner = *steering.mOwnerUnit;
      const SContactSide own{&owner, turn.mPath, turn.mNode};
      turn.mRecord = {};
      turn.mAgain = false;
      for (SHit& hit : hits) {
        const Unit& unit = *hit.mUnit;
        const CAiSteeringImpl& other = *static_cast<const CAiSteeringImpl*>(unit.AiSteering);
        SContactSide way;
        bool turned = false;
        if (!WayAt(unit, other, turn.mOrderKey, way, turned)) {
          turn.mAgain = true;
          return;
        }
        hit.mRole = STEER_LookRole(owner, unit, way.mPath);
        hit.mFound = EFound::Nothing;
        hit.mCleared = false;
        if (hit.mRole == ELookRole::Yielded) {
          (void)STEER_FindContact(own, way, sAhead.mTick, turn.mRecord);
        } else if (hit.mRole == ELookRole::Yields && turned) {
          hit.mFound = EFound::InTurn;
        } else if (hit.mRole == ELookRole::Yields) {
          SContactRecord record = RecordOf(other);
          hit.mCleared = record.mUnit == &owner;
          if (hit.mCleared) {
            record = {};
            hit.mFound = EFound::Cleared;
          }
          if (STEER_FindContact(way, own, sAhead.mTick, record)) {
            hit.mFound = EFound::Contact;
            hit.mTickGate = record.mTickGate;
            hit.mPos = record.mPos;
          }
        }
      }
    }

    /**
     * Collects the units near the path of a turn.
     */
    void Gather(
      STurn& turn,
      std::vector<SHit>& hits
    )
    {
      turn.mHits = &hits;
      const Unit& owner = *turn.mSteering->mOwnerUnit;
      turn.mFirstHit = static_cast<std::uint32_t>(hits.size());
      const moho::math::Sphere3f sphere{owner.GetPosition(), STEER_LookRadius(owner, turn.mPath)};
      scfa::core::FastVectorN<CollisionResult, 20> found{};
      owner.SimulationRef->mOGrid->ForAllEntitiesIterator(found, ENTITYTYPE_Unit, sphere);
      for (const CollisionResult& result : found) {
        Unit* const unit = result.sourceEntity != nullptr ? result.sourceEntity->IsUnit() : nullptr;
        if (unit != nullptr && !func_IsSourceUnit(2, owner, unit) && unit->AiSteering != nullptr) {
          hits.push_back({.mUnit = unit, .mNote = NoteOf(*unit), .mRole = ELookRole::None, .mFound = EFound::Nothing});
        }
      }
      turn.mHitCount = static_cast<std::uint32_t>(hits.size()) - turn.mFirstHit;
    }

    void Compare(
      STurn& turn
    )
    {
      Compare(turn, std::span(*turn.mHits).subspan(turn.mFirstHit, turn.mHitCount));
    }

    void SEarly::Run() noexcept
    {
      try {
        for (std::size_t i = 0; i < mCount; ++i) {
          STurn& turn = mTurns[i];
          if (turn.mSteering == nullptr) {
            continue;
          }
          Foresee(turn);
          if (turn.mKind == ETurn::NewPath) {
            MakePath(turn);
          }
          if (turn.mKind == ETurn::NewPath || turn.mKind == ETurn::Look) {
            Gather(turn, mHits);
          }
        }
        mDone = true;
      } catch (...) {
        mDone = false; // the second pass does it
      }
    }

    /**
     * After the navigators: whether a look of the first pass still stands, and if not, the look again.
     */
    void LookAgain(
      STurn& turn
    )
    {
      if (turn.mSecond) {
        return; // it has a new look itself
      }
      const std::span hits = std::span(*turn.mHits).subspan(turn.mFirstHit, turn.mHitCount);
      if (std::ranges::any_of(hits, [](const SHit& hit) {
        return (sAhead.mNotes[hit.mNote] & kForeseenAnew) != 0u;
      })) {
        Compare(turn, hits);
      }
    }

    void Write(
      SCollisionInfo& info,
      const SContactRecord& record
    )
    {
      info.mCollisionType = record.mType;
      info.mPos = record.mPos;
      info.mUnit.Set(const_cast<Unit*>(record.mUnit));
      info.mTickGate = record.mTickGate;
    }

    [[nodiscard]] bool SameRecord(
      const SContactRecord& a,
      const SContactRecord& b
    ) noexcept
    {
      return a.mUnit == b.mUnit && SameBits(a.mPos, b.mPos) && a.mType == b.mType && a.mTickGate == b.mTickGate;
    }

    void Differs(
      const CAiSteeringImpl& steering,
      const char* const what
    )
    {
      if (++sAhead.mCounts.mDifferences <= 60u) {
        scfa::Warnf(
          "STEERAHEAD mismatch: unit 0x%08x beat %d: %s",
          static_cast<unsigned>(steering.mOwnerUnit->GetEntityId()),
          sAhead.mTick,
          what
        );
      }
    }

    /**
     * sim_SteeringAheadCheck: what the ordinary look would leave, worked out by value before the one ahead is taken.
     */
    struct SExpected
    {
      explicit SExpected(
        const CAiSteeringImpl& steering
      )
      {
        const Unit& owner = *steering.mOwnerUnit;
        const SContactSide own{&owner, steering.mPath, steering.mPath->mCurrentNodeIndex};
        const moho::math::Sphere3f sphere{owner.GetPosition(), STEER_LookRadius(owner, steering.mPath)};
        scfa::core::FastVectorN<CollisionResult, 20> found{};
        owner.SimulationRef->mOGrid->ForAllEntitiesIterator(found, ENTITYTYPE_Unit, sphere);
        for (const CollisionResult& result : found) {
          Unit* const unit = result.sourceEntity != nullptr ? result.sourceEntity->IsUnit() : nullptr;
          if (unit == nullptr || func_IsSourceUnit(2, owner, unit) || unit->AiSteering == nullptr) {
            continue;
          }
          const CAiSteeringImpl& other = *static_cast<const CAiSteeringImpl*>(unit->AiSteering);
          const CAiPathSpline* const path = other.mPath;
          const SContactSide way{unit, path, path != nullptr ? path->mCurrentNodeIndex : 0u};
          const ELookRole role = STEER_LookRole(owner, *unit, path);
          if (role == ELookRole::Yielded) {
            (void)STEER_FindContact(own, way, sAhead.mTick, mOwn);
          } else if (role == ELookRole::Yields) {
            SContactRecord record = RecordOf(other);
            if (record.mUnit == &owner) {
              record = {};
            }
            (void)STEER_FindContact(way, own, sAhead.mTick, record);
            mOthers.emplace_back(&other, record);
          }
        }
      }

      void Compare(
        const CAiSteeringImpl& steering
      ) const
      {
        if (!SameRecord(RecordOf(steering), mOwn)) {
          Differs(steering, "what it looks out for");
        }
        for (const auto& [other, record] : mOthers) {
          if (!SameRecord(RecordOf(*other), record)) {
            Differs(steering, "what another unit looks out for");
          }
        }
      }

      SContactRecord mOwn;
      std::vector<std::pair<const CAiSteeringImpl*, SContactRecord>> mOthers;
    };

    void AddTurn(
      const CTaskThread& thread,
      const bool second
    )
    {
      if (thread.mTaskTop == nullptr || thread.mPendingFrames > 1) {
        return;
      }
      STurn& turn = sAhead.mTurns.emplace_back();
      turn.mSteering = static_cast<CAiSteeringImpl*>(thread.mTaskTop);
      turn.mOrderKey = thread.mOrderKey;
      turn.mSecond = second;
      turn.mSteering->mAheadSlot = sAhead.mFirstSlot + static_cast<std::uint32_t>(sAhead.mTurns.size() - 1u);
    }

    /**
     * Notes what a turn needs: a path, a look.
     */
    void Sort(
      const std::uint32_t index
    )
    {
      STurn& turn = sAhead.mTurns[index];
      if (turn.mKind == ETurn::NewPath) {
        if (sAhead.mSpares.size() == sAhead.mPaths.size()) {
          sAhead.mSpares.push_back(std::make_unique<CAiPathSpline>());
        }
        turn.mSpare = &sAhead.mSpares[sAhead.mPaths.size()];
        sAhead.mPaths.push_back(index);
      }
      if (turn.mKind == ETurn::NewPath || turn.mKind == ETurn::Look) {
        sAhead.mLooks.push_back(index);
      }
    }

    void MakeRoom()
    {
      const std::size_t chunks =
        sAhead.mChunksFrom + (sAhead.mLooks.size() - sAhead.mLooksFrom + kLooksAChunk - 1u) / kLooksAChunk;
      if (sAhead.mHits.size() < chunks) {
        sAhead.mHits.resize(chunks);
      }
    }

    /**
     * The work of one pass: the threads take it in chunks, and the one that finishes the last chunk of a step opens the
     * next step. Any of them may come late or never.
     */
    class Pass
    {
    public:
      /**
       * Starts with the step `first`; `helpers` more threads than this one may come.
       */
      void Start(
        const EWork first,
        const std::size_t helpers
      )
      {
        for (SStep& step : mSteps) {
          step.mNext.store(0u, std::memory_order_relaxed);
        }
        mFailed.store(false, std::memory_order_relaxed);
        Open(first);
        CSimJobStream& stream = CSimJobStream::Get();
        mHelpers = std::min(helpers, mTickets.size());
        for (std::size_t i = 0; i < mHelpers; ++i) {
          mTickets[i] = stream.Enqueue([](void* const context) {
            static_cast<Pass*>(context)->Run();
          }, this);
        }
        stream.Publish();
        mRuns = true;
      }

      /**
       * Returns when all is done and no other thread is at it. False when some of it failed.
       */
      [[nodiscard]] bool Finish()
      {
        if (!mRuns) {
          return true;
        }
        mRuns = false;
        Run();
        CSimJobStream& stream = CSimJobStream::Get();
        for (std::size_t i = 0; i < mHelpers; ++i) {
          if (!stream.TryDrop(mTickets[i])) {
            stream.Finish(mTickets[i]);
          }
        }
        return !mFailed.load(std::memory_order_relaxed);
      }

    private:
      struct alignas(
        64
      ) SStep
      {
        std::atomic<std::size_t> mNext{0u};
        std::size_t mCount = 0u;
        alignas(64) std::atomic<std::size_t> mLeft{0u};
      };

      /**
       * Opens the first step from `work` on that has anything to do.
       */
      void Open(
        const EWork work
      ) noexcept
      {
        std::size_t index = static_cast<std::size_t>(work);
        for (; index < kWorks; ++index) {
          const std::size_t count = CountOf(static_cast<EWork>(index));
          if (count != 0u) {
            mSteps[index].mCount = count;
            mSteps[index].mLeft.store(count, std::memory_order_relaxed);
            break;
          }
        }
        mNow.store(index, std::memory_order_release);
      }

      [[nodiscard]] static std::size_t CountOf(
        const EWork work
      ) noexcept
      {
        switch (work) {
        case EWork::Foresee:
          return sAhead.mTurns.size();
        case EWork::Paths:
          return sAhead.mPaths.size() - sAhead.mPathsFrom;
        case EWork::LooksEarly:
          return sAhead.mLooksEarly.size();
        case EWork::LooksAgain:
          return sAhead.mLooksFrom;
        case EWork::Looks:
          return sAhead.mLooks.size() - sAhead.mLooksFrom;
        default:
          return 1u;
        }
      }

      void Run() noexcept
      {
        std::uint32_t waits = 0u;
        for (;;) {
          const std::size_t now = mNow.load(std::memory_order_acquire);
          if (now >= kWorks) {
            return;
          }
          SStep& step = mSteps[now];
          const std::size_t grain = kGrains[now];
          const std::size_t begin = step.mNext.fetch_add(grain, std::memory_order_relaxed);
          if (begin >= step.mCount) {
            while (mNow.load(std::memory_order_acquire) == now) {
              if (++waits % 4096u == 0u) {
                std::this_thread::yield(); // the thread at the last chunk may have lost its core
              }
              platform::SpinPause();
            }
            continue;
          }
          const std::size_t end = std::min(begin + grain, step.mCount);
          try {
            if (!mFailed.load(std::memory_order_relaxed)) {
              Do(static_cast<EWork>(now), begin, end);
            }
          } catch (...) {
            mFailed.store(true, std::memory_order_relaxed); // nothing of it is taken: the turns do it all
          }
          if (step.mLeft.fetch_sub(end - begin, std::memory_order_acq_rel) == end - begin) {
            Open(mFailed.load(std::memory_order_relaxed) ? EWork::Done : static_cast<EWork>(now + 1u));
          }
        }
      }

      static void Do(
        const EWork work,
        const std::size_t begin,
        const std::size_t end
      )
      {
        SAhead& ahead = sAhead;
        switch (work) {
        case EWork::Collect: {
          const auto* const last = static_cast<const TDatListItem<CTaskThread, void>*>(&ahead.mStage->mThreads);
          for (const auto* node = last->mNext; node != last; node = node->mNext) {
            AddTurn(*static_cast<const CTaskThread*>(node), false);
          }
          ahead.mWokenFrom = static_cast<std::uint32_t>(ahead.mTurns.size());
          break;
        }
        case EWork::Foresee:
          for (std::size_t i = begin; i < end; ++i) {
            Foresee(ahead.mTurns[i]);
          }
          break;
        case EWork::Sort:
          for (std::uint32_t i = 0; i < ahead.mTurns.size(); ++i) {
            Sort(i);
          }
          MakeRoom();
          break;
        case EWork::Paths:
          for (std::size_t i = begin; i < end; ++i) {
            MakePath(ahead.mTurns[ahead.mPaths[ahead.mPathsFrom + i]]);
          }
          break;
        case EWork::LooksEarly:
          for (std::size_t i = begin; i < end; ++i) {
            Compare(ahead.mTurns[ahead.mLooksEarly[i]]);
          }
          break;
        case EWork::LooksAgain:
          for (std::size_t i = begin; i < end; ++i) {
            LookAgain(ahead.mTurns[ahead.mLooks[i]]);
          }
          break;
        case EWork::Looks: {
          const std::size_t chunk = ahead.mChunksFrom + begin / kLooksAChunk;
          std::vector<SHit>& hits = ahead.mHits[chunk];
          hits.clear();
          for (std::size_t i = begin; i < end; ++i) {
            STurn& turn = ahead.mTurns[ahead.mLooks[ahead.mLooksFrom + i]];
            Gather(turn, hits);
            Compare(turn);
          }
          break;
        }
        case EWork::Done:
          break;
        }
      }

      std::array<SStep, kWorks> mSteps;
      alignas(64) std::atomic<std::size_t> mNow{kWorks};
      std::atomic<bool> mFailed{false};
      std::array<std::int32_t, 16> mTickets{};
      std::size_t mHelpers = 0u;
      bool mRuns = false; // sim thread
    };
    Pass sPass;

    /**
     * How often each stage's units looked in its last walk.
     */
    std::vector<std::pair<const CTaskStage*, std::uint64_t>> sLastLooks;

    [[nodiscard]] std::uint64_t& LastLooks(
      const CTaskStage* const stage
    )
    {
      const auto known = std::ranges::find(sLastLooks, stage, &std::pair<const CTaskStage*, std::uint64_t>::first);
      return known != sLastLooks.end() ? known->second : sLastLooks.emplace_back(stage, 0u).second;
    }

    void ClearNotes() noexcept
    {
      for (const std::uint32_t note : sAhead.mNoted) {
        sAhead.mNotes[note] = 0u;
      }
      sAhead.mNoted.clear();
    }

    /**
     * Starts the work on all turns of `stage` anew.
     */
    void StartAll(
      const CTaskStage& stage,
      const bool settled
    )
    {
      SAhead& ahead = sAhead;
      ClearNotes();
      ahead.mSettled = settled;
      ahead.mStage = &stage;
      ahead.mFirstSlot += static_cast<std::uint32_t>(ahead.mTurns.size());
      ahead.mTurns.clear();
      ahead.mPaths.clear();
      ahead.mLooks.clear();
      ahead.mChanged.clear();
      ahead.mLooksEarly.clear();
      ahead.mFirstEarly += ahead.mEarlyCount * static_cast<std::uint32_t>(SEarly::kTurns);
      ahead.mEarlyCount = 0u;
      ahead.mPathsFrom = 0u;
      ahead.mLooksFrom = 0u;
      ahead.mChunksFrom = 0u;
      sPass.Start(EWork::Collect, static_cast<std::size_t>(CSimWorkerPool::Get().WantedWorkerCount()));
      steering_ahead::gPhase = steering_ahead::EPhase::Navigators;
    }

    /**
     * After the navigators: foresees the turns they changed or woke, and works out what that changes.
     */
    [[nodiscard]] bool SecondPass(
      const CTaskStage& stage
    )
    {
      SAhead& ahead = sAhead;
      FinishEarly();
      if (ahead.mChanged.empty() && stage.mRejoinNext.empty()) {
        return true;
      }
      std::vector<const CTaskThread*> woken(stage.mRejoinNext.begin(), stage.mRejoinNext.end());
      fa::sort(woken.data(), woken.data() + woken.size(), [](const CTaskThread* const a, const CTaskThread* const b) {
        return a->mOrderKey < b->mOrderKey;
      });
      for (const CTaskThread* const thread : woken) {
        AddTurn(*thread, true);
      }
      ahead.mPathsFrom = ahead.mPaths.size();
      ahead.mLooksFrom = ahead.mLooks.size();
      ahead.mChunksFrom = (ahead.mLooksFrom + kLooksAChunk - 1u) / kLooksAChunk;
      const auto foresee = [](const std::uint32_t index) {
        STurn& turn = sAhead.mTurns[index];
        if (const auto [early, place] = EarlyOf(*turn.mSteering); early != nullptr && early->mDone) {
          const std::uint64_t orderKey = turn.mOrderKey;
          turn = early->mTurns[place];
          turn.mOrderKey = orderKey;
          if (turn.mKind == ETurn::NewPath || turn.mKind == ETurn::Look) {
            sAhead.mLooksEarly.push_back(index);
            sAhead.mCounts.mPaths += turn.mKind == ETurn::NewPath ? 1u : 0u;
          }
        } else {
          turn.mSecond = true;
          Foresee(turn);
          Sort(index);
        }
        if (const Unit* const unit = turn.mSteering->mOwnerUnit; unit != nullptr) {
          sAhead.Note(*unit, kForeseenAnew);
        }
      };
      for (std::uint32_t i = ahead.mWokenFrom; i < ahead.mTurns.size(); ++i) {
        foresee(i);
      }
      for (const CAiSteeringImpl* const steering : ahead.mChanged) {
        const STurn* const turn = ahead.TurnOf(*steering);
        if (turn == nullptr) {
          if (steering->mOwnerUnit != nullptr) {
            ahead.Note(*steering->mOwnerUnit, kForeseenAnew);
          }
        } else if (!turn->mSecond) {
          foresee(static_cast<std::uint32_t>(turn - ahead.mTurns.data()));
        }
      }
      MakeRoom();
      const std::size_t work =
        ahead.mLooks.size() - ahead.mLooksFrom + ahead.mLooksEarly.size() / 2u + ahead.mLooksFrom / 8u;
      sPass.Start(
        EWork::Paths, std::min(static_cast<std::size_t>(CSimWorkerPool::Get().WantedWorkerCount()), work / 4u)
      );
      return sPass.Finish();
    }
  } // namespace

  void STEER_ReportAhead()
  {
    const SSteeringAheadCounts& counts = sAhead.mCounts;
    if (counts.mStages == 0u) {
      return;
    }
    scfa::Logf(
      "sim_SteeringAhead: %llu stages, %llu of %llu paths taken; %llu of %llu looks taken and %llu from the units they "
      "found, %llu pairs compared in the turn",
      static_cast<unsigned long long>(counts.mStages),
      static_cast<unsigned long long>(counts.mPathsTaken),
      static_cast<unsigned long long>(counts.mPaths),
      static_cast<unsigned long long>(counts.mLooksTaken),
      static_cast<unsigned long long>(counts.mLooks),
      static_cast<unsigned long long>(counts.mLooksAgain),
      static_cast<unsigned long long>(counts.mPairsAgain)
    );
    if (counts.mChecked != 0u) {
      scfa::Logf(
        "STEERAHEAD %llu checked, %llu differences",
        static_cast<unsigned long long>(counts.mChecked),
        static_cast<unsigned long long>(counts.mDifferences)
      );
    }
  }

  const SSteeringAheadCounts& STEER_AheadCounts() noexcept
  {
    return sAhead.mCounts;
  }

  SteeringAheadStage::SteeringAheadStage(
    const CTaskStage* const steerings,
    Sim* const sim
  )
    : mStage(steerings)
    , mLooksBefore(steering_ahead::gLooks)
  {
    if (
      !sim_SteeringAhead || steerings == nullptr || sim == nullptr || !CSimWorkerPool::ParallelEnabled() ||
      CSimWorkerPool::Get().WantedWorkerCount() < 2u || sim->mOGrid == nullptr || sim->IsSyncLogOn() ||
      LastLooks(steerings) < static_cast<std::uint64_t>(std::max(sim_SteeringAheadMin, 1))
    ) {
      return;
    }
    SAhead& ahead = sAhead;
    if (sim_SteeringAheadCheck && ahead.mTick / 100 != static_cast<std::int32_t>(sim->mCurTick) / 100) {
      STEER_ReportAhead();
    }
    ahead.mTick = static_cast<std::int32_t>(sim->mCurTick);
    ahead.mChecks = sim_SteeringAheadCheck;
    StartAll(*steerings, false);
  }

  void SteeringAheadStage::Ready()
  {
    using steering_ahead::EPhase;
    const bool started = steering_ahead::gPhase == EPhase::Navigators;
    if (started || (mStage != nullptr && sAhead.mStage == mStage)) {
      SCFA_PROFILE_ZONE_NAMED("Army::SteeringAhead");
      if (!started) {
        StartAll(*mStage, true); // abandoned: all of it once more
      }
      const bool done = sPass.Finish() && SecondPass(*mStage);
      steering_ahead::gPhase = done ? EPhase::Walk : EPhase::None;
      SAhead& ahead = sAhead;
      ahead.mNextTurn = {0u, ahead.mWokenFrom};
      if (done) {
        ++ahead.mCounts.mStages;
        ahead.mCounts.mPaths += ahead.mPaths.size();
        ahead.mCounts.mLooks += ahead.mLooks.size() + ahead.mLooksEarly.size();
      }
    }
    mLooksBefore = steering_ahead::gLooks;
  }

  SteeringAheadStage::~SteeringAheadStage()
  {
    steering_ahead::gPhase = steering_ahead::EPhase::None;
    (void)sPass.Finish(); // only when something was thrown
    sAhead.mStage = nullptr;
    ClearNotes();
    if (mStage != nullptr) {
      LastLooks(mStage) = steering_ahead::gLooks - mLooksBefore;
    }
  }

  void steering_ahead::Abandon() noexcept
  {
    (void)sPass.Finish();
    FinishEarly();
    gPhase = EPhase::None;
  }

  void steering_ahead::Changes(
    const CAiSteeringImpl& steering,
    const bool wait
  )
  {
    if (wait && !sPass.Finish()) {
      Abandon();
      return;
    }
    if (const auto [early, place] = EarlyOf(steering); early != nullptr) {
      if (early->mTicket >= 0) {
        CSimJobStream::Get().Finish(early->mTicket);
      } else if (early->mTicket == SEarly::kOpen) {
        early->mTurns[place].mSteering = nullptr;
      }
      early->mSteerings[place] = nullptr;
    }
    if (steering.mMovementLayer != LAYER_Air && steering.mMovementLayer != LAYER_Orbit) {
      sAhead.mChanged.push_back(&steering);
    }
  }

  void steering_ahead::WaypointsSet(
    CAiSteeringImpl& steering
  )
  {
    SAhead& ahead = sAhead;
    if (steering.mMovementLayer == LAYER_Air || steering.mMovementLayer == LAYER_Orbit) {
      return;
    }
    if (ahead.mEarlyCount == 0u || ahead.mEarly[ahead.mEarlyCount - 1u]->mTicket != SEarly::kOpen) {
      if (ahead.mEarly.size() == ahead.mEarlyCount) {
        ahead.mEarly.push_back(std::make_unique<SEarly>());
        for (std::unique_ptr<CAiPathSpline>& spare : ahead.mEarly.back()->mSpares) {
          spare = std::make_unique<CAiPathSpline>();
        }
      }
      SEarly& next = *ahead.mEarly[ahead.mEarlyCount++];
      next.mHits.clear();
      next.mCount = 0u;
      next.mTicket = SEarly::kOpen;
      next.mDone = false;
    }
    SEarly& early = *ahead.mEarly[ahead.mEarlyCount - 1u];
    const std::size_t place = early.mCount++;
    early.mSteerings[place] = &steering;
    early.mTurns[place] = {};
    early.mTurns[place].mSteering = &steering;
    early.mTurns[place].mSpare = &early.mSpares[place];
    early.mTurns[place].mSecond = true;
    steering.mAheadEarly =
      ahead.mFirstEarly + static_cast<std::uint32_t>((ahead.mEarlyCount - 1u) * SEarly::kTurns + place);
    if (early.mCount == SEarly::kTurns) {
      CSimJobStream& stream = CSimJobStream::Get();
      early.mTicket = stream.Enqueue([](void* const context) {
        static_cast<SEarly*>(context)->Run();
      }, &early);
      stream.Publish();
    }
  }

  void steering_ahead::TurnBegins(
    const CAiSteeringImpl& steering
  ) noexcept
  {
    const STurn* const turn = sAhead.TurnOf(steering);
    if (turn == nullptr) {
      return;
    }
    // A turn that was foreseen and did not come left its path as it was.
    const auto index = static_cast<std::uint32_t>(turn - sAhead.mTurns.data());
    for (std::size_t part = 0u; part < 2u; ++part) {
      const std::size_t end = part == 0u ? sAhead.mWokenFrom : sAhead.mTurns.size();
      std::uint32_t& next = sAhead.mNextTurn[part];
      for (; next < end && sAhead.mTurns[next].mOrderKey < turn->mOrderKey; ++next) {
        if (const Unit* const unit = sAhead.mTurns[next].mSteering->mOwnerUnit; unit != nullptr) {
          sAhead.Note(*unit, kPathChanged | kRecordChanged);
        }
      }
      next += next == index ? 1u : 0u;
    }
  }

  void steering_ahead::TurnEnds(
    const CAiSteeringImpl& steering
  ) noexcept
  {
    if (steering.mOwnerUnit == nullptr) {
      return;
    }
    const STurn* const turn = sAhead.TurnOf(steering);
    const CAiPathSpline* const path = steering.mPath;
    if (
      turn == nullptr || turn->mOtherPath || path != turn->mAfterPath ||
      (path != nullptr && path->mCurrentNodeIndex != turn->mAfterNode)
    ) {
      sAhead.Note(*steering.mOwnerUnit, kPathChanged);
    }
  }

  void steering_ahead::RecordChanged(
    const Unit& unit
  ) noexcept
  {
    sAhead.Note(unit, kRecordChanged);
    if (gPhase == EPhase::Navigators && unit.AiSteering != nullptr) {
      Changes(*static_cast<const CAiSteeringImpl*>(unit.AiSteering), false);
    }
  }

  bool steering_ahead::TakePath(
    CAiSteeringImpl& steering,
    const int pathMode,
    const moho::math::Vector3f& destination,
    const bool continues
  )
  {
    STurn* const turn = sAhead.TurnOf(steering);
    if (turn == nullptr) {
      return false;
    }
    if (
      turn->mOtherPath || turn->mKind != ETurn::NewPath || turn->mPathTaken || turn->mPathMode != pathMode ||
      turn->mContinues != continues || !SameBits(turn->mDestination, destination)
    ) {
      turn->mOtherPath = true;
      return false;
    }
    turn->mPathTaken = true;
    UNIT_NoteOwnInput(*steering.mOwnerUnit); // as in `CAiPathSpline::Generate`
    std::unique_ptr<CAiPathSpline>& spare = *turn->mSpare;
    CAiPathSpline* const old = std::exchange(steering.mPath, spare.release());
    spare.reset(old);
    ++sAhead.mCounts.mPathsTaken;
    if (sAhead.mChecks) [[unlikely]] {
      ++sAhead.mCounts.mChecked;
      const CAiPathSpline& taken = *steering.mPath;
      old->Generate(steering.mOwnerUnit, destination, pathMode, continues);
      if (
        old->mNodeCount != taken.mNodeCount || old->nodes.size() != taken.nodes.size() ||
        old->mPathType != taken.mPathType || old->mCurrentNodeIndex != taken.mCurrentNodeIndex ||
        old->mTailWord != taken.mTailWord ||
        std::memcmp(&old->mContinuation, &taken.mContinuation, sizeof(SContinueInfo)) != 0 ||
        std::memcmp(old->nodes.begin(), taken.nodes.begin(), taken.nodes.size() * sizeof(CPathPoint)) != 0
      ) {
        Differs(steering, "its path");
      }
    }
    return true;
  }

  bool steering_ahead::TakeLook(
    CAiSteeringImpl& steering
  )
  {
    STurn* const turn = sAhead.TurnOf(steering);
    if (
      turn == nullptr || turn->mLookTaken || turn->mOtherPath ||
      (turn->mKind != ETurn::NewPath && turn->mKind != ETurn::Look) || steering.mPath == nullptr ||
      steering.mPath != turn->mPath || steering.mPath->mCurrentNodeIndex != turn->mNode
    ) {
      return false;
    }
    turn->mLookTaken = true;
    Unit& owner = *steering.mOwnerUnit;
    const SHit* const first = turn->mHits->data() + turn->mFirstHit;
    const SHit* const last = first + turn->mHitCount;
    std::uint8_t changed = turn->mAgain ? kPathChanged : 0u;
    for (const SHit* hit = first; hit != last; ++hit) {
      changed |= sAhead.mNotes[hit->mNote];
    }
    if ((changed & kPathChanged) != 0u) {
      ++sAhead.mCounts.mLooksAgain;
      scfa::core::FastVectorN<Unit*, 32> units;
      for (const SHit* hit = first; hit != last; ++hit) {
        units.PushBack(hit->mUnit);
      }
      STEER_NoteRecord(owner);
      ResetCollisionInfo(steering.mCollisionInfo);
      STEER_LookAmong(steering, units.begin(), units.size());
      return true;
    }

    std::unique_ptr<SExpected> expected;
    if (sAhead.mChecks) [[unlikely]] {
      expected = std::make_unique<SExpected>(steering);
    }
    ++sAhead.mCounts.mLooksTaken;
    ResetCollisionInfo(steering.mCollisionInfo);
    if (turn->mRecord.mUnit != nullptr) {
      Write(steering.mCollisionInfo, turn->mRecord);
      AI_WakeSteering(&owner);
    }
    for (const SHit* hit = first; hit != last; ++hit) {
      if (hit->mRole != ELookRole::Yields) {
        continue;
      }
      if (hit->mFound == EFound::InTurn || (sAhead.mNotes[hit->mNote] & kRecordChanged) != 0u) {
        ++sAhead.mCounts.mPairsAgain;
        STEER_LookAmong(steering, &hit->mUnit, 1u);
        continue;
      }
      if (hit->mFound == EFound::Nothing) {
        continue;
      }
      SCollisionInfo& info = static_cast<CAiSteeringImpl*>(hit->mUnit->AiSteering)->mCollisionInfo;
      sAhead.Note(*hit->mUnit, kRecordChanged);
      if (hit->mCleared) {
        ResetCollisionInfo(info);
      }
      if (hit->mFound == EFound::Contact) {
        Write(info, {&owner, hit->mPos, COLLISIONTYPE_1, hit->mTickGate});
        AI_WakeSteering(hit->mUnit);
      }
    }
    sAhead.Note(owner, kRecordChanged);
    if (expected) [[unlikely]] {
      ++sAhead.mCounts.mChecked;
      expected->Compare(steering);
    }
    return true;
  }
} // namespace moho

#endif
