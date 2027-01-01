// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/animation/PoseJobs.h"

#include <cstddef>
#include <cstring>
#include <cstdint>
#include <new>
#include <type_traits>
#include <typeinfo>
#include <vector>

#include "scfa/core/profiling/Profiler.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaCallGate.h"
#include "moho/ai/CAimManipulator.h"
#include "moho/ai/CBuilderArmManipulator.h"
#include "moho/ai/EEconResourceTypeInfo.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAnimationManipulator.h"
#include "moho/animation/CRotateManipulator.h"
#include "moho/animation/CSlaveManipulator.h"
#include "moho/animation/CSlideManipulator.h"
#include "moho/animation/CStorageManipulator.h"
#include "moho/animation/CThrustManipulator.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/collision/CCollisionManipulator.h"
#include "moho/console/CConCommand.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CEconomy.h"
#include "moho/sim/SimBlockLane.h"
#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"

namespace moho
{
  bool sim_ParallelPose = true;
  TConVar<bool> gTConVar_sim_ParallelPose(
    "sim_ParallelPose",
    "Unit pose updates whose manipulators touch only their own unit run on sim workers (when "
    "sim_Workers > 0); same poses, same order of everything else.",
    &sim_ParallelPose
  );

  bool sim_PoseKindFast = true;
  TConVar<bool> gTConVar_sim_PoseKindFast(
    "sim_PoseKindFast",
    "64-bit, with sim_PoseSteadySkip: before an aim or builder arm manipulator runs, what it will write into the pose "
    "is read from its branches alone, without predicting its tracking step (same value).",
    &sim_PoseKindFast
  );
  bool sim_PoseKindFastCheck = false;
  TConVar<bool> gTConVar_sim_PoseKindFastCheck(
    "sim_PoseKindFastCheck",
    "With sim_PoseKindFast: also predict the step as before and log POSEKINDFAST mismatch lines when the two kinds "
    "differ.",
    &sim_PoseKindFastCheck
  );

  bool sim_ParallelPoseQuietAim = true;
  TConVar<bool> gTConVar_sim_ParallelPoseQuietAim(
    "sim_ParallelPoseQuietAim",
    "With sim_ParallelPose, a unit with an aim or builder arm manipulator is also queued on ticks where "
    "that manipulator has no target and starts or stops no tracking script (same poses).",
    &sim_ParallelPoseQuietAim
  );

#if SCFA_ARCH_64BIT
  bool sim_ParallelPoseBinaryLane = true;
  TConVar<bool> gTConVar_sim_ParallelPoseBinaryLane(
    "sim_ParallelPoseBinaryLane",
    "64-bit, with sim_ParallelPose: units with an 11-bone pose are queued too (same poses).",
    &sim_ParallelPoseBinaryLane
  );

  bool sim_PoseQueueKept = true;
  TConVar<bool> gTConVar_sim_PoseQueueKept(
    "sim_PoseQueueKept",
    "64-bit, with sim_ParallelPoseQuietAim: that every manipulator of a unit can run in a pose job, now and until "
    "something wakes the actor, is kept instead of asked of each one at every step (same poses).",
    &sim_PoseQueueKept
  );
  bool sim_PoseQueueKeptCheck = false;
  TConVar<bool> gTConVar_sim_PoseQueueKeptCheck(
    "sim_PoseQueueKeptCheck",
    "With sim_PoseQueueKept: ask the manipulators as well and log POSEKEPT mismatch lines when an answer differs.",
    &sim_PoseQueueKeptCheck
  );
#endif

  bool sim_ParallelPoseBuilderArm = true;
  TConVar<bool> gTConVar_sim_ParallelPoseBuilderArm(
    "sim_ParallelPoseBuilderArm",
    "With sim_ParallelPoseQuietAim, a unit whose builder arm has a target is queued too when the unit's script does "
    "nothing as the arm starts or stops turning (same poses).",
    &sim_ParallelPoseBuilderArm
  );

  namespace
  {
    /**
     * Pose jobs held at once; at this many the stream is finished and started again. A heavy
     * 12-player beat queues ~1,800 between closes; small enough that the jobs and the ticket table
     * (128 KB) stay in cache, since every queued update looks its actor up.
     */
    constexpr std::size_t kJobCapacity = 1u << 12;
    /**
     * Actor -> ticket table, open addressing; twice the job capacity keeps probes short.
     */
    constexpr std::size_t kTableSize = kJobCapacity * 2u;

    struct SPoseJob
    {
      CAniActor* mActor = nullptr;
      VTransform mTransform{};
      SPoseJobInputs mInputs{};
    };

    struct STicketEntry
    {
      const CAniActor* mActor = nullptr;
      std::int32_t mTicket = 0;
    };

    struct SPoseJobs
    {
      std::vector<SPoseJob> mJobs = std::vector<SPoseJob>(kJobCapacity);
      std::size_t mJobCount = 0;
      std::vector<STicketEntry> mTable = std::vector<STicketEntry>(kTableSize);
      std::vector<std::size_t> mUsedSlots; // table entries to clear
      bool mGateSet = false;

      std::uint64_t mQueued = 0;
      std::uint64_t mInline = 0;
      std::uint64_t mStages = 0;

