// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CAniActor.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <typeinfo>
#include <utility>
#include <vector>

#include "legacy/math/X87Math.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/animation/PoseJobs.h"
#include "moho/animation/CStorageManipulator.h"
#include "moho/collision/CCollisionManipulator.h"
#include "moho/console/CConCommand.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  bool sim_RecyclePose = true;
  moho::TConVar<bool> gTConVar_sim_RecyclePose(
    "sim_RecyclePose",
    "Recycle CAniPose buffers in-place when unique to eliminate heap churn.",
    &sim_RecyclePose
  );

#if SCFA_ARCH_64BIT
} // namespace

namespace moho
{
  bool sim_PoseSleep = true;
  moho::TConVar<bool> gTConVar_sim_PoseSleep(
    "sim_PoseSleep",
    "A unit whose pose update was skipped as steady stays asleep: later updates are skipped without the steady test "
    "until its world transform, a pose write, its dead/stunned/being-built state, a manipulator or the weapon's "
    "target changes (64-bit; same results).",
    &sim_PoseSleep
  );

  bool sim_PoseSleepCheck = false;
  moho::TConVar<bool> gTConVar_sim_PoseSleepCheck(
    "sim_PoseSleepCheck",
    "Check mode for sim_PoseSleep: an asleep unit's update also runs the steady test and logs POSESLEEP-CHECK when the "
    "test would not have skipped it.",
    &sim_PoseSleepCheck
  );
} // namespace moho

namespace
{

  bool sim_PoseSpareCheck = false;
  moho::TConVar<bool> gTConVar_sim_PoseSpareCheck(
    "sim_PoseSpareCheck",
    "Check mode for sim_PoseSpare and sim_RecyclePose: every pose started in a reused object is compared with a newly "
    "made one, and the first difference is logged as POSESPARE-CHECK.",
    &sim_PoseSpareCheck
  );

  bool sim_PoseSpare = true;
  moho::TConVar<bool> gTConVar_sim_PoseSpare(
    "sim_PoseSpare",
    "With a client holding a unit's poses, a pose update writes the new pose into the one retired an update earlier "
    "once the client let go of it, instead of allocating and copying a new one each time (64-bit; same results).",
    &sim_PoseSpare
  );

  bool sim_PoseSteadySkip = true;
  moho::TConVar<bool> gTConVar_sim_PoseSteadySkip(
    "sim_PoseSteadySkip",
    "A unit's pose update is skipped when it would give the same pose as the last one: same world transform and "
    "every enabled manipulator (aim, animation, storage, rotate, builder arm, slide, slave, foot plant, collision, "
    "thrust) known to change nothing (64-bit; same results).",
    &sim_PoseSteadySkip
  );
#endif

  bool gKeepClientPoseHandles = true;

  constexpr std::uint32_t kWatchBoneEnabledFlag = 0x8000u;

  moho::CAniActorSerializer gCAniActorSerializer;

