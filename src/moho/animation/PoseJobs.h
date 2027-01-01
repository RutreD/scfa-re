// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/render/camera/VTransform.h"

namespace moho
{
  class CAimManipulator;
  class CAniActor;
  class IAniManipulator;
  class Unit;

  /**
   * Added in our engine implementation: sim_ParallelPose. A unit's per-tick pose update
   * (`CAniActor::UpdateManipulators`, from `Unit::MotionTick` in task stage A) runs on a sim worker
   * while the sim thread goes on with the next units, when every enabled manipulator of the unit
   * touches only its own pose and inputs copied at the moment the serial code would have run it.
   * Aim and builder arm manipulators qualify on ticks they have no target and start or stop no
   * tracking script (`IsPoseJobQuiet`). User-side like `sim_Workers`; matters only while
   * `sim_Workers > 0`.
   */
  extern bool sim_ParallelPose;
  /**
   * Added in our engine implementation: builder arms with a target, too (PoseJobs.cpp).
   */
  extern bool sim_ParallelPoseBuilderArm;

  /**
   * One aim manipulator of a queued unit: its weapon target's type test, copied at queue time.
   */
  struct SPoseJobAim
  {
    const CAimManipulator* mManipulator = nullptr;
    bool mTargetSet = false; // weapon->mTarget.targetType != AITARGET_None
  };

  /**
   * Aim manipulators a queued unit may have; a unit with more updates on the sim thread.
   */
  constexpr std::uint32_t kPoseJobMaxAims = 8;

  /**
   * What a queued pose update reads that other units can change later in task stage A, copied
   * when the update is queued. The manipulators read these instead of the live values while they
   * run inside that unit's job (`POSE_JobInputsFor`).
   */
  struct SPoseJobInputs
  {
    const Unit* mUnit = nullptr;
    moho::math::Quaternionf mTransformOrient{}; // GetTransform().orient_
    moho::math::Vector3f mVelocity{};           // GetVelocity()
    moho::math::Quaternionf mCurOrient{};       // mVarDat.mCurTransform.orient_
    moho::math::Quaternionf mLastOrient{};      // mVarDat.mLastTransform.orient_
    bool mBeingBuilt = false;       // IsBeingBuilt()
    bool mDead = false;             // IsDead()
    bool mStunned = false;          // mUnitVarDat.mStunTicks != 0
    bool mHasEconomy = false;       // ArmyRef and its economy exist
    double mMaxStorageEnergy = 0.0; // economy.MaxStorageOf(ECON_ENERGY)
    double mMaxStorageMass = 0.0;   // economy.MaxStorageOf(ECON_MASS)
    float mStoredEnergy = 0.0f;     // economy.mStored.ENERGY
    float mStoredMass = 0.0f;       // economy.mStored.MASS
    moho::math::Vector3f mBuilderAim{}; // AiBuilder->BuilderGetAimTarget(), which every builder arm of the unit reads
    std::uint32_t mAimCount = 0;
    bool mAimsAtRest = false; // sim_PoseQueueKept: no aim manipulator has a target, and mAims is empty
    SPoseJobAim mAims[kPoseJobMaxAims]{};
  };

  /**
   * The copied inputs of `unit`'s pose job while the calling thread runs it; null otherwise.
   */
  [[nodiscard]] const SPoseJobInputs* POSE_JobInputsFor(const Unit* unit) noexcept;

  /**
   * The copied inputs of `aim` in the pose job the calling thread runs; null outside a job.
   */
  [[nodiscard]] const SPoseJobAim* POSE_JobAimFor(const CAimManipulator* aim) noexcept;

  /**
   * Whether the calling thread is running a pose job (where no Lua may be called).
   */
  [[nodiscard]] bool POSE_InJob() noexcept;

  /**
   * Added in our engine implementation: whether pose updates asked for on this thread now go to the sim workers as
   * jobs (sim_ParallelPose on, workers running, not a worker itself). A unit that cannot be queued still runs here.
   */
  [[nodiscard]] bool POSE_JobsLikely() noexcept;

  /**
   * `Unit::MotionTick`'s pose update: queues it on the sim workers when sim_ParallelPose allows it
   * for this unit, otherwise runs `AniActor->UpdateManipulators(mPendingTransform)` here.
   */
  void POSE_UpdateManipulators(Unit& unit);

  /**
   * Added in our engine implementation: whether `unit`'s next pose update may do more than write its own pose, such as
   * run a script or draw a random number.
   */
  [[nodiscard]] bool POSE_ReachesOutside(const Unit& unit);

#if SCFA_ARCH_64BIT
  /**
   * What `POSE_UpdateManipulators` will do in a unit's turn, found out ahead on a worker (sim_UnitTicksAhead).
   */
  enum class EPosePlan : std::uint8_t
  {
    None,   // not known ahead: call `POSE_UpdateManipulators`
    Asleep, // nothing, the pose sleeps on
    Job     // the update described in the plan's memory runs on the workers
  };
  inline constexpr std::size_t kPosePlanBytes = 640u;

  /**
   * How a unit's tick leaves it, as far as its animation follows that.
   */
  struct SPosePlanMotion
  {
    VTransform mWorld;
    moho::math::Vector3f mVelocity;
    moho::math::Vector3f mForce;
    float mYawTorque;
    bool mStunned;
    bool mWorldKnown; // false: `mWorld` is not final yet, and `POSE_RunPlanFrom` gives it
  };

  /**
   * Plans the update that follows the unit's tick, which leaves it at `after`. Writes a `Job` into `memory`
   * (`kPosePlanBytes`, aligned for any type) and changes nothing else.
   */
  [[nodiscard]] EPosePlan POSE_PlanUpdate(const Unit& unit, const SPosePlanMotion& after, void* memory);

  /**
   * Queues a planned `Job`, whose memory has to last until the stage is finished.
   */
  void POSE_RunPlan(void* memory);

  /**
   * Queues a `Job` that was planned before the unit's place was known, from `world`; nothing if the pose sleeps there.
   */
  void POSE_RunPlanFrom(void* memory, const VTransform& world);

  /**
   * For the check of a tick computed ahead: whether the update planned in `memory` was run from `world`.
   */
  [[nodiscard]] bool POSE_RanFrom(const void* memory, const VTransform& world) noexcept;

  /**
   * Names what a plan made now would do otherwise, or gives null.
   */
  [[nodiscard]] const char*
  POSE_PlanDiffers(const Unit& unit, EPosePlan kind, const SPosePlanMotion& after, const void* memory);
#endif

  /**
   * Called by a sim-thread reader before it reads `actor`'s pose: finishes that actor's queued update (runs it here if
   * no worker took it yet).
   */
  void POSE_WaitFor(const CAniActor* actor);

  /**
   * End of task stage A: finishes every queued pose update and releases the workers.
   */
  void POSE_FinishStage();

  /**
   * Added in our engine implementation (sim_PoseSteadySkip): whether `manipulator`'s update this tick would change
   * nothing (its own fields, its weapon's, its event's waiters) and write into the pose what its last update wrote.
   */
  [[nodiscard]] bool POSE_ManipulatorSteady(const IAniManipulator& manipulator);

  /**
   * Added in our engine implementation (sim_PoseSteadySkip): what the update about to run writes into the pose (the
   * type's own `mPoseWriteKind` code, `kPoseWriteUnknown` when not known).
   */
  [[nodiscard]] std::uint8_t POSE_PoseWriteKindBefore(const IAniManipulator& manipulator, bool& outKnownAfter);
  [[nodiscard]] std::uint8_t POSE_PoseWriteKindAfter(const IAniManipulator& manipulator);
} // namespace moho