      /**
       * Jobs the sim thread ran or waited for, by who asked: a pose reader, an engine call from Lua
       * (the gate), or a close (end of stage A, a Lua collection, the stream full).
       */
      std::uint64_t mReaderTaken = 0;
      std::uint64_t mGateTaken = 0;
      std::uint64_t mCloseTaken = 0;
    } sPoseJobs;

    /**
     * Jobs the sim thread has stolen or waited for so far.
     */
    [[nodiscard]] std::uint64_t TakenBySimThread() noexcept
    {
      const CSimJobStream::SStats& stats = CSimJobStream::Get().Stats();
      return stats.mStolen + stats.mWaited;
    }

    thread_local const SPoseJobInputs* tJobInputs = nullptr;

    [[nodiscard]] std::size_t SlotOf(
      const CAniActor* const actor
    ) noexcept
    {
      const auto bits = reinterpret_cast<std::uintptr_t>(actor);
      return static_cast<std::size_t>((bits >> 4) * 0x9E3779B97F4A7C15ull) & (kTableSize - 1u);
    }

    [[nodiscard]] STicketEntry* FindEntry(
      const CAniActor* const actor
    ) noexcept
    {
      for (std::size_t slot = SlotOf(actor);; slot = (slot + 1u) & (kTableSize - 1u)) {
        STicketEntry& entry = sPoseJobs.mTable[slot];
        if (entry.mActor == actor) {
          return &entry;
        }
        if (entry.mActor == nullptr) {
          return nullptr;
        }
      }
    }

    void RememberTicket(
      const CAniActor* const actor,
      const std::int32_t ticket
    )
    {
      for (std::size_t slot = SlotOf(actor);; slot = (slot + 1u) & (kTableSize - 1u)) {
        STicketEntry& entry = sPoseJobs.mTable[slot];
        if (entry.mActor == actor) {
          entry.mTicket = ticket;
          return;
        }
        if (entry.mActor == nullptr) {
          entry.mActor = actor;
          entry.mTicket = ticket;
          sPoseJobs.mUsedSlots.push_back(slot);
          return;
        }
      }
    }

    void RunPoseJob(
      void* const context
    )
    {
      const SPoseJob& job = *static_cast<const SPoseJob*>(context);
      tJobInputs = &job.mInputs;
      job.mActor->UpdateManipulators(job.mTransform);
      tJobInputs = nullptr;
    }

    /**
     * Finishes every queued job, releases the workers, forgets the tickets.
     */
    void CloseStream()
    {
      const std::uint64_t taken = TakenBySimThread();
      CSimJobStream::Get().Close();
      sPoseJobs.mCloseTaken += TakenBySimThread() - taken;
      for (const std::size_t slot : sPoseJobs.mUsedSlots) {
        sPoseJobs.mTable[slot] = STicketEntry{};
      }
      sPoseJobs.mUsedSlots.clear();
      sPoseJobs.mJobCount = 0;
      if (sPoseJobs.mGateSet) {
        LUA_SetCallGate(nullptr);
        sPoseJobs.mGateSet = false;
      }
    }

    /**
     * Lua reaches engine state only through C functions and finalizers: queued pose updates finish first. A collection
     * (null) also releases the workers, so its parallel mark and sweep can use them.
     */
    void PoseJobsGate(
      const LuaCFunctionPtr function
    )
    {
      if (function == nullptr) {
        CloseStream();
        return;
      }
      if (!LUA_IsLibraryCFunction(function)) {
        const std::uint64_t taken = TakenBySimThread();
        CSimJobStream::Get().FinishAll();
        sPoseJobs.mGateTaken += TakenBySimThread() - taken;
      }
    }

    /**
     * Engine calls from Lua finish the queued updates first from now on.
     */
    void SetGate()
    {
      if (!sPoseJobs.mGateSet) {
        LUA_SetCallGate(&PoseJobsGate);
        sPoseJobs.mGateSet = true;
      }
    }

    /**
     * Rotate, Slide, Slave, Animation and Storage read their own pose plus the inputs SPoseJobInputs copies; Aim and
     * BuilderArm do on the ticks `IsPoseJobQuiet` accepts; any other manipulator reads other units or calls Lua.
     */
    [[nodiscard]] bool IsOwnPoseManipulator(
      const IAniManipulator& manipulator
    ) noexcept
    {
      // Descriptor addresses, not type_info::operator==, which falls back to strcmp on the names
      // for every type that differs (__std_type_info_compare). The exe holds one descriptor per
      // type; were there a second, the answer would be "no" and the unit would update serially.
      const std::type_info* const type = &typeid(manipulator);
      return type == &typeid(CRotateManipulator) || type == &typeid(CSlideManipulator) ||
        type == &typeid(CSlaveManipulator) || type == &typeid(CAnimationManipulator) ||
        type == &typeid(CStorageManipulator);
    }

    /**
     * Set by this thread's last CanQueue walk: the unit walked; whether the actor has a
     * storage manipulator, the one reader of the army economy inputs; its aim manipulators; its builder's aim target.
     */
    thread_local const Unit* sQueueUnit = nullptr;
    thread_local bool sSawStorage = false;
    thread_local std::uint32_t sAimCount = 0;
    thread_local SPoseJobAim sAims[kPoseJobMaxAims]{};
    thread_local moho::math::Vector3f sBuilderAim{};
    thread_local std::uint8_t sKept = 0u;  // sim_PoseQueueKept: what the walk found so far; 0: nothing to keep
    thread_local bool sAimsAtRest = false; // answered from what was kept, so sAims is empty