  [[noreturn]] void ThrowPointerTypeMismatch(
    const scfa::RRef& source,
    scfa::RType* const expectedType,
    const char* fallback
  )
  {
    const char* const expected = expectedType ? expectedType->GetName() : fallback;
    const char* const actual = source.GetTypeName();
    const fa::string msg = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expected ? expected : fallback,
      actual ? actual : "null"
    );
    throw scfa::SerializationError(msg.c_str());
  }

  template <typename TObject>
  TObject* UpcastTrackedPointer(
    const scfa::TrackedPointerInfo& tracked,
    scfa::RType* const expectedType,
    const char* fallback
  )
  {
    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;

    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expectedType);
    if (upcast.mObj) {
      return static_cast<TObject*>(upcast.mObj);
    }

    ThrowPointerTypeMismatch(source, expectedType, fallback);
  }

  [[nodiscard]] moho::IAniManipulator* ReadOwnedManipulatorPointer(
    scfa::ReadArchive* const archive,
    const scfa::RRef& ownerRef
  )
  {
    scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    if (tracked.state != scfa::TrackedPointerState::Unowned) {
      throw scfa::SerializationError("Ownership clash while loading an archive");
    }

    moho::IAniManipulator* const manipulator =
      UpcastTrackedPointer<moho::IAniManipulator>(tracked, scfa::RTypeOf<moho::IAniManipulator>(), "IAniManipulator");
    tracked.state = scfa::TrackedPointerState::Owned;
    return manipulator;
  }

  [[nodiscard]] moho::IAniManipulator* ListNodeToManipulator(
    moho::TDatListItem<moho::IAniManipulator, void>* const node
  )
  {
    if (!node) {
      return nullptr;
    }

    return moho::TDatListItem<moho::IAniManipulator, void>::
      owner_from_member_node<moho::IAniManipulator, &moho::IAniManipulator::mActorOrderLink>(node);
  }

  /**
   * Finds the first watch-bone binding on `manipulator` whose skeleton bone
   * name wildcard-matches `bonePattern`, then toggles the active-flag bit.
   */
  [[nodiscard]] bool SetManipulatorWatchBoneEnabledByPattern(
    moho::IAniManipulator* const manipulator,
    const char* const bonePattern,
    const bool enabled
  )
  {
    if (!manipulator || !bonePattern) {
      return false;
    }

    for (moho::SAniManipBinding* binding = manipulator->mWatchBones.begin(); binding != manipulator->mWatchBones.end();
         ++binding) {
      const moho::CAniActor* const ownerActor = manipulator->mOwnerActor;
      if (ownerActor == nullptr) {
        continue;
      }

      const std::shared_ptr<const moho::CAniSkel> skeleton = ownerActor->GetSkeleton();
      if (!skeleton) {
        continue;
      }

      const moho::SAniSkelBone* const bone = skeleton->GetBone(static_cast<std::uint32_t>(binding->mBoneIndex));
      const char* const candidateBoneName = (bone != nullptr) ? bone->mBoneName : nullptr;
      if (candidateBoneName == nullptr) {
        continue;
      }

      if (!scfa::STR_MatchWildcard(candidateBoneName, bonePattern)) {
        continue;
      }

      if (enabled) {
        binding->mFlags |= kWatchBoneEnabledFlag;
      } else {
        binding->mFlags &= ~kWatchBoneEnabledFlag;
      }
      return true;
    }

    return false;
  }

  [[nodiscard]] bool ManipulatorHasWatchBoneIndex(
    const moho::IAniManipulator* const manipulator,
    const int index
  )
  {
    if (!manipulator) {
      return false;
    }

    for (const moho::SAniManipBinding* binding = manipulator->mWatchBones.begin();
         binding != manipulator->mWatchBones.end();
         ++binding) {
      if (binding->mBoneIndex == index) {
        return true;
      }
    }

    return false;
  }

  /**
   * Checks whether one manipulator has at least one watched bone whose
   * pose-bone name wildcard-matches `bonePattern`.
   */
  [[nodiscard]] bool ManipulatorHasWatchBonePattern(
    const moho::IAniManipulator* const manipulator,
    const char* const bonePattern
  )
  {
    if (!manipulator || !bonePattern) {
      return false;
    }

    const moho::CAniActor* const ownerActor = manipulator->mOwnerActor;
    if (ownerActor == nullptr) {
      return false;
    }

    const moho::CAniPose* const pose = ownerActor->mPose.get();
    if (pose == nullptr) {
      return false;
    }

    const moho::CAniPoseBone* const poseBonesBegin = pose->mBones.mBegin;
    const moho::CAniPoseBone* const poseBonesEnd = pose->mBones.mEnd;
    const std::size_t poseBoneCount = (poseBonesBegin != nullptr && poseBonesEnd >= poseBonesBegin)
      ? static_cast<std::size_t>(poseBonesEnd - poseBonesBegin)
      : 0u;

    for (const moho::SAniManipBinding* binding = manipulator->mWatchBones.begin();
         binding != manipulator->mWatchBones.end();
         ++binding) {
      const std::uint32_t boneIndex = static_cast<std::uint32_t>(binding->mBoneIndex);
      if (boneIndex >= poseBoneCount) {
        continue;
      }
      const moho::CAniPoseBone& poseBone = poseBonesBegin[boneIndex];
      const char* const candidateBoneName = poseBone.GetBoneName();
      if (candidateBoneName != nullptr && scfa::STR_MatchWildcard(candidateBoneName, bonePattern)) {
        return true;
      }
    }

    return false;
  }

  template <typename TPredicate>
  void DeleteMatchingManipulators(
    moho::CAniActor* const actor,
    TPredicate&& shouldDelete
  )
  {
    if (actor == nullptr) {
      return;
    }

    auto* const listHead =
      static_cast<moho::TDatListItem<moho::IAniManipulator, void>*>(&actor->mManipulatorsByPrecedence);
    for (auto* node = actor->mManipulatorsByPrecedence.mNext; node != listHead;) {
      auto* const next = node->mNext;
      moho::IAniManipulator* const manipulator = ListNodeToManipulator(node);
      if (manipulator != nullptr && shouldDelete(*manipulator)) {
        delete manipulator;
      }
      node = next;
    }
  }

  /**
   * Reads owned IAniManipulator pointers from the archive until a null terminator is encountered, unlinking each from
   * any prior list and appending it to the actor's manipulator-by-precedence list.
   */
  void DeserializeManipulatorList(
    moho::CAniActor* const actor,
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef owner{};
    moho::IAniManipulator* manipulator = ReadOwnedManipulatorPointer(archive, owner);
    auto* const listHead =
      static_cast<moho::TDatListItem<moho::IAniManipulator, void>*>(&actor->mManipulatorsByPrecedence);

    while (manipulator) {
      manipulator->mActorOrderLink.ListLinkBefore(listHead);
      manipulator = ReadOwnedManipulatorPointer(archive, owner);
    }
  }

  /**
   * Walks the actor's manipulator-by-precedence list and writes each
   * IAniManipulator as an owned typed pointer, then writes a null terminator.
   */
  void SerializeManipulatorList(
    const moho::CAniActor* const actor,
    scfa::WriteArchive* const archive
  )
  {
    const auto* const listHead =
      static_cast<const moho::TDatListItem<moho::IAniManipulator, void>*>(&actor->mManipulatorsByPrecedence);
    const scfa::RRef owner{};

    for (auto* node = actor->mManipulatorsByPrecedence.mNext; node != listHead; node = node->mNext) {
      moho::IAniManipulator* const manipulator = ListNodeToManipulator(node);
      const scfa::RRef objectRef = scfa::MakeTypedRef(manipulator, scfa::RTypeOf<moho::IAniManipulator>());
      scfa::WriteRawPointer(archive, objectRef, scfa::TrackedPointerState::Owned, owner);
    }

    scfa::WriteRawPointer(
      archive,
      scfa::MakeTypedRef<moho::IAniManipulator>(nullptr, scfa::RTypeOf<moho::IAniManipulator>()),
      scfa::TrackedPointerState::Owned,
      owner
    );
  }

  void ResetActorListHeadLinks(
    moho::CAniActor* const actor
  )
  {
    auto* const head = static_cast<moho::TDatListItem<moho::IAniManipulator, void>*>(&actor->mManipulatorsByPrecedence);
    head->ListUnlink();
  }

  [[nodiscard]] moho::CAniActorTypeInfo* AcquireCAniActorTypeInfo()
  {
    static moho::CAniActorTypeInfo sInstance;
    return &sInstance;
  }
} // namespace

