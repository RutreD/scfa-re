// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CAniPose.h"

#include <cstring>
#include <bit>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <typeinfo>

#include <intrin.h>

#include "platform/SpinPause.h"

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "moho/animation/CAniSkel.h"
#include "moho/math/QuaternionMath.h"
#include "moho/console/CConCommand.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/SimKeyframe.h"

namespace
{
  bool sim_FastBoneUpdates = true;
  moho::TConVar<bool> gTConVar_sim_FastBoneUpdates(
    "sim_FastBoneUpdates",
    "Bypasses redundant GetBone lookups and pose hierarchy rebuilds when skeleton matches.",
    &sim_FastBoneUpdates
  );

  bool sim_PoseRestStart = true;
  moho::TConVar<bool> gTConVar_sim_PoseRestStart(
    "sim_PoseRestStart",
    "A unit's new pose starts from the rest pose without copying the bones that overwrites (same results)",
    &sim_PoseRestStart
  );

  /**
   * See `scfa::SerSaveLoadHelper<T>`'s class-level comment in Reflection.h.
   */
  moho::CAniPoseSerializer gCAniPoseSerializer;

  /**
   * same shape as gCAniPoseSerializer above, for
   * `scfa::SerSaveLoadHelper<CAniPoseBone>`.
   */
  moho::CAniPoseBoneSerializer gCAniPoseBoneSerializer;

  /**
   * Forces this translation unit's global `CAniPoseSerializer` instance to link
   * into the reflection bootstrap sequence.
   */
  void register_CAniPoseSerializer()
  {
    (void)gCAniPoseSerializer;
  }

  /**
   * Same forcing role as `register_CAniPoseSerializer`, for
   * `gCAniPoseBoneSerializer`.
   */
  void register_CAniPoseBoneSerializer()
  {
    (void)gCAniPoseBoneSerializer;
  }

  struct CAniPoseSerializerStartupBootstrap
  {
    CAniPoseSerializerStartupBootstrap()
    {
      register_CAniPoseSerializer();
      register_CAniPoseBoneSerializer();
    }
  };

  [[maybe_unused]] CAniPoseSerializerStartupBootstrap gCAniPoseSerializerStartupBootstrap;

  [[nodiscard]] moho::VTransform MakeIdentityPoseTransform() noexcept
  {
    moho::VTransform transform{};
    transform.orient_.w = 1.0f;
    transform.orient_.x = 0.0f;
    transform.orient_.y = 0.0f;
    transform.orient_.z = 0.0f;
    transform.pos_.x = 0.0f;
    transform.pos_.y = 0.0f;
    transform.pos_.z = 0.0f;
    return transform;
  }

  /**
   * Initializes one pose-bone array runtime lane set to use its inline storage
   * block: begin/end/original point at inline, capacity points one element past.
   */
  [[nodiscard]] moho::CAniPoseBoneArray* InitializePoseBoneArrayInlineLanes(
    moho::CAniPoseBoneArray* const storage
  ) noexcept
  {
    storage->mBegin = &storage->mInlineStorage;
    storage->mEnd = &storage->mInlineStorage;
    storage->mCapacity = &storage->mInlineStorage + 1;
    storage->mOriginal = &storage->mInlineStorage;
    return storage;
  }

  void InitializePoseBonesInlineStorage(
    moho::CAniPose& pose
  )
  {
    (void)InitializePoseBoneArrayInlineLanes(&pose.mBones);
  }

  [[nodiscard]] bool PoseTransformDiffers(
    const moho::VTransform& lhs,
    const moho::VTransform& rhs
  ) noexcept
  {
    return lhs.pos_ != rhs.pos_ || lhs.orient_ != rhs.orient_;
  }

  /**
   * `CAniPoseBone::mCompositeDirty` states.
   */
  constexpr std::uint8_t kCompositeValid = 0u;
  constexpr std::uint8_t kCompositeDirty = 1u;
  constexpr std::uint8_t kCompositeBusy = 2u;

  /**
   * Reads a source bone's flag for copying. A bone that another thread is recomputing right now is
   * copied as dirty, so the copy never waits on a recompute nobody will publish to it.
   */
  [[nodiscard]] std::uint8_t LoadCopyableCompositeState(
    const moho::CAniPoseBone& source
  ) noexcept
  {
    const std::uint8_t state =
      std::atomic_ref<std::uint8_t>(const_cast<std::uint8_t&>(source.mCompositeDirty)).load(std::memory_order_acquire);
    return state == kCompositeBusy ? kCompositeDirty : state;
  }

} // namespace

#if SCFA_ARCH_64BIT
namespace moho
{
  bool sim_PoseVisibilityToken = true;
  TConVar<bool> gTConVar_sim_PoseVisibilityToken(
    "sim_PoseVisibilityToken",
    "A pose skips copying the previous pose's bone visible flags when both already hold the same ones (64-bit; same "
    "results).",
    &sim_PoseVisibilityToken
  );

  bool sim_PoseDeltaRest = true;
  TConVar<bool> gTConVar_sim_PoseDeltaRest(
    "sim_PoseDeltaRest",
    "A unit's new pose puts back to rest only the bones written since it was last at rest, and marks only those and "
    "the bones below them for a rebuild (64-bit; same results).",
    &sim_PoseDeltaRest
  );

  std::uint32_t NewVisibilityToken() noexcept
  {
    static std::atomic<std::uint32_t> sNext{0u};
    std::uint32_t token = sNext.fetch_add(1u, std::memory_order_relaxed) + 1u;
    while (token == 0u) {
      token = sNext.fetch_add(1u, std::memory_order_relaxed) + 1u;
    }
    return token;
  }
} // namespace moho
#endif