    /**
     * sim_PoseQueueKept: one more manipulator of the walk, with its bit; once one's answer may change, nothing is
     * kept.
     */
    void KeepAnswer(
      const std::uint8_t bit,
      const bool staysSo
    ) noexcept
    {
      if (sKept != 0u) {
        sKept = staysSo ? static_cast<std::uint8_t>(sKept | bit) : std::uint8_t{0};
      }
    }

    /**
     * A manipulator no thread waits on, of an own-pose type or quiet this tick.
     */
    [[nodiscard]] bool IsQueueable(
      const IAniManipulator& manipulator
    )
    {
      if (manipulator.mWaitLinks.mNext != &manipulator.mWaitLinks) {
        return false;
      }
      const std::type_info* const type = &typeid(manipulator);
      if (type == &typeid(CStorageManipulator)) {
        sSawStorage = true;
        KeepAnswer(CAniActor::kPoseQueueStorage, true);
        return true;
      }
      if (!sim_ParallelPoseQuietAim) {
        return IsOwnPoseManipulator(manipulator);
      }
      if (type == &typeid(CAimManipulator)) {
        if (sAimCount == kPoseJobMaxAims) {
          return false;
        }
        SPoseJobAim& aim = sAims[sAimCount];
        aim.mManipulator = static_cast<const CAimManipulator*>(&manipulator);
        if (!aim.mManipulator->IsPoseJobQuiet(*sQueueUnit, aim.mTargetSet)) {
          return false;
        }
        ++sAimCount;
        KeepAnswer(
          CAniActor::kPoseQueueAim, sKept != 0u && !aim.mTargetSet && aim.mManipulator->IsPoseJobAtRest(*sQueueUnit)
        );
        return true;
      }
      if (type == &typeid(CBuilderArmManipulator)) {
        const auto& arm = static_cast<const CBuilderArmManipulator&>(manipulator);
        if (sim_ParallelPoseBuilderArm && sQueueUnit->AiBuilder != nullptr && !sQueueUnit->IsDead()) {
          sBuilderAim = sQueueUnit->AiBuilder->BuilderGetAimTarget();
          if (!(sBuilderAim == moho::math::Vector3f::ZERO)) {
            sKept = 0u;
            return arm.IsPoseJobSilent(*sQueueUnit);
          }
        }
        KeepAnswer(CAniActor::kPoseQueueArm, sKept != 0u && arm.IsPoseJobAtRest(*sQueueUnit));
        return arm.IsPoseJobQuiet(*sQueueUnit);
      }
      return IsOwnPoseManipulator(manipulator);
    }

#if SCFA_ARCH_64BIT
    /**
     * sim_PoseQueueKeptCheck: the walk again, which must say yes, with no aim target and no storage missed.
     */
    void CheckKept(
      const CAniActor& actor,
      const std::uint8_t kept
    )
    {
      const bool queueable = actor.AllEnabledManipulators(&IsQueueable);
      bool targets = false;
      for (std::uint32_t i = 0; i < sAimCount; ++i) {
        targets = targets || sAims[i].mTargetSet;
      }
      static std::uint64_t sChecked = 0u;
      static std::uint64_t sMismatched = 0u;
      const bool mismatch = !queueable || targets || (sSawStorage && (kept & CAniActor::kPoseQueueStorage) == 0u);
      sMismatched += mismatch ? 1u : 0u;
      if (++sChecked % (1u << 18u) == 0u) {
        scfa::Logf(
          "sim_PoseQueueKept: %llu answers checked, %llu mismatched",
          static_cast<unsigned long long>(sChecked),
          static_cast<unsigned long long>(sMismatched)
        );
      }
      if (mismatch && sMismatched <= 30u) {
        scfa::Warnf(
          "POSEKEPT mismatch: unit 0x%08x kept %u, queueable %d, targets %d",
          static_cast<unsigned>(sQueueUnit->GetEntityId()),
          static_cast<unsigned>(kept),
          queueable ? 1 : 0,
          targets ? 1 : 0
        );
      }
    }
#endif