namespace moho
{
  scfa::RType* CAniActor::sType = nullptr;

  CAniActor::CAniActor(
    const std::shared_ptr<CAniPose>& pose,
    const std::shared_ptr<CAniPose>& priorPose
  )
    : mPose(pose)
    , mPriorPose(priorPose)
  {
    // 64-bit: the lane flag follows every assignment of mPose, this one too (the 32-bit check reads the pose itself,
    // so it was right from the start).
    RememberPoseLane();
  }

  CAniActor::~CAniActor()
  {
    POSE_WaitFor(this); // Added in our engine implementation (sim_ParallelPose): a queued update must not outlive us
    UnwatchPoses();     // Added in our engine implementation (sim_PoseEditWatch): poses others hold must not point here

    auto* const listHead = static_cast<TDatListItem<IAniManipulator, void>*>(&mManipulatorsByPrecedence);
    while (listHead->mNext != listHead) {
      IAniManipulator* const manipulator = ListNodeToManipulator(listHead->mNext);
      if (!manipulator) {
        break;
      }
      delete manipulator;
    }

    ResetActorListHeadLinks(this);
  }

  void CAniActor::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CAniActor()), 0u);
  }

  void CAniActor::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    archive->TrackPointer(scfa::MakeRRef(&mPose));
    archive->TrackPointer(scfa::MakeRRef(&mPriorPose));

    const scfa::RRef nullOwner{};
    archive->ReadPointerShared(&mPose, &nullOwner);
    archive->ReadPointerShared(&mPriorPose, &nullOwner);
    RememberPoseLane();
#if SCFA_ARCH_64BIT
    mPriorPoseMatches = false; // Added in our engine implementation (sim_PoseSteadySkip)
    mSparePose.reset();        // Added in our engine implementation (sim_PoseSpare): belongs to the poses replaced
#endif
    DeserializeManipulatorList(this, archive);
  }

  void CAniActor::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    archive->PreCreatedPtr(scfa::MakeRRef(const_cast<std::shared_ptr<CAniPose>*>(&mPose)));
    archive->PreCreatedPtr(scfa::MakeRRef(const_cast<std::shared_ptr<CAniPose>*>(&mPriorPose)));

    archive->WritePointer(mPose.get(), scfa::TrackedPointerState::Shared, scfa::RRef{});
    archive->WritePointer(mPriorPose.get(), scfa::TrackedPointerState::Shared, scfa::RRef{});
    SerializeManipulatorList(this, archive);
  }

  std::shared_ptr<const CAniSkel> CAniActor::GetSkeleton() const
  {
    POSE_WaitFor(this); // Added in our engine implementation (sim_ParallelPose)
    return mPose->GetSkeleton();
  }

  /**
   * Returns one retained shared-ptr handle to this actor's current pose.
   */
  std::shared_ptr<CAniPose> CAniActor::GetPoseShared() const
  {
    POSE_WaitFor(this); // Added in our engine implementation (sim_ParallelPose)
    return mPose;
  }

  /**
   * Returns one retained shared-ptr handle to this actor's prior pose.
   */
  std::shared_ptr<CAniPose> CAniActor::GetPriorPoseShared() const
  {
    POSE_WaitFor(this); // Added in our engine implementation (sim_ParallelPose)
    return mPriorPose;
  }

  /**
   * Two `shared_ptr` assignments, current pose first; `Unit::SetPoses` calls
   * it.
   */
  void CAniActor::AssignPoses(
    const std::shared_ptr<CAniPose>& pose,
    const std::shared_ptr<CAniPose>& priorPose
  ) noexcept
  {
    UnwatchPoses(); // Added in our engine implementation (sim_PoseEditWatch)
    mPose = pose;
    mPriorPose = priorPose;
    RememberPoseLane();
#if SCFA_ARCH_64BIT
    mPriorPoseMatches = false; // Added in our engine implementation (sim_PoseSteadySkip): new poses
    mSparePose.reset();        // Added in our engine implementation (sim_PoseSpare): it fitted the old poses
#endif
  }

#if SCFA_ARCH_64BIT // sim_PoseSpare
  bool CAniActor::TakeSparePose() noexcept
  {
    const CAniPose* const spare = mSparePose.get();
    if (
      spare != nullptr && mSparePose.use_count() == 1 && spare->mSkeleton == mPriorPose->mSkeleton &&
      spare->mBones.size() == mPriorPose->mBones.size()
    ) {
      // The count was read after the last other holder released the pose: what that holder wrote is visible from here.
      std::atomic_thread_fence(std::memory_order_acquire);
      mPose.swap(mSparePose);
      return true;
    }
    // The pose retired now is the next spare, unless it is the prior pose as well (an actor made with one pose
    // for both), which is never free.
    if (mPose.get() != mPriorPose.get()) {
      mSparePose = std::move(mPose);
    } else {
      mSparePose.reset();
    }
    mPose.reset();
    return false;
  }
#endif