namespace moho
{
  scfa::RType* CAniPoseBone::sType = nullptr;
  scfa::RType* CAniPose::sType = nullptr;

  /**
   * Copy-constructs one pose-bone lane including transform payload, owning pose
   * link, parent link, and visibility flags.
   */
  CAniPoseBone::CAniPoseBone(
    const CAniPoseBone& copy
  )
    : mCompositeDirty(LoadCopyableCompositeState(copy))
    , mCompositeIsLocal(copy.mCompositeIsLocal)
    , mLocalTransform(copy.mLocalTransform)
    , mIdx(copy.mIdx)
    , mPose(copy.mPose)
    , mParent(copy.mParent)
  {
    // The flag is loaded first (above) so a composite published by another thread is copied whole.
    mCompositeTransform = copy.mCompositeTransform;
    mVisible = copy.mVisible;
    mSkipNextInterp = copy.mSkipNextInterp;
  }

  /**
   * Copy-assigns one pose-bone lane field-by-field (mirroring the copy-ctor),
   * emitting the FST/FLD per-field copy the release binary uses.
   */
  CAniPoseBone& CAniPoseBone::operator=(
    const CAniPoseBone& copy
  ) noexcept
  {
    // Flag before transform, as in the copy constructor.
    mCompositeDirty = LoadCopyableCompositeState(copy);
    mCompositeTransform = copy.mCompositeTransform;
    mCompositeIsLocal = copy.mCompositeIsLocal;
    mLocalTransform = copy.mLocalTransform;
    mIdx = copy.mIdx;
    mPose = copy.mPose;
    mParent = copy.mParent;
    mVisible = copy.mVisible;
    mSkipNextInterp = copy.mSkipNextInterp;
    return *this;
  }

  /**
   * Applies one local-space quaternion delta to this bone orientation and marks the owning pose lane dirty for
   * composite rebuild.
   */
  void CAniPoseBone::Rotate(
    const moho::math::Quaternionf& rotation
  )
  {
    mLocalTransform.orient_ = MultiplyQuat(mLocalTransform.orient_, rotation);
    if (mPose != nullptr) {
      mPose->MarkBoneDirty(mIdx);
    }
  }

  /**
   * Replaces this bone local transform and marks the owning pose lane dirty.
   */
  void CAniPoseBone::SetLocalTransform(
    const VTransform& transform
  )
  {
    mLocalTransform = transform;
    if (mPose != nullptr) {
      mPose->MarkBoneDirty(mIdx);
    }
  }

  /**
   * Returns this bone composite transform, lazily rebuilding from parent/local
   * lanes when the dirty flag is set.
   */
  const VTransform& CAniPoseBone::GetCompositeTransform() const
  {
    auto* const self = const_cast<CAniPoseBone*>(this);

    // That happens when sim jobs aim at another unit's bone, or when the render thread reads a pose
    // the sim still reads. The byte now doubles as a publication flag. Exactly one reader claims the
    // recompute (dirty -> busy); the others wait for the published value.
    std::atomic_ref<std::uint8_t> state(self->mCompositeDirty);
    for (;;) {
      std::uint8_t observed = state.load(std::memory_order_acquire);
      if (observed == kCompositeValid) {
        return self->mCompositeTransform;
      }
      if (observed == kCompositeBusy) {
        platform::SpinPause();
        continue;
      }
      if (state.compare_exchange_weak(observed, kCompositeBusy, std::memory_order_acquire, std::memory_order_relaxed)) {
        break;
      }
    }

    // These two arms were swapped here. Skeleton bones carry the flag clear, so
    // every bone took the local-only arm, the pose root was never folded in,
    // and every skinned mesh was posed at the world origin - which is why units
    // were submitted to D3D each frame and never appeared.
    if (self->mCompositeIsLocal == 0u) {
      if (self->mParent != nullptr) {
        self->mCompositeTransform = VTransform::Compose(self->mLocalTransform, self->mParent->GetCompositeTransform());
      } else if (self->mPose != nullptr) {
        self->mCompositeTransform = VTransform::Compose(self->mLocalTransform, self->mPose->mLocalTransform);
      } else {
        self->mCompositeTransform = self->mLocalTransform;
      }
    } else {
      self->mCompositeTransform = self->mLocalTransform;
    }

    state.store(kCompositeValid, std::memory_order_release);
    return self->mCompositeTransform;
  }

  /**
   * Resolves this pose-bone lane into the owning skeleton-bone lane and
   * returns null when the bone index is not valid for that skeleton.
   */
  const SAniSkelBone* CAniPoseBone::ResolveSkeletonBone() const
  {
    const std::shared_ptr<const CAniSkel> skeletonHandle = mPose->GetSkeleton();
    const CAniSkel* const skeleton = skeletonHandle.get();
    const SAniSkelBone* const bonesBegin = skeleton->mBones.begin();
    const std::uint32_t boneIndex = static_cast<std::uint32_t>(mIdx);
    if (bonesBegin && boneIndex < static_cast<std::uint32_t>(skeleton->mBones.end() - bonesBegin)) {
      return bonesBegin + boneIndex;
    }
    return nullptr;
  }

