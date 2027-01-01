// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include "platform/PlatformDefines.h"
#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "moho/containers/TDatList.h"
#include "moho/render/camera/VTransform.h"
#include "moho/unit/UnitTickStamps.h"

namespace scfa
{
  class SerConstructResult;
} // namespace scfa

namespace LuaPlus
{
  class LuaStackObject;
} // namespace LuaPlus

namespace moho
{
  class CAniActor;

  /**
   * Added in our engine implementation: without a client (headless, unless `--keep-client-data` is given) the units'
   * sync blocks and the armies' recon records hold no mesh and pose handles: only a client reads them.
   */
  void POSE_SetKeepClientHandles(bool keep) noexcept;
  /**
   * Whether `actor`'s poses are held for a client. On x86 those of 11 bones always are: when one is freed decides
   * the address the next formation gets.
   */
  [[nodiscard]] bool POSE_HoldClientHandles(const CAniActor& actor) noexcept;
  /**
   * The mesh handles of the recon records, which no sim code reads.
   */
  [[nodiscard]] bool POSE_KeepClientHandles() noexcept;

  class CAniPose;
  class CAniSkel;
  class IAniManipulator;
  class VTransform;

  /**
   * Added in our engine implementation, headless `--bone-stats` (dedicated-server plan WP8):
   * when set, `UpdateManipulators` calls it once per actor update with
   * `manipulatorClass == nullptr` and `boneIndex == -1` (a fresh pose), then once for every
   * bone whose local transform a manipulator's update changed, with that manipulator's RTTI
   * class name. Null in the game.
   */
  using AniBoneWriteHook = void (*)(const CAniPose* pose, const char* manipulatorClass, int boneIndex);
  extern AniBoneWriteHook gAniBoneWriteHook;

  /**
   * Added in our engine implementation, server mode (plan WP8.1, #118): when set, `UpdateManipulators` calls it once
   * per actor update, after its manipulators ran, on whichever thread ran the update (a pose job's worker or the sim
   * thread), while the pose's bones are still in that thread's cache. It may only read the actor and its pose. Null
   * in the game.
   */
  using AniPoseUpdatedHook = void (*)(const CAniActor& actor);
  extern AniPoseUpdatedHook gAniPoseUpdatedHook;

#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (sim_PoseSleep): what the steady tests read of the actor's unit besides the
   * world transform: the aim manipulator's dead / stunned / being-built bits, the animation manipulator's
   * orientations and velocity, the thrust manipulator's transform, force and yaw torque, the builder arm's aim
   * target and on-target state. No wake follows their changes, so a pose-asleep actor compares them.
   */
  struct SPoseSleepInputs
  {
    VTransform mTransform{};       // GetTransform(), which is mVarDat.mCurTransform
    moho::math::Quaternionf mLastOrient{}; // mVarDat.mLastTransform.orient_
    moho::math::Vector3f mVelocity{};      // GetVelocity()
    moho::math::Vector3f mMotionForce{};   // UnitMotion->mForce
    float mMotionYawTorque = 0.0f; // UnitMotion->mTorque.y
    moho::math::Vector3f mBuilderAim{}; // AiBuilder->BuilderGetAimTarget()
    std::uint8_t mUnitBits = 0u;   // POSE_SleepUnitBits
    bool mBuilderOnTarget = false; // AiBuilder->BuilderGetOnTarget()
  };
#endif

  class CAniActor
  {
  public:
    /**
     * Added in our engine implementation (sim_UnitParts, 64-bit): a unit's first actor sits in the
     * block behind the unit (moho/core/PartSlab.h).
     */
    SCFA_PART_SLAB_ALLOCATED

    CAniActor() = default;

    /**
     * Copies both pose handles and self-links the manipulator list head.
     */
    CAniActor(const std::shared_ptr<CAniPose>& pose, const std::shared_ptr<CAniPose>& priorPose);

    /**
     * Deletes all linked manipulators, unlinks the actor list head, and
     * releases pose shared-pointer ownership lanes.
     */
    ~CAniActor();

    /**
     * Allocates one `CAniActor` and publishes it as an unowned serialization
     * construct result.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads pose pointers and owned manipulator chain from archive payload.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves pose pointers and owned manipulator chain to archive payload.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Returns the current skeleton handle from the actor-owned pose object.
     */
    [[nodiscard]]
    std::shared_ptr<const CAniSkel> GetSkeleton() const;

    /**
     * Returns one retained shared-ptr handle to this actor's current pose.
     */
    [[nodiscard]]
    std::shared_ptr<CAniPose> GetPoseShared() const;

    /**
     * Returns one retained shared-ptr handle to this actor's prior pose.
     */
    [[nodiscard]]
    std::shared_ptr<CAniPose> GetPriorPoseShared() const;

    /**
     * Replaces both pose handles; `Unit::SetPoses` calls it.
     */
    void AssignPoses(const std::shared_ptr<CAniPose>& pose, const std::shared_ptr<CAniPose>& priorPose) noexcept;

    /**
     * Advances this actor one animation step: retires the current pose into `mPriorPose`, installs a fresh copy of it
     * as `mPose`, rebuilds that copy's bone transforms under `worldTransform`.
     */
    void UpdateManipulators(const VTransform& worldTransform);