#if SCFA_ARCH_64BIT // sim_PoseSpareCheck
  const char* CAniActor::ReusedPoseDifference(
    const VTransform& worldTransform,
    std::size_t* const bone
  ) const
  {
    CAniPose fresh(*mPriorPose);
    fresh.UpdateBones();
    fresh.SetWorldTransform(worldTransform);

    const CAniPose& pose = *mPose;
    const char* what = nullptr;
    std::size_t at = 0u;
    if (pose.mBones.size() != fresh.mBones.size()) {
      what = "bone count";
    } else if (pose.mSkeleton != fresh.mSkeleton) {
      what = "skeleton";
    } else if (std::memcmp(&pose.mLocalTransform, &fresh.mLocalTransform, sizeof(VTransform)) != 0) {
      what = "world transform";
    } else if (std::memcmp(&pose.mScale, &fresh.mScale, sizeof(pose.mScale)) != 0) {
      what = "scale";
    } else if (std::memcmp(&pose.mMaxOffset, &fresh.mMaxOffset, sizeof(pose.mMaxOffset)) != 0) {
      what = "max offset";
    } else {
      const CAniPoseBone* const reused = pose.mBones.begin();
      const CAniPoseBone* const made = fresh.mBones.begin();
      for (std::size_t index = 0; index < pose.mBones.size() && what == nullptr; ++index) {
        const CAniPoseBone& a = reused[index];
        const CAniPoseBone& b = made[index];
        if (a.mVisible != b.mVisible) {
          what = "visible flag";
        } else if (a.mSkipNextInterp != b.mSkipNextInterp) {
          what = "skip-interpolation flag";
        } else if (a.mCompositeIsLocal != b.mCompositeIsLocal) {
          what = "composite-is-local flag";
        } else if (std::memcmp(&a.mLocalTransform, &b.mLocalTransform, sizeof(VTransform)) != 0) {
          what = "local transform";
        } else if (std::memcmp(&a.GetCompositeTransform(), &b.GetCompositeTransform(), sizeof(VTransform)) != 0) {
          what = "composite transform";
        }
        at = index;
      }
    }
    if (bone != nullptr) {
      *bone = at;
    }
    return what;
  }
#endif

#if SCFA_ARCH_64BIT
  bool sim_PoseEditWatch = true;
  TConVar<bool> gTConVar_sim_PoseEditWatch(
    "sim_PoseEditWatch",
    "64-bit, with sim_PoseSteadySkip: an actor watches its two poses through one byte of its own that every counted "
    "write of either sets, so its steady test reads neither pose (same sim).",
    &sim_PoseEditWatch
  );
#endif

  void CAniActor::WatchPoses() noexcept
  {
#if SCFA_ARCH_64BIT
    CAniPose* const pose = mPose.get();
    CAniPose* const priorPose = mPriorPose.get();
    mPoseWatched = false;
    mPoseEdited = 1u;
    if (!sim_PoseEditWatch || pose == nullptr || priorPose == nullptr || pose == priorPose) {
      return;
    }
    const auto watchedByOther = [this](const CAniPose* const p) {
      return p->mEditWatch != nullptr && p->mEditWatch != &mPoseEdited;
    };
    if (watchedByOther(pose) || watchedByOther(priorPose)) {
      return; // poses shared with another actor: the counters decide
    }
    pose->mEditWatch = &mPoseEdited;
    priorPose->mEditWatch = &mPoseEdited;
    mSteadyWorld = pose->mLocalTransform;
    mPoseEdited = 0u;
    mPoseWatched = true;
#endif
  }

  void CAniActor::UnwatchPoses() noexcept
  {
#if SCFA_ARCH_64BIT // sim_PoseEditWatch
    for (CAniPose* const pose : {mPose.get(), mPriorPose.get()}) {
      if (pose != nullptr && pose->mEditWatch == &mPoseEdited) {
        pose->mEditWatch = nullptr;
      }
    }
    mPoseWatched = false;
    mPoseEdited = 1u;
#endif
  }

  void CAniActor::RememberPoseLane() noexcept
  {
#if SCFA_ARCH_64BIT // sim_ParallelPoseBinaryLane
    mPoseInBinaryLane = mPose.get() != nullptr && mPose->mBones.size() == CAniPoseBoneArray::kBinaryLaneBones;
#endif
  }

  /**
   * Advances this actor one animation step: retires the current pose into `mPriorPose`, installs a fresh copy of it as
   * `mPose`, rebuilds that copy's bone transforms under `worldTransform`.
   */
  void CAniActor::UpdateManipulators(
    const VTransform& worldTransform
  )
  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSteadySkip): when this update would give the pose the last one
    // gave, and the prior pose already holds that pose too, the swap, the copy, the reset and the manipulators
    // would leave every pose, manipulator and weapon field as it is: none of it runs. Not while a tool's hook watches
    // every update.
    const bool trackSteady = sim_PoseSteadySkip;
    const bool steady = trackSteady && IsSteadyPoseStep(worldTransform);
    if (steady && mPriorPoseMatches && gAniBoneWriteHook == nullptr && gAniPoseUpdatedHook == nullptr) {
      if (sim_PoseSleep && mPoseWatched) {
        // Added in our engine implementation (sim_PoseSleep): the next updates skip without this test until a wake. Not
        // with a storage manipulator, whose step follows the army's stored resources, nor with a foot plant manipulator
        // or a collision manipulator checking the terrain, whose steps read its height (FlattenMapRect changes it): no
        // wake here sees either. A script call that turns the terrain check on wakes the actor.
        bool unwatchedInput = false;
        for (auto* node = mManipulatorsByPrecedence.mNext;
             node != static_cast<TDatListItem<IAniManipulator, void>*>(&mManipulatorsByPrecedence);
             node = node->mNext) {
          const IAniManipulator* const manipulator = ListNodeToManipulator(node);
          if (manipulator == nullptr || !manipulator->mEnabled) {
            continue;
          }
          const std::type_info& type = typeid(*manipulator);
          const auto* const collision =
            type == typeid(CCollisionManipulator) ? static_cast<const CCollisionManipulator*>(manipulator) : nullptr;
          if (
            type == typeid(CStorageManipulator) || type == typeid(CFootPlantManipulator) ||
            (collision != nullptr && collision->mCollisionCallbacksEnabled && collision->mTerrainCollisionCheckEnabled)
          ) {
            unwatchedInput = true;
            break;
          }
        }
        mPoseAsleep = !unwatchedInput;
        if (mPoseAsleep) {
          mSparePose.reset(); // Added in our engine implementation (sim_PoseSpare): no update until a wake
        }
      }
      return;
    }
    if (++mFullPoseUpdates == 0u) {
      mFullPoseUpdates = 1u; // 0 is the stamp of a manipulator that never ran
    }
    std::uint32_t runCount = 0u;