  /**
   * Returns the bone-name string for this pose-bone, resolved through the pose's skeleton's `mBones[mIdx].mBoneName`
   * (bone-name slot of `SAniSkelBone`).
   */
  const char* CAniPoseBone::GetBoneName() const
  {
    const std::shared_ptr<const CAniSkel> skeletonHandle = mPose->GetSkeleton();
    const CAniSkel* const skeleton = skeletonHandle.get();
    const SAniSkelBone* const bonesBegin = skeleton->mBones.begin();
    const std::uint32_t boneIndex = static_cast<std::uint32_t>(mIdx);

    const SAniSkelBone* targetBone = nullptr;
    if (bonesBegin && boneIndex < static_cast<std::uint32_t>(skeleton->mBones.end() - bonesBegin)) {
      targetBone = bonesBegin + boneIndex;
    }

    return (targetBone != nullptr) ? targetBone->mBoneName : nullptr;
  }

  std::uint32_t CAniPoseBone::SetVisibleRecur(
    const bool visible
  )
  {
    std::uint32_t boneCount = 0;
    if (mPose != nullptr) {
      CAniPoseBone* const bonesBegin = mPose->mBones.begin();
      CAniPoseBone* const bonesEnd = mPose->mBones.end();
      if (bonesBegin != nullptr && bonesEnd != nullptr && bonesBegin <= bonesEnd) {
        boneCount = static_cast<std::uint32_t>(bonesEnd - bonesBegin);
        for (std::uint32_t index = 0; index < boneCount; ++index) {
          CAniPoseBone& candidate = bonesBegin[static_cast<std::size_t>(index)];
          if (candidate.mParent == this) {
            (void)candidate.SetVisibleRecur(visible);
          }
        }
      }
    }

    mVisible = visible ? 1u : 0u;
    if (!visible && mPose != nullptr) {
      mPose->NoteBoneHidden();
    } else if (mPose != nullptr) {
      mPose->NoteBoneShown();
    }
    return boneCount;
  }

  /**
   * Writes one bone's local-space flag, local transform lane, visibility, and
   * skip-interpolation flag in archive order.
   */
  void CAniPoseBone::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    archive->WriteBool(mCompositeIsLocal);

    const scfa::RRef nullOwner{};
    archive->Write(scfa::RTypeOf<moho::VTransform>(), &mLocalTransform, nullOwner);