    /**
     * Whether every enabled manipulator can run in a pose job. A worker that plans ahead asks too, so this only reads
     * the actor; the unit's turn keeps the answer that is left in sKept (KeepPoseAnswer).
     */
    [[nodiscard]] bool CanQueue(
      const Unit& unit
    )
    {
      sQueueUnit = &unit;
      sSawStorage = false;
      sBuilderAim = moho::math::Vector3f::ZERO;
#if SCFA_ARCH_64BIT
      if (!sim_ParallelPoseBinaryLane && unit.AniActor->mPoseInBinaryLane) {
        sKept = 0u;
        return false;
      }
#else
      // An 11-bone pose update takes memory a later formation can get, so it stays on the sim thread.
      if (
        const CAniPose* const pose = unit.AniActor->mPose.get();
        pose != nullptr && pose->mBones.size() == CAniPoseBoneArray::kBinaryLaneBones
      ) {
        return false;
      }
#endif
      sAimCount = 0;
      sAimsAtRest = false;
#if SCFA_ARCH_64BIT
      // Added in our engine implementation (sim_PoseQueueKept): the answer of an earlier walk. Whatever could change it
      // wakes the actor, but for the builder's target.
      const CAniActor& actor = *unit.AniActor;
      const std::uint8_t kept = (sim_PoseQueueKept && sim_ParallelPoseQuietAim) ? actor.mPoseQueueKept : 0u;
      if (kept != 0u) {
        const bool armMoves = (kept & CAniActor::kPoseQueueArm) != 0u && unit.AiBuilder != nullptr &&
          !(unit.AiBuilder->BuilderGetAimTarget() == moho::math::Vector3f::ZERO);
        if (!armMoves) {
          sKept = kept;
          sSawStorage = (kept & CAniActor::kPoseQueueStorage) != 0u;
          sAimsAtRest = true;
          return true;
        }
      }
      sKept = CAniActor::kPoseQueueYes;
      if (!actor.AllEnabledManipulators(&IsQueueable)) {
        sKept = 0u;
        return false;
      }
      return true;
#else
      return unit.AniActor->AllEnabledManipulators(&IsQueueable);
#endif
    }

#if SCFA_ARCH_64BIT
    /**
     * sim_PoseQueueKept, in the unit's turn: `answer` (sKept of a CanQueue walk) is kept until something wakes the
     * actor. One that came from what was kept already stays, and is only checked.
     */
    void KeepPoseAnswer(
      const Unit& unit,
      const std::uint8_t answer,
      const bool wasKept
    )
    {
      if (!wasKept) {
        unit.AniActor->mPoseQueueKept = answer;
      } else if (sim_PoseQueueKeptCheck) {
        sQueueUnit = &unit;
        sSawStorage = false;
        sAimCount = 0;
        CheckKept(*unit.AniActor, answer);
      }
    }

    /**
     * sim_PoseSleep: what `unit`'s actor's steady tests read of it (SPoseSleepInputs); zeros for a missing motion or
     * builder, whose readers then change nothing.
     */
    void CaptureSleepInputs(
      const Unit& unit,
      SPoseSleepInputs& inputs
    )
    {
      inputs.mTransform = unit.GetTransform();
      inputs.mLastOrient = unit.mVarDat.mLastTransform.orient_;
      inputs.mVelocity = unit.GetVelocity();
      if (unit.UnitMotion != nullptr) {
        inputs.mMotionForce = unit.UnitMotion->mForce;
        inputs.mMotionYawTorque = unit.UnitMotion->mTorque.y;
      }
      if (unit.AiBuilder != nullptr) {
        inputs.mBuilderAim = unit.AiBuilder->BuilderGetAimTarget();
        inputs.mBuilderOnTarget = unit.AiBuilder->BuilderGetOnTarget();
      }
      inputs.mUnitBits = POSE_SleepUnitBits(unit.IsDead(), unit.mUnitVarDat.mStunTicks != 0, unit.IsBeingBuilt());
    }

    /**
     * Bit for bit, as the steady tests compare: a sign of zero or a NaN payload that changed counts.
     */
    [[nodiscard]] bool SameSleepInputs(
      const SPoseSleepInputs& a,
      const SPoseSleepInputs& b
    ) noexcept
    {
      return std::memcmp(&a.mTransform, &b.mTransform, sizeof(VTransform)) == 0 &&
        std::memcmp(&a.mLastOrient, &b.mLastOrient, sizeof(moho::math::Quaternionf)) == 0 &&
        std::memcmp(&a.mVelocity, &b.mVelocity, sizeof(moho::math::Vector3f)) == 0 &&
        std::memcmp(&a.mMotionForce, &b.mMotionForce, sizeof(moho::math::Vector3f)) == 0 &&
        std::memcmp(&a.mMotionYawTorque, &b.mMotionYawTorque, sizeof(float)) == 0 &&
        std::memcmp(&a.mBuilderAim, &b.mBuilderAim, sizeof(moho::math::Vector3f)) == 0 && a.mUnitBits == b.mUnitBits &&
        a.mBuilderOnTarget == b.mBuilderOnTarget;
    }
#endif

    void CaptureInputs(
      const Unit& unit,
      SPoseJobInputs& inputs
    )
    {
      inputs.mUnit = &unit;
      inputs.mTransformOrient = unit.GetTransform().orient_;
      inputs.mVelocity = unit.GetVelocity();
      inputs.mCurOrient = unit.mVarDat.mCurTransform.orient_;
      inputs.mLastOrient = unit.mVarDat.mLastTransform.orient_;
      inputs.mBeingBuilt = unit.IsBeingBuilt();
      inputs.mDead = unit.IsDead();
      inputs.mStunned = unit.mUnitVarDat.mStunTicks != 0;
      inputs.mBuilderAim = sBuilderAim;
      inputs.mAimCount = sAimCount;
      inputs.mAimsAtRest = sAimsAtRest;
      for (std::uint32_t i = 0; i < sAimCount; ++i) {
        inputs.mAims[i] = sAims[i];
      }
      inputs.mHasEconomy = false;
      if (!sSawStorage) {
        return;
      }
      if (CArmyImpl* const army = unit.ArmyRef; army != nullptr) {
        if (const CEconomy* const economyInfo = army->GetEconomy(); economyInfo != nullptr) {
          inputs.mHasEconomy = true;
          inputs.mMaxStorageEnergy = economyInfo->mTotals.MaxStorageOf(ECON_ENERGY);
          inputs.mMaxStorageMass = economyInfo->mTotals.MaxStorageOf(ECON_MASS);
          inputs.mStoredEnergy = economyInfo->mTotals.mStored.ENERGY;
          inputs.mStoredMass = economyInfo->mTotals.mStored.MASS;
        }
      }
    }
  } // namespace