#endif

#if SCFA_ARCH_64BIT
    UnwatchPoses(); // Added in our engine implementation (sim_PoseEditWatch): a pose may be released below; the end
                    // watches again
#endif
    mPose.swap(mPriorPose);

    // `mPose.reset(new CAniPose(*mPriorPose.px))`. The new frame starts as a copy of the pose just
    // retired, under a fresh control block; the referent this lane held before the swap is
    // released. Added in our engine implementation (sim_RecyclePose): when unique, overwrite
    // in-place without heap reallocation.
    bool started = false;
#if SCFA_ARCH_64BIT
    bool reused = false; // Added in our engine implementation (sim_PoseSpareCheck)
#endif
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    const bool recyclable = true;
#else
    // The memory of an 11-bone pose's array decides the address of a later formation.
    const bool recyclable = mPose == nullptr || mPose->mBones.size() != CAniPoseBoneArray::kBinaryLaneBones;
#endif
    if (sim_RecyclePose && recyclable && mPose != nullptr && mPose.use_count() == 1) {
      started =
        mPose->StartFromRest(*mPriorPose, worldTransform); // Added in our engine implementation (sim_PoseRestStart)
      if (!started) {
        mPose->OverwritePose(*mPriorPose);
      }
#if SCFA_ARCH_64BIT
      mSparePose.reset(); // Added in our engine implementation (sim_PoseSpare): nobody else holds this actor's poses
      reused = true;
#endif
    } else {
#if SCFA_ARCH_64BIT
      const SimBlockLane::CNumberTaken numberTaken; // by POSE_UpdateManipulators, for an 11-bone pose
      // Added in our engine implementation (sim_PoseSpare): someone else (a client's sync data, a recon record) still
      // holds the pose retired now, so the pose retired an update earlier is overwritten as above when it is free;
      // the one retired now waits its turn.
      if (sim_PoseSpare && TakeSparePose()) {
        started = mPose->StartFromRest(*mPriorPose, worldTransform);
        if (!started) {
          mPose->OverwritePose(*mPriorPose);
        }
        reused = true;
      } else if (sim_PoseDeltaRest) {
        // Added in our engine implementation (sim_PoseDeltaRest): the pose and its use count in one block, so the
        // recycle test above reads the pose's own first line instead of a separate count block.
        mPose = std::make_shared<CAniPose>(*mPriorPose);
      } else {
        mPose.reset(new CAniPose(*mPriorPose));
      }
#else
      mPose.reset(new CAniPose(*mPriorPose));
#endif
    }

    // The new pose has as many bones as the one it was copied from: no RememberPoseLane, whose write would take the
    // cache line of the unit's turn to a worker.
    if (!started) {
      mPose->UpdateBones();
      mPose->SetWorldTransform(worldTransform);
    }
#if SCFA_ARCH_64BIT
    if (sim_PoseSpareCheck && reused) {
      const SimBlockLane::CNumberTaken numberTaken; // the check changes no list
      std::size_t bone = 0u;
      if (const char* const what = ReusedPoseDifference(worldTransform, &bone); what != nullptr) {
        static std::atomic<int> sReported{0};
        if (sReported.fetch_add(1, std::memory_order_relaxed) < 30) {
          scfa::Warnf(
            "POSESPARE-CHECK: a pose started in a reused object differs from a new one: %s (bone %u of %u)",
            what,
            static_cast<unsigned>(bone),
            static_cast<unsigned>(mPose->mBones.size())
          );
        }
      }
    }