    archive->WriteBool(mVisible);
    archive->WriteBool(mSkipNextInterp);
  }

  void CAniPoseBone::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    mCompositeDirty = 1u;
    if (mPose != nullptr) {
      mPose->ForgetKnownState();
    }

    bool compositeIsLocal = false;
    archive->ReadBool(&compositeIsLocal);
    mCompositeIsLocal = compositeIsLocal ? 1u : 0u;

    const scfa::RRef nullOwner{};
    archive->Read(scfa::RTypeOf<moho::VTransform>(), &mLocalTransform, nullOwner);

    bool visible = false;
    archive->ReadBool(&visible);
    mVisible = visible ? 1u : 0u;

    bool skipNextInterp = false;
    archive->ReadBool(&skipNextInterp);
    mSkipNextInterp = skipNextInterp ? 1u : 0u;
  }

  /**
   * Stores the pose's skeleton handle and source scale, then builds one pose bone per skeleton bone, seeded from the
   * skeleton's rest pose: the rest offset scaled by `scale`, the rest orientation verbatim.
   */
  CAniPose::CAniPose(
    const std::shared_ptr<const CAniSkel> skeleton,
    const float scale
  )
    : mSkeleton(skeleton)
    , mScale(scale)
    , mLocalTransform(MakeIdentityPoseTransform())
    , mMaxOffset(scfa::nInf)
  {
    InitializePoseBonesInlineStorage(*this);

    if (!mSkeleton) {
      mSkeleton = CAniSkel::GetDefaultSkeleton();
    }

    // Bone count comes straight off the skeleton's own array (zero when the
    // array is unallocated).
    const std::uint32_t boneCount = mSkeleton ? static_cast<std::uint32_t>(mSkeleton->mBones.size()) : 0u;

    CAniPoseBone fillBone{};
    fillBone.mCompositeTransform = MakeIdentityPoseTransform();
    fillBone.mLocalTransform = MakeIdentityPoseTransform();
    mBones.resize(boneCount, fillBone);

    CAniPoseBone* const bonesBegin = mBones.begin();
    if (bonesBegin == nullptr) {
      return;
    }

    mKnownState = kBonesAtRest | kAllBonesVisible;
#if SCFA_ARCH_64BIT // sim_PoseDeltaRest
    mWrittenBones = 0u;
#endif
    for (std::uint32_t index = 0; index < boneCount; ++index) {
      const SAniSkelBone* const skeletonBone = mSkeleton->GetBone(index);
      if (skeletonBone == nullptr) {
        mKnownState = 0u;
#if SCFA_ARCH_64BIT // sim_PoseDeltaRest
        mWrittenBones = kAllBonesWritten;
#endif
        continue;
      }

      CAniPoseBone& poseBone = bonesBegin[index];
      poseBone.mPose = this;
      poseBone.mIdx = static_cast<std::int32_t>(index);

      // Bones start visible - this is what keeps a freshly posed unit on
      // screen, since FillInstanceBonePalettes parks any bone with mVisible == 0
      // at kHiddenBoneDepth.
      poseBone.mVisible = 1u;
      poseBone.mSkipNextInterp = 0u;

      const std::int32_t parentIndex = skeletonBone->mParentBoneIndex;
      poseBone.mParent = (parentIndex >= 0 && static_cast<std::uint32_t>(parentIndex) < boneCount)
        ? &bonesBegin[static_cast<std::uint32_t>(parentIndex)]
        : nullptr;

      // Rest position from the skeleton bone scaled by `scale`, rest
      // orientation verbatim -- the same rest transform UpdateBones
      // and MoveManipulator use.
      const VTransform& rest = skeletonBone->mLocalTransform;
      poseBone.mLocalTransform.pos_.x = rest.pos_.x * scale;
      poseBone.mLocalTransform.pos_.y = rest.pos_.y * scale;
      poseBone.mLocalTransform.pos_.z = rest.pos_.z * scale;
      poseBone.mLocalTransform.orient_ = rest.orient_;

      poseBone.mCompositeDirty = 1u;
      poseBone.mCompositeIsLocal = 0u;
    }
  }

  /**
   * Initializes one pose to default storage/layout lanes and then overwrites
   * that state from `copy`.
   */
  CAniPose::CAniPose(
    const CAniPose& copy
  )
    : mSkeleton()
    , mScale(0.0f)
    , mLocalTransform(MakeIdentityPoseTransform())
    , mMaxOffset(0.0f)
  {
    InitializePoseBonesInlineStorage(*this);
    OverwritePose(copy);
  }

  /**
   * Releases `mBones`' heap storage when it has grown past its single inline bone slot (`mBegin != mOriginal`): frees
   * the heap buffer, rebinds `begin`/`capacity` back to inline storage.
   */
  CAniPose::~CAniPose()
  {
    if (mBones.mBegin != mBones.mOriginal) {
      mBones.FreeHeapBones();
      mBones.mBegin = mBones.mOriginal;
      mBones.mCapacity = mBones.mOriginal + 1;
    }
    mBones.mEnd = mBones.mBegin;
  }

  /**
   * Copies pose-level state and rebuilds destination per-bone parent pointers
   * from the destination skeleton bone hierarchy.
   */
  void CAniPose::OverwritePose(
    const CAniPose& copy
  )
  {
    NoteVisibilityWritten(); // Added in our engine implementation (sim_PoseVisibilityToken): the bones' visible flags
                             // are copied below
    mSkeleton = copy.mSkeleton;
    mScale = copy.mScale;
    mLocalTransform = copy.mLocalTransform;
    mMaxOffset = copy.mMaxOffset;
    mKnownState = copy.mKnownState;
#if SCFA_ARCH_64BIT                     // sim_PoseDeltaRest
    mWrittenBones = copy.mWrittenBones; // every bone below is copied, transform and flags
#endif

    CAniPoseBone fillBone{};
    fillBone.mCompositeTransform = MakeIdentityPoseTransform();
    fillBone.mCompositeDirty = 1u;
    fillBone.mCompositeIsLocal = 0u;
    fillBone.mLocalTransform = MakeIdentityPoseTransform();
    fillBone.mIdx = 0;
    fillBone.mPose = nullptr;
    fillBone.mParent = nullptr;
    fillBone.mVisible = 0u;
    fillBone.mSkipNextInterp = 0u;

    const CAniPoseBone* const sourceBegin = copy.mBones.begin();
    const CAniPoseBone* const sourceEnd = copy.mBones.end();
    const std::uint32_t boneCount =
      (sourceBegin && sourceEnd && sourceEnd >= sourceBegin) ? static_cast<std::uint32_t>(sourceEnd - sourceBegin) : 0u;

    if (boneCount == 0u || sourceBegin == nullptr) {
      mBones.resize(0, fillBone);
      return;
    }

    CAniPoseBone* const existingBegin = mBones.begin();
    // Fast path: if skeleton and bone count match, we are recycling an existing pose buffer.
    // The skeleton hierarchy (mParent, mPose, mIdx) is already established and identical.
    if (sim_FastBoneUpdates && mSkeleton == copy.mSkeleton && mBones.size() == boneCount && existingBegin != nullptr) {
      for (std::uint32_t index = 0; index < boneCount; ++index) {
        CAniPoseBone& destinationBone = existingBegin[index];
        const CAniPoseBone& sourceBone = sourceBegin[index];

        destinationBone.mVisible = sourceBone.mVisible;
        destinationBone.mSkipNextInterp = sourceBone.mSkipNextInterp;
        destinationBone.mLocalTransform = sourceBone.mLocalTransform;
        destinationBone.mCompositeDirty = 1u;
        destinationBone.mCompositeIsLocal = sourceBone.mCompositeIsLocal;
      }
      return;
    }

    mBones.resize(boneCount, fillBone);

    CAniPoseBone* const destinationBegin = mBones.begin();
    if (destinationBegin == nullptr) {
      return;
    }

    for (std::uint32_t index = 0; index < boneCount; ++index) {
      CAniPoseBone& destinationBone = destinationBegin[index];
      const CAniPoseBone& sourceBone = sourceBegin[index];

      destinationBone.mPose = this;
      destinationBone.mIdx = static_cast<std::int32_t>(index);
      destinationBone.mVisible = sourceBone.mVisible;
      destinationBone.mSkipNextInterp = sourceBone.mSkipNextInterp;

      std::int32_t parentIndex = -1;
      if (mSkeleton) {
        const SAniSkelBone* const skeletonBone = mSkeleton->GetBone(index);
        if (skeletonBone) {
          parentIndex = skeletonBone->mParentBoneIndex;
        }
      }

      if (parentIndex >= 0 && parentIndex < static_cast<std::int32_t>(boneCount)) {
        destinationBone.mParent = &destinationBegin[parentIndex];
      } else {
        destinationBone.mParent = nullptr;
      }

      destinationBone.mLocalTransform = sourceBone.mLocalTransform;
      destinationBone.mCompositeDirty = 1u;
      destinationBone.mCompositeIsLocal = sourceBone.mCompositeIsLocal;
    }
  }

  /**
   * Seeds destination pose-bone local transforms from skeleton bind lanes and
   * resets per-bone composite invalidation flags.
   */
  void CAniPose::UpdateBones()
  {
    CAniPoseBone* const destinationBegin = mBones.begin();
    CAniPoseBone* const destinationEnd = mBones.end();
    if (destinationBegin == nullptr || destinationEnd == nullptr || destinationEnd <= destinationBegin) {
      return;
    }

    const CAniSkel* const skeleton = mSkeleton.get();
    if (skeleton == nullptr) {
      return;
    }

    const std::int32_t destinationBoneCount = static_cast<std::int32_t>(destinationEnd - destinationBegin);
    const float scale = mScale;
#if SCFA_ARCH_64BIT
    NoteEdited(); // Added in our engine implementation (sim_PoseSteadySkip)
#endif
    if (destinationBoneCount <= static_cast<std::int32_t>(skeleton->mBones.size())) {
      mKnownState |= kBonesAtRest;
#if SCFA_ARCH_64BIT // sim_PoseDeltaRest
      mWrittenBones = 0u;
#endif
    } else {
      NoteBoneWritten();
    }

    if (sim_FastBoneUpdates) {
      const SAniSkelBone* const skeletonBegin = skeleton->mBones.begin();
      const std::int32_t skeletonCount = static_cast<std::int32_t>(skeleton->mBones.size());
      if (skeletonBegin == nullptr || skeletonCount <= 0) {
        return;
      }
      const std::int32_t count = (destinationBoneCount < skeletonCount) ? destinationBoneCount : skeletonCount;

      if (scale == 1.0f) {
        for (std::int32_t index = 0; index < count; ++index) {
          const SAniSkelBone& skeletonBone = skeletonBegin[index];
          CAniPoseBone& destinationBone = destinationBegin[index];

          destinationBone.mLocalTransform = skeletonBone.mLocalTransform;
          destinationBone.mCompositeDirty = 1u;
          destinationBone.mSkipNextInterp = 0u;
          destinationBone.mCompositeIsLocal = 0u;
        }
      } else {
        for (std::int32_t index = 0; index < count; ++index) {
          const SAniSkelBone& skeletonBone = skeletonBegin[index];
          const VTransform& rest = skeletonBone.mLocalTransform;
          CAniPoseBone& destinationBone = destinationBegin[index];

          destinationBone.mLocalTransform.pos_.x = rest.pos_.x * scale;
          destinationBone.mLocalTransform.pos_.y = rest.pos_.y * scale;
          destinationBone.mLocalTransform.pos_.z = rest.pos_.z * scale;
          destinationBone.mLocalTransform.orient_ = rest.orient_;

          destinationBone.mCompositeDirty = 1u;
          destinationBone.mSkipNextInterp = 0u;
          destinationBone.mCompositeIsLocal = 0u;
        }
      }
    } else {
      for (std::int32_t index = 0; index < destinationBoneCount; ++index) {
        const SAniSkelBone* const skeletonBone = skeleton->GetBone(static_cast<std::uint32_t>(index));
        if (skeletonBone == nullptr) {
          continue;
        }

        // The skeleton bone's rest transform is copied lane for lane
        // -- orientation verbatim, position scaled.
        const VTransform& rest = skeletonBone->mLocalTransform;
        CAniPoseBone& destinationBone = destinationBegin[index];
        destinationBone.mLocalTransform.pos_.x = rest.pos_.x * scale;
        destinationBone.mLocalTransform.pos_.y = rest.pos_.y * scale;
        destinationBone.mLocalTransform.pos_.z = rest.pos_.z * scale;
        destinationBone.mLocalTransform.orient_ = rest.orient_;

        destinationBone.mCompositeDirty = 1u;
        destinationBone.mSkipNextInterp = 0u;
        destinationBone.mCompositeIsLocal = 0u;
      }
    }
  }

  bool CAniPose::StartFromRest(
    const CAniPose& previous,
    const VTransform& worldTransform
  )
  {
    const CAniSkel* const skeleton = previous.mSkeleton.get();
    const std::size_t boneCount = previous.mBones.size();
    CAniPoseBone* const bones = mBones.begin();
    const CAniPoseBone* const previousBones = previous.mBones.begin();
    if (
      !sim_PoseRestStart || !sim_FastBoneUpdates || skeleton == nullptr || skeleton != mSkeleton.get() ||
      mBones.size() != boneCount || boneCount == 0u || boneCount > skeleton->mBones.size() || bones == nullptr ||
      previousBones == nullptr
    ) {
      return false;
    }

#if SCFA_ARCH_64BIT
    NoteEdited(); // Added in our engine implementation (sim_PoseSteadySkip)
#endif
    // What `SetWorldTransform` leaves after `OverwritePose` gave this pose the previous one's transform.
    const VTransform world =
      PoseTransformDiffers(previous.mLocalTransform, worldTransform) ? worldTransform : previous.mLocalTransform;

    if ((mKnownState & previous.mKnownState & kAllBonesVisible) == 0u) {
#if SCFA_ARCH_64BIT
      // Added in our engine implementation (sim_PoseVisibilityToken): the same token means the same flags; the
      // copy reads one line per bone of the previous pose, and the flags hardly ever change between steps.
      const bool sameFlags =
        sim_PoseVisibilityToken && mVisibilityToken != 0u && mVisibilityToken == previous.mVisibilityToken;
      if (!sameFlags) {
        for (std::size_t index = 0; index < boneCount; ++index) {
          bones[index].mVisible = previousBones[index].mVisible;
        }
        if (previous.mVisibilityToken == 0u) {
          previous.mVisibilityToken = NewVisibilityToken();
        }
        mVisibilityToken = previous.mVisibilityToken;
      }
#else
      for (std::size_t index = 0; index < boneCount; ++index) {
        bones[index].mVisible = previousBones[index].mVisible;
      }
#endif
      mKnownState =
        static_cast<std::uint8_t>((mKnownState & ~kAllBonesVisible) | (previous.mKnownState & kAllBonesVisible));
    }

    const bool sameScale = std::bit_cast<std::uint32_t>(mScale) == std::bit_cast<std::uint32_t>(previous.mScale);
    const bool atRest = (mKnownState & kBonesAtRest) != 0u && sameScale;
    const bool sameWorld = std::memcmp(&mLocalTransform, &world, sizeof(world)) == 0;
    mScale = previous.mScale;
    mMaxOffset = previous.mMaxOffset;
    mLocalTransform = world;

    if (!atRest) {
#if SCFA_ARCH_64BIT
      // Added in our engine implementation (sim_PoseDeltaRest): the bones not written since the last rest still
      // hold it at this scale.
      if (!sameScale || !sim_PoseDeltaRest || !ResetWrittenBones(sameWorld)) {
        UpdateBones();
      }
#else
      UpdateBones();
#endif
    } else if (!sameWorld) {
      for (std::size_t index = 0; index < boneCount; ++index) {
        bones[index].mCompositeDirty = kCompositeDirty;
      }
    }
    return true;
  }