    /**
     * Added in our engine implementation (sim_ParallelPose): true when `test` holds for every
     * enabled manipulator.
     */
    [[nodiscard]] bool AllEnabledManipulators(bool (*test)(const IAniManipulator& manipulator)) const;

    /**
     * Added in our engine implementation (`sim_PoseLoadEarly`): asks for the memory the manipulator update reads, a
     * step at a time, so it arrives while the unit moves.
     */
    void LoadForUpdate(int stage) const noexcept;

    /**
     * Resolves one Lua bone selector (index/name/nil) into a validated bone
     * index for this actor's current skeleton.
     */
    [[nodiscard]] int ResolveBoneIndex(LuaPlus::LuaStackObject& boneArg);

    /**
     * Enables/disables all manipulator watch-bone bindings that target one
     * exact bone index.
     */
    void EnableBoneIndex(bool enabled, int index);

    /**
     * Enables/disables the first wildcard-matching watch-bone binding per
     * manipulator.
     */
    void EnableBoneString(const char* boneName, bool enabled);

    /**
     * Deletes each manipulator whose watch-bone list contains `index`.
     */
    void KillManipulatorByBoneIndex(int index);

    /**
     * Deletes each manipulator that has at least one watch bone whose skeleton
     * name wildcard-matches `bonePattern`.
     */
    void KillManipulatorsByBonePattern(const char* bonePattern);

    /**
     * Deletes the exact manipulator instance when that object is linked in this
     * actor's precedence list.
     */
    void KillManipulator(IAniManipulator* manipulator);

  public:
    static scfa::RType* sType;

    std::shared_ptr<CAniPose> mPose;
    std::shared_ptr<CAniPose> mPriorPose;
    TDatList<IAniManipulator, void> mManipulatorsByPrecedence;

    /**
     * Added in our engine implementation (sim_PoseQueueKept): the bits of mPoseQueueKept.
     */
    static constexpr std::uint8_t kPoseQueueYes = 1u;     // every one can run in a pose job, also at the next steps
    static constexpr std::uint8_t kPoseQueueStorage = 2u; // one reads the army's stored resources
    static constexpr std::uint8_t kPoseQueueAim = 4u;     // the aim manipulators have no target and stand still
    static constexpr std::uint8_t kPoseQueueArm = 8u;     // so does the builder arm, while its builder has no target
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseSteadySkip): `mPriorPose` holds the same pose as `mPose`
     * (bones, flags, world transform, scale), as the last full update left them.
     */
    bool mPriorPoseMatches = false;
    /**
     * Added in our engine implementation (sim_PoseSteadySkip): how many enabled manipulators the
     * last full update ran.
     */
    std::uint8_t mPoseRunCount = 0u;
    /**
     * Added in our engine implementation (sim_PoseSteadySkip): full (not skipped) pose updates so far; each
     * manipulator the last one ran holds it in `IAniManipulator::mPoseRunStamp`.
     */
    std::uint32_t mFullPoseUpdates = 0u;
    /**
     * Added in our engine implementation (sim_PoseSteadySkip): `CAniPose::EditCount` of `mPose` and
     * `mPriorPose` when the last full update ended.
     */
    std::uint32_t mPoseEditStamp = 0u;
    std::uint32_t mPriorPoseEditStamp = 0u;
    /**
     * Added in our engine implementation (sim_PoseEditWatch): 0 while neither pose was written since the last
     * full update began to watch them (`mPoseWatched`); any counted write of either sets it.
     */
    std::uint8_t mPoseEdited = 1u;
    /**
     * Added in our engine implementation (sim_PoseEditWatch): both poses' `mEditWatch`
     * point at `mPoseEdited`.
     */
    bool mPoseWatched = false;
    /**
     * Added in our engine implementation (sim_PoseEditWatch): `mPose`'s world transform
     * when the watch began.
     */
    VTransform mSteadyWorld{};
    /**
     * Added in our engine implementation (sim_PoseSpare): the pose the last full update retired while a client
     * still held it; the next one writes the new pose into it once nobody else holds it. Never saved.
     */
    std::shared_ptr<CAniPose> mSparePose;