#endif

    const AniBoneWriteHook hook = gAniBoneWriteHook;
    std::vector<VTransform> before;
    if (hook != nullptr) {
      hook(mPose.get(), nullptr, -1);
    }

    auto* const listHead = static_cast<TDatListItem<IAniManipulator, void>*>(&mManipulatorsByPrecedence);
    for (auto* node = mManipulatorsByPrecedence.mNext; node != listHead;) {
      IAniManipulator* const manipulator = ListNodeToManipulator(node);
      const bool enabled = manipulator != nullptr && manipulator->mEnabled;

      // That ordering is load-bearing, not a scheduling artifact.
      node = node->mNext;

      if (enabled) {
        // The class is read before the update: the manipulator may delete itself inside it.
        // RTTI, not `GetClass()`: several manipulators (rotate, slide, slave, builder arm) inherit
        // IAniManipulator's and would all report the base class.
        const char* const manipulatorClass = hook != nullptr ? typeid(*manipulator).name() : nullptr;
        if (hook != nullptr) {
          before.clear();
          for (const CAniPoseBone& bone : mPose->mBones) {
            before.push_back(bone.mLocalTransform);
          }
        }

#if SCFA_ARCH_64BIT
        // Added in our engine implementation (sim_PoseSteadySkip): where it ran and what it writes, before
        // the update (which may call Lua and delete it); an animation manipulator's writes are known after
        // it, and it calls no Lua.
        bool writesKnownAfter = false;
        if (trackSteady) {
          manipulator->mPoseRunStamp = mFullPoseUpdates;
          manipulator->mPoseRunIndex = static_cast<std::uint8_t>(runCount < kPoseRunCountOverflow ? runCount : 0u);
          manipulator->mPoseWriteKind = POSE_PoseWriteKindBefore(*manipulator, writesKnownAfter);
          ++runCount;
        }
#endif

        // Result discarded at the call site.
        (void)manipulator->ManipulatorUpdate();

#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
        if (writesKnownAfter) {
          manipulator->mPoseWriteKind = POSE_PoseWriteKindAfter(*manipulator);
        }
#endif

        if (hook != nullptr) {
          int index = 0;
          for (const CAniPoseBone& bone : mPose->mBones) {
            if (
              static_cast<std::size_t>(index) < before.size() &&
              std::memcmp(&bone.mLocalTransform, &before[index], sizeof(VTransform)) != 0
            ) {
              hook(mPose.get(), manipulatorClass, index);
            }
            ++index;
          }
        }
      }
    }

#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSteadySkip): a steady update gave the pose the last one gave, so
    // the prior pose now holds the same one; what wrote the poses so far is in the stamps.
    mPoseRunCount = static_cast<std::uint8_t>(runCount < kPoseRunCountOverflow ? runCount : kPoseRunCountOverflow);
    mPriorPoseMatches = steady;
    mPoseEditStamp = mPose->EditCount();
    mPriorPoseEditStamp = mPriorPose->EditCount();
    WatchPoses(); // Added in our engine implementation (sim_PoseEditWatch)
#endif

    if (const AniPoseUpdatedHook updated = gAniPoseUpdatedHook; updated != nullptr) {
      updated(*this);
    }
  }

#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (sim_PoseSteadySkip).
   */
  bool CAniActor::IsSteadyPoseStep(
    const VTransform& worldTransform
  ) const
  {
    const CAniPose* const pose = mPose.get();
    const CAniPose* const priorPose = mPriorPose.get();
    if (pose == nullptr || priorPose == nullptr || mFullPoseUpdates == 0u || mPoseRunCount == kPoseRunCountOverflow) {
      return false;
    }
    if (mPoseWatched && sim_PoseEditWatch) {
      // sim_PoseEditWatch: no write reached either pose since the watch began, so the pose's world transform is still
      // the one kept here; neither pose is read.
      if (mPoseEdited != 0u || std::memcmp(&mSteadyWorld, &worldTransform, sizeof(VTransform)) != 0) {
        return false;
      }
    } else if (
      pose->EditCount() != mPoseEditStamp || priorPose->EditCount() != mPriorPoseEditStamp ||
      std::memcmp(&pose->mLocalTransform, &worldTransform, sizeof(VTransform)) != 0
    ) {
      return false;
    }

    // First the cheap tests of every manipulator (same ones, same order, a type whose steadiness is known), then
    // the predictions, so a unit with one changing manipulator costs no prediction.
    std::uint32_t index = 0u;
    const auto* const listHead = static_cast<const TDatListItem<IAniManipulator, void>*>(&mManipulatorsByPrecedence);
    for (const auto* node = listHead->mNext; node != listHead; node = node->mNext) {
      const IAniManipulator* const manipulator =
        ListNodeToManipulator(const_cast<TDatListItem<IAniManipulator, void>*>(node));
      if (manipulator == nullptr || !manipulator->mEnabled) {
        continue;
      }
      if (
        index >= kPoseRunCountOverflow || manipulator->mPoseRunStamp != mFullPoseUpdates ||
        manipulator->mPoseRunIndex != index || manipulator->mPoseWriteKind == IAniManipulator::kPoseWriteUnknown
      ) {
        return false;
      }
      ++index;
    }
    if (index != mPoseRunCount) {
      return false;
    }

    for (const auto* node = listHead->mNext; node != listHead; node = node->mNext) {
      const IAniManipulator* const manipulator =
        ListNodeToManipulator(const_cast<TDatListItem<IAniManipulator, void>*>(node));
      if (manipulator != nullptr && manipulator->mEnabled && !POSE_ManipulatorSteady(*manipulator)) {
        return false;
      }
    }
    return true;
  }
#endif

#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
  const char* CAniActor::WhyNotSteady(
    const VTransform& worldTransform
  ) const
  {
    if (!mPriorPoseMatches) {
      return "prior pose differs";
    }
    const CAniPose* const pose = mPose.get();
    const CAniPose* const priorPose = mPriorPose.get();
    if (pose == nullptr || priorPose == nullptr || mFullPoseUpdates == 0u || mPoseRunCount == kPoseRunCountOverflow) {
      return "no poses / first update";
    }
    if (mPoseEdited != 0u) {
      return "pose edited";
    }
    if (std::memcmp(&mSteadyWorld, &worldTransform, sizeof(VTransform)) != 0) {
      return "world moved";
    }
    std::uint32_t index = 0u;
    const auto* const listHead = static_cast<const TDatListItem<IAniManipulator, void>*>(&mManipulatorsByPrecedence);
    for (const auto* node = listHead->mNext; node != listHead; node = node->mNext) {
      const IAniManipulator* const manipulator =
        ListNodeToManipulator(const_cast<TDatListItem<IAniManipulator, void>*>(node));
      if (manipulator == nullptr || !manipulator->mEnabled) {
        continue;
      }
      if (manipulator->mPoseRunStamp != mFullPoseUpdates || manipulator->mPoseRunIndex != index) {
        return "manipulator set changed";
      }
      if (manipulator->mPoseWriteKind == IAniManipulator::kPoseWriteUnknown) {
        return "manipulator kind unknown";
      }
      if (!POSE_ManipulatorSteady(*manipulator)) {
        return typeid(*manipulator).name();
      }
      ++index;
    }
    if (index != mPoseRunCount) {
      return "manipulator count changed";
    }
    return "steady";
  }