  const SPoseJobInputs* POSE_JobInputsFor(
    const Unit* const unit
  ) noexcept
  {
    const SPoseJobInputs* const inputs = tJobInputs;
    return (inputs != nullptr && inputs->mUnit == unit) ? inputs : nullptr;
  }

  const SPoseJobAim* POSE_JobAimFor(
    const CAimManipulator* const aim
  ) noexcept
  {
    const SPoseJobInputs* const inputs = tJobInputs;
    if (inputs == nullptr) {
      return nullptr;
    }
    if (inputs->mAimsAtRest) {
      static constexpr SPoseJobAim kAtRest{};
      return &kAtRest;
    }
    for (std::uint32_t i = 0; i < inputs->mAimCount; ++i) {
      if (inputs->mAims[i].mManipulator == aim) {
        return &inputs->mAims[i];
      }
    }
    // CanQueue copied every enabled aim manipulator; only Lua enables one, and the gate keeps it out.
    scfa::Die("sim_ParallelPose: aim manipulator updated in a pose job it was not queued with");
  }

  bool POSE_JobsLikely() noexcept
  {
    return sim_ParallelPose && !IsSimWorkerThread() && CSimWorkerPool::ParallelEnabled();
  }

  bool POSE_InJob() noexcept
  {
    return tJobInputs != nullptr;
  }

  bool POSE_ReachesOutside(
    const Unit& unit
  )
  {
    return !CanQueue(unit);
  }

  void POSE_UpdateManipulators(
    Unit& unit
  )
  {
    CAniActor* const actor = unit.AniActor;
#if SCFA_ARCH_64BIT
    // An 11-bone pose takes one number an update, here in the unit's turn: also when the update is skipped or runs on
    // a worker (SimBlockLane).
    if (actor->mPoseInBinaryLane) {
      SimBlockLane::Skip();
    }

    // Added in our engine implementation (sim_PoseSleep): the last update was skipped as steady; while the world
    // transform, the pose (watched), what the steady tests read of the unit (SPoseSleepInputs) and everything that
    // wakes it (manipulators, scripts, the weapon's target) stay as they were, this one would be skipped too: no
    // steady test, no job.
    const bool sleepable = sim_PoseSleep;
    SPoseSleepInputs sleepInputs{};
    if (sleepable) {
      CaptureSleepInputs(unit, sleepInputs);
    }
    if (actor->mPoseAsleep) {
      if (
        sleepable && actor->mPoseWatched && actor->mPoseEdited == 0u &&
        SameSleepInputs(sleepInputs, actor->mPoseSleepInputs) &&
        std::memcmp(&actor->mSteadyWorld, &unit.mPendingTransform, sizeof(VTransform)) == 0 &&
        gAniBoneWriteHook == nullptr && gAniPoseUpdatedHook == nullptr
      ) {
        if (!sim_PoseSleepCheck) {
          return;
        }
        if (actor->WouldSkipAsSteady(unit.mPendingTransform)) {
          return;
        }
        static int sReported = 0;
        if (++sReported <= 30) {
          scfa::Warnf(
            "POSESLEEP-CHECK: unit 0x%08x asleep but its pose update would run (%s)",
            static_cast<unsigned>(unit.GetEntityId()),
            actor->WhyNotSteady(unit.mPendingTransform)
          );
        }
      }
      actor->mPoseAsleep = false;
    }
    if (sleepable) {
      actor->mPoseSleepInputs = sleepInputs;
    }
#endif
    const bool queueable =
      sim_ParallelPose && !IsSimWorkerThread() && CSimWorkerPool::ParallelEnabled() && CanQueue(unit);
    if (!queueable) {
      if (CSimJobStream::Get().IsOpen()) {
        ++sPoseJobs.mInline;
      }
#if SCFA_ARCH_64BIT               // sim_PoseQueueKept
      actor->mPoseQueueKept = 0u; // an arm that follows its target here is not at rest afterwards
#endif
      actor->UpdateManipulators(unit.mPendingTransform);
      return;
    }

    CSimJobStream& stream = CSimJobStream::Get();
    if (sPoseJobs.mJobCount == kJobCapacity) {
      CloseStream();
    }
    POSE_WaitFor(actor); // an earlier update of this actor still queued (not expected within a stage)

    SPoseJob& job = sPoseJobs.mJobs[sPoseJobs.mJobCount];
    job.mActor = actor;
    job.mTransform = unit.mPendingTransform;
    CaptureInputs(unit, job.mInputs);
#if SCFA_ARCH_64BIT // sim_PoseQueueKept
    KeepPoseAnswer(unit, sKept, sAimsAtRest);
#endif

    const std::int32_t ticket = stream.Enqueue(&RunPoseJob, &job);
    if (ticket == CSimJobStream::kRanInline) {
      ++sPoseJobs.mInline;
      return;
    }
    ++sPoseJobs.mJobCount;
    ++sPoseJobs.mQueued;
    RememberTicket(actor, ticket);
    SetGate();
  }

#if SCFA_ARCH_64BIT // sim_UnitTicksAhead
  namespace
  {
    /**
     * An update planned ahead: the job, and what the actor remembers of it for its sleep test.
     */
    struct SPosePlan
    {
      SPoseJob mJob;
      SPoseSleepInputs mSleepInputs;
      std::uint8_t mKept; // sim_PoseQueueKept: what the actor keeps once the plan is carried out
    };
    static_assert(sizeof(SPosePlan) <= kPosePlanBytes && alignof(SPosePlan) <= alignof(std::max_align_t));
    static_assert(std::is_trivially_destructible_v<SPosePlan>);