    /**
     * The unit's turn reads and writes the fields below at every step, and the pose update, on a worker, the ones
     * above: apart, so that neither takes the other's cache line, wherever in a line the actor begins.
     */
#if SCFA_ARCH_ARM64                                 // sim_PoseQueueKept
    static constexpr std::size_t kCacheLine = 128u; // Apple's processors; others have 64
#else
    static constexpr std::size_t kCacheLine = 64u;
#endif
    std::byte mApart[kCacheLine - alignof(void*)]{};
    /**
     * Added in our engine implementation (sim_PoseSleep): the last update was skipped as steady and nothing
     * that could end that has happened since (POSE_WakeActor clears it); what the steady tests read of the unit
     * when it fell asleep.
     */
    bool mPoseAsleep = false;
    /**
     * An 11-bone pose, whose every update takes a number from `SimBlockLane`. Kept so that asking does not read the
     * pose, which a worker has just written; RememberPoseLane follows wherever `mPose` gets another skeleton's pose.
     */
    bool mPoseInBinaryLane = false;
    /**
     * Added in our engine implementation (sim_PoseQueueKept): what a walk over the enabled manipulators found for the
     * pose queue, kPoseQueue* bits; 0: walk. POSE_WakeActor clears it.
     */
    std::uint8_t mPoseQueueKept = 0u;
    SPoseSleepInputs mPoseSleepInputs{};
    static constexpr std::uint8_t kPoseRunCountOverflow = 0xFFu;
#endif
    /**
     * Added in our engine implementation (sim_PoseEditWatch): watch both poses (when no other actor watches
     * either); drop the watch.
     */
    void WatchPoses() noexcept;
    void UnwatchPoses() noexcept;
    void RememberPoseLane() noexcept;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseSpare): makes the spare pose `mPose` when no one else holds it and
     * it fits `mPriorPose`; otherwise the pose in `mPose` becomes the spare and `mPose` is left empty.
     */
    [[nodiscard]] bool TakeSparePose() noexcept;
    /**
     * Added in our engine implementation (sim_PoseSpareCheck): what differs between `mPose`, just started in a
     * reused object, and a newly made pose started the same way (`bone` gets its index); null when nothing does.
     */
    [[nodiscard]] const char* ReusedPoseDifference(const VTransform& worldTransform, std::size_t* bone = nullptr) const;
#endif
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseSleepCheck): the update under `worldTransform` would
     * be skipped as steady.
     */
    [[nodiscard]] bool WouldSkipAsSteady(
      const VTransform& worldTransform
    ) const
    {
      return mPriorPoseMatches && IsSteadyPoseStep(worldTransform);
    }
    /**
     * Added in our engine implementation (sim_PoseSleepCheck): why the update would not be skipped
     * (for the check log).
     */
    [[nodiscard]] const char* WhyNotSteady(const VTransform& worldTransform) const;
#endif

  private:
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseSteadySkip): this update would give the pose of the last one
     * (see the definition).
     */
    [[nodiscard]] bool IsSteadyPoseStep(const VTransform& worldTransform) const;
#endif
  };

#if SCFA_ARCH_64BIT
  extern bool sim_PoseSleep;
  extern bool sim_PoseSleepCheck;

  static_assert(
    offsetof(CAniActor, mPoseAsleep) >=
        offsetof(CAniActor, mSparePose) + sizeof(CAniActor::mSparePose) + CAniActor::kCacheLine - alignof(void*) &&
      offsetof(CAniActor, mSparePose) % alignof(void*) == 0u,
    "no cache line holds a field the pose update writes and one the unit's turn reads"
  );
  static_assert(
    offsetof(CAniActor, mPose) < offsetof(CAniActor, mSparePose) &&
      offsetof(CAniActor, mPriorPoseMatches) < offsetof(CAniActor, mSparePose) &&
      offsetof(CAniActor, mSteadyWorld) < offsetof(CAniActor, mSparePose) &&
      offsetof(CAniActor, mPoseInBinaryLane) > offsetof(CAniActor, mPoseAsleep) &&
      offsetof(CAniActor, mPoseQueueKept) > offsetof(CAniActor, mPoseAsleep) &&
      offsetof(CAniActor, mPoseSleepInputs) > offsetof(CAniActor, mPoseAsleep),
    "the pose update's fields come before mApart, the unit's turn's after it"
  );

  /**
   * Added in our engine implementation (sim_PoseSleep): something that a pose-asleep actor's steady test reads may
   * have changed (a manipulator made, destroyed, enabled or disabled, any script call on a manipulator, the weapon's.
   */
  inline void POSE_WakeActor(
    CAniActor* const actor
  ) noexcept
  {
    if (actor != nullptr) {
      actor->mPoseAsleep = false;
      actor->mPoseQueueKept = 0u; // Added in our engine implementation (sim_PoseQueueKept)
      UNIT_NoteInputObject(&actor->mPoseEdited);
    }
  }

  /**
   * The dead / stunned / being-built bits a pose-asleep actor compares (the aim manipulator's steady test reads them).
   */
  [[nodiscard]] inline std::uint8_t POSE_SleepUnitBits(
    const bool dead,
    const bool stunned,
    const bool beingBuilt
  ) noexcept
  {
    return static_cast<std::uint8_t>((dead ? 1u : 0u) | (stunned ? 2u : 0u) | (beingBuilt ? 4u : 0u));
  }
#endif

  struct CAniActorSerializer : scfa::SerSaveLoadHelper<CAniActor>
  {};

  class CAniActorTypeInfo : public scfa::RType
  {
  public:
    /**
     * Preregisters `CAniActor` RTTI ownership for lazy type lookup.
     */
    CAniActorTypeInfo();

    ~CAniActorTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  /**
   * Constructs the static `CAniActorTypeInfo` object.
   */
  void register_CAniActorTypeInfo();

  /**
   * Forces this translation unit's global `CAniActorSerializer` instance to
   * link into the reflection bootstrap sequence.
   */
  void register_CAniActorSerializer();
} // namespace moho