#if SCFA_ARCH_64BIT // sim_PoseDeltaRest
  bool CAniPose::ResetWrittenBones(
    const bool sameWorld
  )
  {
    const CAniSkel* const skeleton = mSkeleton.get();
    const std::uint64_t written = mWrittenBones;
    const std::size_t boneCount = mBones.size();
    CAniPoseBone* const bones = mBones.begin();
    if (
      skeleton == nullptr || written == kAllBonesWritten || bones == nullptr || boneCount == 0u ||
      skeleton->mSubtreeMasks.size() != boneCount || skeleton->mBones.size() != boneCount
    ) {
      return false;
    }

    // What UpdateBones writes, for the written bones only; the others already hold it. A bone keeps a valid
    // composite only when neither it, nor a bone above it, nor the world transform changed: then the composite it
    // holds is the one a rebuild would compute.
    const SAniSkelBone* const skeletonBones = skeleton->mBones.begin();
    const std::uint64_t* const subtrees = skeleton->mSubtreeMasks.begin();
    const float scale = mScale;
    std::uint64_t dirty = 0u;
    for (std::uint64_t pending = written; pending != 0u; pending &= pending - 1u) {
      const auto index = static_cast<std::size_t>(std::countr_zero(pending));
      if (index >= boneCount) {
        break;
      }
      const VTransform& rest = skeletonBones[index].mLocalTransform;
      CAniPoseBone& bone = bones[index];
      if (scale == 1.0f) {
        bone.mLocalTransform = rest;
      } else {
        bone.mLocalTransform.pos_.x = rest.pos_.x * scale;
        bone.mLocalTransform.pos_.y = rest.pos_.y * scale;
        bone.mLocalTransform.pos_.z = rest.pos_.z * scale;
        bone.mLocalTransform.orient_ = rest.orient_;
      }
      bone.mSkipNextInterp = 0u;
      bone.mCompositeIsLocal = 0u;
      dirty |= subtrees[index];
    }

    if (!sameWorld) {
      for (std::size_t index = 0; index < boneCount; ++index) {
        bones[index].mCompositeDirty = kCompositeDirty;
      }
    } else {
      for (; dirty != 0u; dirty &= dirty - 1u) {
        bones[static_cast<std::size_t>(std::countr_zero(dirty))].mCompositeDirty = kCompositeDirty;
      }
    }

    mWrittenBones = 0u;
    mKnownState |= kBonesAtRest;
    return true;
  }