    void RunPlannedPoseJob(
      void* const context
    )
    {
      SPosePlan& plan = *static_cast<SPosePlan*>(context);
      plan.mJob.mActor->mPoseAsleep = false;
      plan.mJob.mActor->mPoseSleepInputs = plan.mSleepInputs;
      RunPoseJob(&plan.mJob);
    }

    /**
     * No aim manipulator of the job has a target, as all of them say when what was kept answers for them.
     */
    [[nodiscard]] bool AimsWithoutTarget(
      const SPoseJobInputs& inputs
    ) noexcept
    {
      for (std::uint32_t i = 0u; i < inputs.mAimCount; ++i) {
        if (inputs.mAims[i].mTargetSet) {
          return false;
        }
      }
      return true;
    }

    /**
     * The unit's sleep inputs as they are once its tick is written back.
     */
    void CapturePlannedSleepInputs(
      const Unit& unit,
      const SPosePlanMotion& after,
      SPoseSleepInputs& inputs
    )
    {
      CaptureSleepInputs(unit, inputs);
      inputs.mVelocity = after.mVelocity;
      inputs.mMotionForce = after.mForce;
      inputs.mMotionYawTorque = after.mYawTorque;
      inputs.mUnitBits = POSE_SleepUnitBits(unit.IsDead(), after.mStunned, unit.IsBeingBuilt());
    }

    /**
     * Whether a pose that sleeps goes on sleeping, seen from a plan.
     */
    [[nodiscard]] bool SleepsOn(
      const CAniActor& actor,
      const SPoseSleepInputs& inputs,
      const VTransform& world
    ) noexcept
    {
      return actor.mPoseAsleep && actor.mPoseWatched && actor.mPoseEdited == 0u &&
        SameSleepInputs(inputs, actor.mPoseSleepInputs) &&
        std::memcmp(&actor.mSteadyWorld, &world, sizeof(VTransform)) == 0;
    }
  } // namespace

  EPosePlan POSE_PlanUpdate(
    const Unit& unit,
    const SPosePlanMotion& after,
    void* const memory
  )
  {
    CAniActor* const actor = unit.AniActor;
    // A stun that ends or starts this tick changes what the aim manipulators do in the walk below.
    if (
      !sim_ParallelPose || !sim_PoseSleep || sim_PoseSleepCheck || actor->mPoseInBinaryLane ||
      gAniBoneWriteHook != nullptr || gAniPoseUpdatedHook != nullptr ||
      after.mStunned != (unit.mUnitVarDat.mStunTicks != 0)
    ) {
      return EPosePlan::None;
    }
    SPoseSleepInputs inputs{};
    CapturePlannedSleepInputs(unit, after, inputs);
    if (after.mWorldKnown && SleepsOn(*actor, inputs, after.mWorld)) {
      return EPosePlan::Asleep;
    }
    if (!CanQueue(unit) || sSawStorage) {
      return EPosePlan::None; // the army's stock changes from turn to turn
    }
    SPosePlan& plan = *new (memory) SPosePlan;
    plan.mSleepInputs = inputs;
    plan.mKept = sKept;
    plan.mJob.mActor = actor;
    plan.mJob.mTransform = after.mWorld;
    CaptureInputs(unit, plan.mJob.mInputs);
    plan.mJob.mInputs.mVelocity = after.mVelocity;
    plan.mJob.mInputs.mStunned = after.mStunned;
    return EPosePlan::Job;
  }

  void POSE_RunPlan(
    void* const memory
  )
  {
    if (sPoseJobs.mJobCount == kJobCapacity) {
      CloseStream();
    }
    const SPosePlan& plan = *static_cast<const SPosePlan*>(memory);
    KeepPoseAnswer(*plan.mJob.mInputs.mUnit, plan.mKept, plan.mJob.mInputs.mAimsAtRest);
    const std::int32_t ticket = CSimJobStream::Get().Enqueue(&RunPlannedPoseJob, memory);
    if (ticket == CSimJobStream::kRanInline) {
      ++sPoseJobs.mInline;
      return;
    }
    ++sPoseJobs.mJobCount;
    ++sPoseJobs.mQueued;
    RememberTicket(plan.mJob.mActor, ticket);
    SetGate();
  }

  void POSE_RunPlanFrom(
    void* const memory,
    const VTransform& world
  )
  {
    SPosePlan& plan = *static_cast<SPosePlan*>(memory);
    plan.mJob.mTransform = world;
    if (SleepsOn(*plan.mJob.mActor, plan.mSleepInputs, world)) {
      return;
    }
    POSE_RunPlan(memory);
  }