#endif

#if SCFA_ARCH_64BIT
  namespace
  {
    /**
     * sim_PoseSleep: a thread waiting on a manipulator changes whether its step is steady (it signals waiters).
     */
    void WakeOnManipulatorWait(
      CTaskEvent* const event
    )
    {
      if (auto* const manipulator = dynamic_cast<IAniManipulator*>(event); manipulator != nullptr) {
        POSE_WakeActor(manipulator->mOwnerActor);
      }
    }
    struct SInstallManipulatorWaitWake
    {
      SInstallManipulatorWaitWake() noexcept
      {
        gTaskEventWaitAdded = &WakeOnManipulatorWait;
      }
    };
    SInstallManipulatorWaitWake sInstallManipulatorWaitWake;
  } // namespace
#endif

  AniBoneWriteHook gAniBoneWriteHook = nullptr;
  AniPoseUpdatedHook gAniPoseUpdatedHook = nullptr;

  void POSE_SetKeepClientHandles(
    const bool keep
  ) noexcept
  {
    gKeepClientPoseHandles = keep;
  }

  bool POSE_KeepClientHandles() noexcept
  {
    return gKeepClientPoseHandles;
  }

  bool POSE_HoldClientHandles(
    const CAniActor& actor
  ) noexcept
  {
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    (void)actor;
    return gKeepClientPoseHandles;
#else
    return gKeepClientPoseHandles ||
      (actor.mPose.get() != nullptr && actor.mPose->mBones.size() == CAniPoseBoneArray::kBinaryLaneBones);
#endif
  }

  void CAniActor::LoadForUpdate(
    const int stage
  ) const noexcept
  {
    const char* const self = reinterpret_cast<const char*>(this);
    const auto* const head = static_cast<const TDatListItem<IAniManipulator, void>*>(&mManipulatorsByPrecedence);
    if (stage == 0) {
      __builtin_prefetch(self);
      __builtin_prefetch(self + 64);
      return;
    }
    const auto* node = head->mNext;
    if (stage == 1) {
#if SCFA_ARCH_64BIT
      // sim_PoseEditWatch: a pose that was steady and is still unwritten is likely not read this step.
      if (!(mPoseWatched && mPoseEdited == 0u && mPriorPoseMatches && sim_PoseEditWatch)) {
        __builtin_prefetch(mPose.get());
      }
#else
      __builtin_prefetch(mPose.get());
#endif
      if (node != head) {
        __builtin_prefetch(node);
        __builtin_prefetch(ListNodeToManipulator(const_cast<TDatListItem<IAniManipulator, void>*>(node)));
      }
      return;
    }
    if (node != head && node->mNext != head) { // one hop: the first manipulator arrived in stage 1
      __builtin_prefetch(node->mNext);
      __builtin_prefetch(ListNodeToManipulator(const_cast<TDatListItem<IAniManipulator, void>*>(node->mNext)));
    }
  }

  bool CAniActor::AllEnabledManipulators(
    bool (*const test)(const IAniManipulator& manipulator)
  ) const
  {
    auto* const listHead = const_cast<TDatListItem<IAniManipulator, void>*>(
      static_cast<const TDatListItem<IAniManipulator, void>*>(&mManipulatorsByPrecedence)
    );
    for (auto* node = listHead->mNext; node != listHead; node = node->mNext) {
      const IAniManipulator* const manipulator = ListNodeToManipulator(node);
      if (manipulator != nullptr && manipulator->mEnabled && !test(*manipulator)) {
        return false;
      }
    }
    return true;
  }

  /**
   * Resolves one Lua bone selector (index/name/nil) into a validated bone
   * index for this actor's current skeleton.
   */
  int CAniActor::ResolveBoneIndex(
    LuaPlus::LuaStackObject& boneArg
  )
  {
    LuaPlus::LuaState* const state = boneArg.m_state;
    lua_State* const rawState = state ? state->m_state : nullptr;
    const int stackIndex = boneArg.m_stackIndex;
    if (state == nullptr || rawState == nullptr) {
      return -1;
    }

    if (lua_type(rawState, stackIndex) == LUA_TNUMBER) {
      if (lua_type(rawState, stackIndex) != LUA_TNUMBER) {
        boneArg.TypeError("integer");
      }

      const int boneIndex = fa::TruncateToInt(lua_tonumber(rawState, stackIndex));
      bool isInvalid = true;
      if (boneIndex >= -2) {
        const std::shared_ptr<const CAniSkel> skeleton = GetSkeleton();
        const int boneCount = skeleton ? static_cast<int>(skeleton->mBones.size()) : 0;
        isInvalid = boneIndex >= boneCount;
      }

      if (isInvalid) {
        LuaPlus::LuaState::Error(state, "Arg %d: illegal bone index (%d)", stackIndex, boneIndex);
      }
      return boneIndex;
    }

    if (lua_isstring(rawState, stackIndex) != 0) {
      const char* boneName = lua_tostring(rawState, stackIndex);
      if (boneName == nullptr) {
        boneArg.TypeError("string");
        boneName = "";
      }

      const std::shared_ptr<const CAniSkel> skeleton = GetSkeleton();
      const int boneIndex = skeleton ? skeleton->FindBoneIndex(boneName) : -1;
      if (boneIndex < 0) {
        const LuaPlus::LuaObject boneIdentifier(boneArg);
        LuaPlus::LuaState::Error(state, "Arg %d: unit misses bone \"%s\".", stackIndex, boneIdentifier.ToString());
      }
      return boneIndex;
    }

    if (lua_type(rawState, stackIndex) == LUA_TNIL) {
      return -1;
    }

    LuaPlus::LuaState::Error(state, "Arg %d: illegal bone identifier; must be string, integer, or nil", stackIndex);
    return -1;
  }

  /**
   * Enables/disables all manipulator watch-bone bindings that target one
   * exact bone index.
   */
  void CAniActor::EnableBoneIndex(
    const bool enabled,
    const int index
  )
  {
    auto* const listHead = static_cast<TDatListItem<IAniManipulator, void>*>(&mManipulatorsByPrecedence);
    for (auto* node = mManipulatorsByPrecedence.mNext; node != listHead; node = node->mNext) {
      IAniManipulator* const manipulator = ListNodeToManipulator(node);
      if (!manipulator) {
        continue;
      }

      for (SAniManipBinding* binding = manipulator->mWatchBones.begin(); binding != manipulator->mWatchBones.end();
           ++binding) {
        if (binding->mBoneIndex != index) {
          continue;
        }

        if (enabled) {
          binding->mFlags |= kWatchBoneEnabledFlag;
        } else {
          binding->mFlags &= ~kWatchBoneEnabledFlag;
        }
        break;
      }
    }
  }

  /**
   * Enables/disables the first wildcard-matching watch-bone binding per
   * manipulator.
   */
  void CAniActor::EnableBoneString(
    const char* const boneName,
    const bool enabled
  )
  {
    auto* const listHead = static_cast<TDatListItem<IAniManipulator, void>*>(&mManipulatorsByPrecedence);
    for (auto* node = mManipulatorsByPrecedence.mNext; node != listHead; node = node->mNext) {
      IAniManipulator* const manipulator = ListNodeToManipulator(node);
      if (!manipulator) {
        continue;
      }

      (void)SetManipulatorWatchBoneEnabledByPattern(manipulator, boneName, enabled);
    }
  }

  /**
   * Deletes each manipulator whose watch-bone list contains `index`.
   */
  void CAniActor::KillManipulatorByBoneIndex(
    const int index
  )
  {
    DeleteMatchingManipulators(this, [index](const IAniManipulator& manipulator) {
      return ManipulatorHasWatchBoneIndex(&manipulator, index);
    });
  }

  /**
   * Deletes each manipulator that has at least one watch bone whose skeleton
   * name wildcard-matches `bonePattern`.
   */
  void CAniActor::KillManipulatorsByBonePattern(
    const char* const bonePattern
  )
  {
    DeleteMatchingManipulators(this, [bonePattern](const IAniManipulator& manipulator) {
      return ManipulatorHasWatchBonePattern(&manipulator, bonePattern);
    });
  }

  /**
   * Deletes the exact manipulator object when found in this actor's precedence
   * list.
   */
  void CAniActor::KillManipulator(
    IAniManipulator* const manipulator
  )
  {
    if (manipulator == nullptr) {
      return;
    }

    auto* const listHead = static_cast<TDatListItem<IAniManipulator, void>*>(&mManipulatorsByPrecedence);
    for (auto* node = mManipulatorsByPrecedence.mNext; node != listHead; node = node->mNext) {
      IAniManipulator* const current = ListNodeToManipulator(node);
      if (current != manipulator) {
        continue;
      }

      delete current;
      return;
    }
  }

  CAniActorTypeInfo::CAniActorTypeInfo()
  {
    scfa::PreRegisterRType(typeid(CAniActor), this);
  }

  CAniActorTypeInfo::~CAniActorTypeInfo() = default;

  const char* CAniActorTypeInfo::GetName() const
  {
    return "CAniActor";
  }

  void CAniActorTypeInfo::Init()
  {
    size_ = sizeof(CAniActor);
    scfa::RType::Init();
    Finish();
  }

  /**
   * Constructs the static `CAniActorTypeInfo` object.
   */
  void register_CAniActorTypeInfo()
  {
    (void)AcquireCAniActorTypeInfo();
  }

  /**
   * Forces this translation unit's global `CAniActorSerializer` instance to link into the reflection bootstrap
   * sequence.
   */
  void register_CAniActorSerializer()
  {
    (void)gCAniActorSerializer;
  }
} // namespace moho

namespace
{
  struct CAniActorStartupBootstrap
  {
    CAniActorStartupBootstrap()
    {
      moho::register_CAniActorTypeInfo();
      moho::register_CAniActorSerializer();
    }
  };

  [[maybe_unused]] CAniActorStartupBootstrap gCAniActorStartupBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CAniActorTypeInfo_22c0a4,
  moho::register_CAniActorTypeInfo
)

namespace moho
{
  struct CAniActorConstruct : scfa::SerConstructHelper<CAniActor>
  {};
} // namespace moho

namespace
{
  moho::CAniActorConstruct gCAniActorConstruct;
} // namespace