#endif

  /**
   * Copies one source pose's local transform and bone-local lanes into this
   * pose and marks copied destination lanes composite-dirty.
   */
  void CAniPose::CopyPose(
    const CAniPose* const sourcePose,
    const bool preserveSourceLane
  )
  {
    (void)preserveSourceLane;
    if (sourcePose == nullptr) {
      return;
    }

    mLocalTransform = sourcePose->mLocalTransform;
    ForgetKnownState();

    const CAniPoseBone* const sourceBegin = sourcePose->mBones.begin();
    const CAniPoseBone* const sourceEnd = sourcePose->mBones.end();
    CAniPoseBone* const destinationBegin = mBones.begin();
    CAniPoseBone* const destinationEnd = mBones.end();
    if (sourceBegin == nullptr || sourceEnd == nullptr || destinationBegin == nullptr || destinationEnd == nullptr) {
      return;
    }

    std::int32_t boneCount = static_cast<std::int32_t>(destinationEnd - destinationBegin);
    const std::int32_t sourceBoneCount = static_cast<std::int32_t>(sourceEnd - sourceBegin);
    if (sourceBoneCount < boneCount) {
      boneCount = sourceBoneCount;
    }

    const CAniSkel* const skeleton = mSkeleton.get();
    if (skeleton != nullptr) {
      const SAniSkelBone* const skeletonBegin = skeleton->mBones.begin();
      const SAniSkelBone* const skeletonEnd = skeleton->mBones.end();
      if (skeletonBegin != nullptr && skeletonEnd != nullptr && skeletonEnd >= skeletonBegin) {
        const std::int32_t skeletonBoneCount = static_cast<std::int32_t>(skeletonEnd - skeletonBegin);
        if (skeletonBoneCount < boneCount) {
          boneCount = skeletonBoneCount;
        }
      }
    }

    if (boneCount <= 0) {
      return;
    }

    for (std::int32_t index = 0; index < boneCount; ++index) {
      const CAniPoseBone& sourceBone = sourceBegin[index];
      CAniPoseBone& destinationBone = destinationBegin[index];

      destinationBone.mLocalTransform = sourceBone.mLocalTransform;
      destinationBone.mCompositeDirty = 1u;
      destinationBone.mCompositeIsLocal = sourceBone.mCompositeIsLocal;
      destinationBone.mVisible = sourceBone.mVisible;
      destinationBone.mSkipNextInterp = sourceBone.mSkipNextInterp;
    }
  }

  /**
   * Applies one new pose-world transform and invalidates composite caches for
   * non-local bones whose parent lane is root or already dirty.
   */
  void CAniPose::SetWorldTransform(
    const VTransform& transform
  )
  {
    if (!PoseTransformDiffers(mLocalTransform, transform)) {
      return;
    }

    mLocalTransform = transform;
#if SCFA_ARCH_64BIT
    NoteEdited(); // Added in our engine implementation (sim_PoseSteadySkip)
#endif

    CAniPoseBone* const bonesBegin = mBones.begin();
    CAniPoseBone* const bonesEnd = mBones.end();
    if (bonesBegin == nullptr || bonesEnd == nullptr || bonesEnd <= bonesBegin) {
      return;
    }

    for (CAniPoseBone* bone = bonesBegin; bone != bonesEnd; ++bone) {
      if (bone->mCompositeIsLocal != 0u) {
        continue;
      }

      CAniPoseBone* const parent = bone->mParent;
      if (parent == nullptr || parent->mCompositeDirty != 0u) {
        bone->mCompositeDirty = 1u;
      }
    }
  }

  /**
   * Interpolates pose transforms and bone lanes from two source poses using
   * the requested blend factor.
   */
  void CAniPose::InterpolatePose(
    const float interp,
    const CAniPose* const sourcePose,
    const CAniPose* const targetPose,
    const int bones
  )
  {
    ForgetKnownState();
    const float sourcePosX = sourcePose->mLocalTransform.pos_.x;
    const float sourcePosY = sourcePose->mLocalTransform.pos_.y;
    const float sourcePosZ = sourcePose->mLocalTransform.pos_.z;
    const float targetPosX = targetPose->mLocalTransform.pos_.x;
    const float targetPosY = targetPose->mLocalTransform.pos_.y;
    const float targetPosZ = targetPose->mLocalTransform.pos_.z;

    mLocalTransform.pos_.x = sourcePosX + ((targetPosX - sourcePosX) * interp);
    mLocalTransform.pos_.y = sourcePosY + ((targetPosY - sourcePosY) * interp);
    mLocalTransform.pos_.z = sourcePosZ + ((targetPosZ - sourcePosZ) * interp);

    moho::math::Quaternionf blendedOrientation{};
    QuatLERP(&targetPose->mLocalTransform.orient_, &sourcePose->mLocalTransform.orient_, &blendedOrientation, interp);
    mLocalTransform.orient_ = blendedOrientation;

    CAniPoseBone* const destinationBegin = mBones.begin();
    CAniPoseBone* const destinationEnd = mBones.end();
    const int destinationBoneCount = static_cast<int>(destinationEnd - destinationBegin);
    int boneCount = destinationBoneCount;
    if (boneCount >= bones) {
      boneCount = bones;
    }

    if (boneCount > 0) {
      float poseInterp = interp;
      float boneInterp = poseInterp;
      int remainingBones = boneCount;
      int index = 0;
      do {
        const CAniPoseBone* const sourceBone = &sourcePose->mBones.begin()[index];
        CAniPoseBone* const destinationBone = &destinationBegin[index];
        const CAniPoseBone* const targetBone = &targetPose->mBones.begin()[index];

        destinationBone->mCompositeDirty = 1u;
        destinationBone->mCompositeIsLocal = targetBone->mCompositeIsLocal;
        destinationBone->mVisible = targetBone->mVisible;
        destinationBone->mSkipNextInterp = targetBone->mSkipNextInterp;

        if (targetBone->mSkipNextInterp != 0u) {
          poseInterp = 1.0f;
          boneInterp = 1.0f;
        }

        if (sourceBone->mCompositeIsLocal == targetBone->mCompositeIsLocal) {
          const float sourceBonePosX = sourceBone->mLocalTransform.pos_.x;
          const float sourceBonePosY = sourceBone->mLocalTransform.pos_.y;
          const float sourceBonePosZ = sourceBone->mLocalTransform.pos_.z;
          const float targetBonePosX = targetBone->mLocalTransform.pos_.x;
          const float targetBonePosY = targetBone->mLocalTransform.pos_.y;
          const float targetBonePosZ = targetBone->mLocalTransform.pos_.z;

          destinationBone->mLocalTransform.pos_.x = sourceBonePosX + ((targetBonePosX - sourceBonePosX) * boneInterp);
          destinationBone->mLocalTransform.pos_.y = sourceBonePosY + ((targetBonePosY - sourceBonePosY) * boneInterp);
          destinationBone->mLocalTransform.pos_.z = sourceBonePosZ + ((targetBonePosZ - sourceBonePosZ) * boneInterp);

          QuatLERP(
            &targetBone->mLocalTransform.orient_,
            &sourceBone->mLocalTransform.orient_,
            &destinationBone->mLocalTransform.orient_,
            boneInterp
          );
        } else {
          destinationBone->mLocalTransform.orient_ = targetBone->mLocalTransform.orient_;
          destinationBone->mLocalTransform.pos_ = targetBone->mLocalTransform.pos_;
        }

        boneInterp = poseInterp;
        ++index;
        --remainingBones;
      } while (remainingBones != 0);
    }

    const float sourceMaxOffset = sourcePose->mMaxOffset;
    const float targetMaxOffset = targetPose->mMaxOffset;
    if (targetMaxOffset <= sourceMaxOffset) {
      mMaxOffset = sourceMaxOffset;
    } else {
      mMaxOffset = targetMaxOffset;
    }
  }

  std::shared_ptr<const CAniSkel> CAniPose::GetSkeleton() const
  {
    return mSkeleton;
  }

  void CAniPose::MarkBoneDirty(
    const int idx
  )
  {
    NoteBoneWrittenAt(
      idx
    ); // Added in our engine implementation (sim_PoseRestStart, sim_PoseDeltaRest): every bone write comes here

    CAniPoseBone* const bonesBegin = mBones.begin();
    CAniPoseBone* const bonesEnd = mBones.end();
    if (bonesBegin == nullptr || bonesEnd == nullptr || bonesEnd < bonesBegin || idx < 0) {
      return;
    }

    const int boneCount = static_cast<int>(bonesEnd - bonesBegin);
    if (idx >= boneCount) {
      return;
    }

    CAniPoseBone& baseBone = bonesBegin[idx];
    if (baseBone.mCompositeDirty != 0u) {
      return;
    }

#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseDeltaRest): the bones the walk below marks are the ones under
    // `idx`, since a bone with a dirty parent is dirty itself; their mask spares reading every later bone.
    if (sim_PoseDeltaRest) {
      const CAniSkel* const skeleton = mSkeleton.get();
      if (
        skeleton != nullptr && skeleton->mSubtreeMasks.size() == static_cast<std::size_t>(boneCount) &&
        skeleton->mBones.size() == static_cast<std::size_t>(boneCount)
      ) {
        for (std::uint64_t below = skeleton->mSubtreeMasks.begin()[idx]; below != 0u; below &= below - 1u) {
          bonesBegin[std::countr_zero(below)].mCompositeDirty = 1u;
        }
        return;
      }
    }
#endif

    baseBone.mCompositeDirty = 1u;
    for (int boneIndex = idx + 1; boneIndex < boneCount; ++boneIndex) {
      CAniPoseBone& candidate = bonesBegin[boneIndex];
      if (candidate.mParent != nullptr && candidate.mParent->mCompositeDirty != 0u) {
        candidate.mCompositeDirty = 1u;
      }
    }
  }

  /**
   * Loads skeleton/shared-pointer state, scalar/local transform lanes, and the
   * pose-bone array, then rebuilds each bone's owning-pose/index/parent links.
   */
  void CAniPose::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};
    archive->ReadPointerShared(&mSkeleton, &nullOwner);
    archive->ReadFloat(&mScale);
    archive->Read(scfa::RTypeOf<moho::VTransform>(), &mLocalTransform, nullOwner);
    archive->Read(scfa::RTypeOf<scfa::fastvector<moho::CAniPoseBone>>(), &mBones, nullOwner);

    CAniPoseBone* const bonesBegin = mBones.begin();
    CAniPoseBone* const bonesEnd = mBones.end();
    const std::uint32_t boneCount = (bonesBegin && bonesEnd) ? static_cast<std::uint32_t>(bonesEnd - bonesBegin) : 0u;

    for (std::uint32_t boneIndex = 0; boneIndex < boneCount; ++boneIndex) {
      CAniPoseBone& bone = bonesBegin[boneIndex];
      bone.mPose = this;
      bone.mIdx = static_cast<std::int32_t>(boneIndex);

      std::int32_t parentIndex = -1;
      if (mSkeleton) {
        if (const SAniSkelBone* const skeletonBone = mSkeleton->GetBone(boneIndex); skeletonBone != nullptr) {
          parentIndex = skeletonBone->mParentBoneIndex;
        }
      }

      if (parentIndex >= 0 && static_cast<std::uint32_t>(parentIndex) < boneCount) {
        bone.mParent = &bonesBegin[parentIndex];
      } else {
        bone.mParent = nullptr;
      }
    }

    archive->ReadFloat(&mMaxOffset);