  bool POSE_RanFrom(
    const void* const memory,
    const VTransform& world
  ) noexcept
  {
    return std::memcmp(&static_cast<const SPosePlan*>(memory)->mJob.mTransform, &world, sizeof(VTransform)) == 0;
  }

  const char* POSE_PlanDiffers(
    const Unit& unit,
    const EPosePlan kind,
    const SPosePlanMotion& after,
    const void* const memory
  )
  {
    if (kind == EPosePlan::None) {
      return nullptr; // the ordinary update runs in the unit's turn and decides for itself
    }
    alignas(std::max_align_t) std::byte now[kPosePlanBytes];
    if (POSE_PlanUpdate(unit, after, now) != kind) {
      return kind == EPosePlan::Asleep ? "pose at rest" : "pose update for a worker";
    }
    if (kind == EPosePlan::Asleep) {
      return nullptr;
    }
    const auto& planned = *static_cast<const SPosePlan*>(memory);
    const auto& live = *std::launder(reinterpret_cast<const SPosePlan*>(now));
    if (!SameSleepInputs(planned.mSleepInputs, live.mSleepInputs)) {
      return "pose sleep inputs";
    }
    const SPoseJobInputs& a = planned.mJob.mInputs;
    const SPoseJobInputs& b = live.mJob.mInputs;
    if (a.mDead != b.mDead || a.mBeingBuilt != b.mBeingBuilt || a.mHasEconomy) {
      return "pose job inputs";
    }
    if (a.mAimsAtRest || b.mAimsAtRest) { // sim_PoseQueueKept: one of the two walks may have found it kept
      return AimsWithoutTarget(a) && AimsWithoutTarget(b) ? nullptr : "aim manipulator";
    }
    if (a.mAimCount != b.mAimCount) {
      return "pose job inputs";
    }
    for (std::uint32_t i = 0u; i < a.mAimCount; ++i) {
      if (a.mAims[i].mManipulator != b.mAims[i].mManipulator || a.mAims[i].mTargetSet != b.mAims[i].mTargetSet) {
        return "aim manipulator";
      }
    }
    return nullptr;
  }
#endif

  void POSE_WaitFor(
    const CAniActor* const actor
  )
  {
    // Inside a pose job (on a worker, or stolen by the sim thread) the job reads only its own pose,
    // which it is writing: waiting there would wait for itself.
    if (actor == nullptr || sPoseJobs.mJobCount == 0u || IsSimWorkerThread() || tJobInputs != nullptr) {
      return;
    }
    if (const STicketEntry* const entry = FindEntry(actor); entry != nullptr) {
      const std::uint64_t taken = TakenBySimThread();
      CSimJobStream::Get().Finish(entry->mTicket);
      sPoseJobs.mReaderTaken += TakenBySimThread() - taken;
    }
  }

  namespace
  {
#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
    /**
     * A type whose `EvaluatePoseStep` reports both: steady, and the same writes as the last full update.
     */
    template <class TManipulator>
    [[nodiscard]] bool EvaluatesSteady(
      const IAniManipulator& manipulator
    )
    {
      bool steady = false;
      const std::uint8_t kind = static_cast<const TManipulator&>(manipulator).EvaluatePoseStep(steady);
      return steady && kind != IAniManipulator::kPoseWriteUnknown && kind == manipulator.mPoseWriteKind;
    }
#endif

    template <class TManipulator>
    [[nodiscard]] std::uint8_t EvaluatedWriteKind(
      const IAniManipulator& manipulator
    )
    {
      bool steady = false;
      return static_cast<const TManipulator&>(manipulator).EvaluatePoseStep(steady);
    }
  } // namespace

  bool POSE_ManipulatorSteady(
    const IAniManipulator& manipulator
  )
  {
#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
    // Descriptor addresses, as in IsOwnPoseManipulator.
    const std::type_info* const type = &typeid(manipulator);
    if (type == &typeid(CAimManipulator)) {
      bool steady = false;
      const std::uint8_t kind = static_cast<const CAimManipulator&>(manipulator).EvaluatePoseStep(steady);
      return steady && kind != IAniManipulator::kPoseWriteUnknown && kind == manipulator.mPoseWriteKind;
    }
    if (type == &typeid(CAnimationManipulator)) {
      return static_cast<const CAnimationManipulator&>(manipulator).IsPoseSteady();
    }
    if (type == &typeid(CStorageManipulator)) {
      bool steady = false;
      const std::uint8_t kind = static_cast<const CStorageManipulator&>(manipulator).EvaluatePoseStep(steady);
      return steady && kind != IAniManipulator::kPoseWriteUnknown && kind == manipulator.mPoseWriteKind;
    }
    if (type == &typeid(CRotateManipulator)) {
      bool steady = false;
      const std::uint8_t kind = static_cast<const CRotateManipulator&>(manipulator).EvaluatePoseStep(steady);
      return steady && kind != IAniManipulator::kPoseWriteUnknown && kind == manipulator.mPoseWriteKind;
    }
    if (type == &typeid(CBuilderArmManipulator)) {
      return EvaluatesSteady<CBuilderArmManipulator>(manipulator);
    }
    if (type == &typeid(CSlideManipulator)) {
      return EvaluatesSteady<CSlideManipulator>(manipulator);
    }
    if (type == &typeid(CFootPlantManipulator)) {
      return EvaluatesSteady<CFootPlantManipulator>(manipulator);
    }
    if (type == &typeid(CCollisionManipulator)) {
      return EvaluatesSteady<CCollisionManipulator>(manipulator);
    }
    if (type == &typeid(CSlaveManipulator)) {
      return EvaluatesSteady<CSlaveManipulator>(manipulator);
    }
    if (type == &typeid(CThrustManipulator)) {
      return EvaluatesSteady<CThrustManipulator>(manipulator);
    }
#else
    (void)manipulator;
#endif
    return false;
  }