#if SCFA_ARCH_64BIT
    mEditWatch = nullptr; // no actor watches a pose being loaded (sim_PoseEditWatch); the raw storage held anything
#endif
    ForgetKnownState();

    // Added in our engine implementation (replay keyframes): see
    // SIM_NoteKeyframeBlock.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      std::uint64_t saved = 0;
      archive->ReadUInt64(&saved);
#if !SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      SIM_NoteKeyframeBlock(saved, bonesBegin);
#endif
    }
  }

  void CAniPose::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef nullOwner{};
    const scfa::RRef skeletonRef =
      scfa::MakeDerivedRef(const_cast<CAniSkel*>(mSkeleton.get()), scfa::RTypeOf<moho::CAniSkel>());
    scfa::WriteRawPointer(archive, skeletonRef, scfa::TrackedPointerState::Shared, nullOwner);

    archive->WriteFloat(mScale);
    archive->Write(scfa::RTypeOf<moho::VTransform>(), &mLocalTransform, nullOwner);
    archive->Write(scfa::RTypeOf<scfa::fastvector<moho::CAniPoseBone>>(), &mBones, nullOwner);
    archive->WriteFloat(mMaxOffset);

    // Added in our engine implementation (replay keyframes): see
    // SIM_NoteKeyframeBlock.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
#if SCFA_ARCH_64BIT             // order/threads-and-memory#memory-that-comes-back
      archive->WriteUInt64(0u); // it returns no number to the list (SimBlockLane)
#else
      archive->WriteUInt64(reinterpret_cast<std::uintptr_t>(mBones.begin()));
#endif
    }
  }
} // namespace moho