  std::uint8_t POSE_PoseWriteKindBefore(
    const IAniManipulator& manipulator,
    bool& outKnownAfter
  )
  {
    outKnownAfter = false;
    const std::type_info* const type = &typeid(manipulator);
    bool steady = false;
    // sim_PoseKindFast: the aim and builder arm kinds without the step prediction.
    const auto checkedKind = [&](const std::uint8_t fast, auto&& predicted) {
      if (sim_PoseKindFastCheck) {
        const std::uint8_t slow = predicted();
        if (slow != fast) {
          static std::uint32_t sMismatches = 0u;
          if (++sMismatches <= 50u) {
            scfa::Warnf(
              "POSEKINDFAST mismatch: %s kind %u, predicted %u",
              type->name(),
              static_cast<unsigned>(fast),
              static_cast<unsigned>(slow)
            );
          }
          return slow;
        }
      }
      return fast;
    };
    if (type == &typeid(CAimManipulator)) {
      const auto& aim = static_cast<const CAimManipulator&>(manipulator);
      if (sim_PoseKindFast) {
        return checkedKind(aim.PoseWriteKind(), [&] {
          return aim.EvaluatePoseStep(steady);
        });
      }
      return aim.EvaluatePoseStep(steady);
    }
    if (type == &typeid(CStorageManipulator)) {
      return static_cast<const CStorageManipulator&>(manipulator).EvaluatePoseStep(steady);
    }
    if (type == &typeid(CRotateManipulator)) {
      return static_cast<const CRotateManipulator&>(manipulator).EvaluatePoseStep(steady);
    }
    if (type == &typeid(CBuilderArmManipulator)) {
      if (sim_PoseKindFast) {
        return checkedKind(static_cast<const CBuilderArmManipulator&>(manipulator).PoseWriteKind(), [&] {
          return EvaluatedWriteKind<CBuilderArmManipulator>(manipulator);
        });
      }
      return EvaluatedWriteKind<CBuilderArmManipulator>(manipulator);
    }
    if (type == &typeid(CSlideManipulator)) {
      return EvaluatedWriteKind<CSlideManipulator>(manipulator);
    }
    if (type == &typeid(CFootPlantManipulator)) {
      return static_cast<const CFootPlantManipulator&>(manipulator).PoseWriteKind();
    }
    if (type == &typeid(CCollisionManipulator)) {
      return CCollisionManipulator::kPoseWriteNone;
    }
    if (type == &typeid(CSlaveManipulator)) {
      return EvaluatedWriteKind<CSlaveManipulator>(manipulator);
    }
    if (type == &typeid(CThrustManipulator)) {
      return EvaluatedWriteKind<CThrustManipulator>(manipulator);
    }
    if (type == &typeid(CAnimationManipulator)) {
      outKnownAfter = true;
    }
    return IAniManipulator::kPoseWriteUnknown;
  }

  std::uint8_t POSE_PoseWriteKindAfter(
    const IAniManipulator& manipulator
  )
  {
    if (&typeid(manipulator) == &typeid(CAnimationManipulator)) {
      return static_cast<const CAnimationManipulator&>(manipulator).PoseWriteKindOfLastUpdate();
    }
    return IAniManipulator::kPoseWriteUnknown;
  }

  void POSE_FinishStage()
  {
    if (!CSimJobStream::Get().IsOpen() && sPoseJobs.mJobCount == 0u) {
      return;
    }
    CloseStream();
    if ((++sPoseJobs.mStages % 1000u) == 0u) {
      const CSimJobStream::SStats& stats = CSimJobStream::Get().Stats();
      scfa::Logf(
        "sim_ParallelPose: %llu pose updates queued, %llu on the sim thread while jobs were pending; "
        "of the queued, sim thread ran %llu and waited for %llu (%.1f ms); taken for readers %llu, "
        "engine calls from Lua %llu, closes %llu; %llu worker wake calls, %llu stream opens",
        static_cast<unsigned long long>(sPoseJobs.mQueued),
        static_cast<unsigned long long>(sPoseJobs.mInline),
        static_cast<unsigned long long>(stats.mStolen),
        static_cast<unsigned long long>(stats.mWaited),
        static_cast<double>(stats.mWaitMicroseconds) / 1000.0,
        static_cast<unsigned long long>(sPoseJobs.mReaderTaken),
        static_cast<unsigned long long>(sPoseJobs.mGateTaken),
        static_cast<unsigned long long>(sPoseJobs.mCloseTaken),
        static_cast<unsigned long long>(stats.mWakeCalls),
        static_cast<unsigned long long>(stats.mOpens)
      );
    }
  }
} // namespace moho
