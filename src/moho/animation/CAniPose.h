// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <new>
#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/core/reflection/Reflection.h"
#include "moho/render/camera/VTransform.h"
#include "moho/sim/SimBlockLane.h"
#include "moho/unit/UnitTickStamps.h"

namespace scfa
{
  class ReadArchive;
  class RType;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CAniSkel;
  class CAniPose;
  struct SAniSkelBone;

  class CAniPoseBone
  {
  public:
    static scfa::RType* sType;

    CAniPoseBone() = default;

    /**
     * Copy-constructs one pose-bone lane including transform, parent/pose links,
     * and visibility/interpolation flags.
     */
    CAniPoseBone(const CAniPoseBone& copy);

    /**
     * Copy-assigns one pose-bone lane field-by-field (composite/local transforms, parent/pose links, index, and
     * visibility/interpolation flags), emitting the FST/FLD per-field copy the release binary uses.
     */
    CAniPoseBone& operator=(const CAniPoseBone& copy) noexcept;

    /**
     * Recursively applies one visibility state to this bone and all direct/indirect
     * children in the owning pose's packed bone array.
     */
    [[nodiscard]] std::uint32_t SetVisibleRecur(bool visible);

    /**
     * Applies one local quaternion delta to this bone and invalidates cached
     * composite transform lanes for recomputation.
     */
    void Rotate(const moho::math::Quaternionf& rotation);

    /**
     * Replaces this bone's local transform with `transform` and marks the
     * owning pose bone lane dirty for composite rebuild.
     */
    void SetLocalTransform(const VTransform& transform);

    /**
     * Returns this bone composite transform, recomputing it from parent/local
     * lanes when dirty.
     */
    [[nodiscard]] const VTransform& GetCompositeTransform() const;

    /**
     * Resolves this pose bone's corresponding skeleton-bone lane from the
     * owning pose skeleton and returns null when the index is out of range.
     */
    [[nodiscard]] const SAniSkelBone* ResolveSkeletonBone() const;

    /**
     * Returns the skeleton-bone name string for this pose bone. Reads the owning `mPose`, fetches the skeleton via
     * `CAniPose::GetSkeleton` (which yields a ref-counted `shared_ptr<const CAniSkel>`).
     */
    [[nodiscard]] const char* GetBoneName() const;

    /**
     * Stores per-bone pose serialization lanes (local-space flag, local
     * transform, visibility, interpolation-skip flag).
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads per-bone pose serialization lanes (local-transform + visibility
     * flags) and marks composite transform dirty for lazy recompute.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

  public:
    VTransform mCompositeTransform;
    std::uint8_t mCompositeDirty;
    std::uint8_t mCompositeIsLocal;
    /**
     * Changed in our engine implementation: the two flags the per-step reset and visibility copies write sit next
     * to the two above, in the padding, so those writes stay in the bone's first 64 bytes.
     */
    std::uint8_t mVisible;
    std::uint8_t mSkipNextInterp;
    VTransform mLocalTransform;
    std::int32_t mIdx;
    CAniPose* mPose;
    CAniPoseBone* mParent;
  };

  struct CAniPoseBoneArray
  {
  public:
    [[nodiscard]] CAniPoseBone* begin() noexcept
    {
      return mBegin;
    }

    [[nodiscard]] const CAniPoseBone* begin() const noexcept
    {
      return mBegin;
    }

    [[nodiscard]] CAniPoseBone* end() noexcept
    {
      return mEnd;
    }

    [[nodiscard]] const CAniPoseBone* end() const noexcept
    {
      return mEnd;
    }

    /**
     * Live element count, `(mEnd - mBegin) / sizeof(CAniPoseBone)`.
     */
    [[nodiscard]] std::size_t size() const noexcept
    {
      return static_cast<std::size_t>(mEnd - mBegin);
    }

    /**
     * Slots the current storage can hold, `(mCapacity - mBegin) / stride`.
     */
    [[nodiscard]] std::size_t capacity() const noexcept
    {
      return static_cast<std::size_t>(mCapacity - mBegin);
    }

    [[nodiscard]] bool empty() const noexcept
    {
      return mBegin == mEnd;
    }

    /**
     * Unchecked indexed access, `mBegin + index`.
     */
    [[nodiscard]] CAniPoseBone& operator[](
      const std::size_t index
    ) noexcept
    {
      return mBegin[index];
    }

    [[nodiscard]] const CAniPoseBone& operator[](
      const std::size_t index
    ) const noexcept
    {
      return mBegin[index];
    }

    /**
     * The raw lane stores MSVC emitted for this array's
     * `{mBegin, mEnd, mCapacity, mOriginal}` header, as free functions until
     * they were collapsed here. None of them is a source-level operation: they
     * are the pointer writes inside `resize` / `reserve` / the inline-storage
     * rebind.
     *
     *   `[first, last)` bone range into fresh storage
     */

  public:
    /**
     * 11 bones of 0x4C bytes are 0x344.
     */
    static constexpr std::size_t kBinaryLaneBones = 11u;

    [[nodiscard]] static CAniPoseBone* AllocateBones(
      const std::size_t count
    )
    {
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      if (count == kBinaryLaneBones) {
        SimBlockLane::SkipForPoseArray(); // it takes the number the next formation would get
      }
#endif
      return new CAniPoseBone[count];
    }

    /**
     * Grows or shrinks the live range to `count` bones, filling new slots with `fillValue`. While `mBegin == mOriginal`
     * the storage is the object's own inline slot, which must never be freed.
     */
    void resize(
      const std::size_t count,
      const CAniPoseBone& fillValue
    )
    {
      const std::size_t currentSize = size();
      if (count == currentSize) {
        return;
      }

      if (count < currentSize) {
        mEnd = mBegin + count;
        return;
      }

      if (count > capacity()) {
        CAniPoseBone* const grown = AllocateBones(count);
        for (std::size_t i = 0; i < currentSize; ++i) {
          grown[i] = mBegin[i];
        }

        if (mBegin != mOriginal) {
          FreeHeapBones(); // the inline window is never freed
        }

        mBegin = grown;
        mCapacity = grown + count;
      }

      mEnd = mBegin + currentSize;
      for (std::size_t i = currentSize; i < count; ++i) {
        *mEnd = fillValue;
        ++mEnd;
      }
    }

    /**
     * Frees the heap buffer `mBegin` points at, by way of the capacity it was allocated with.
     */
    void FreeHeapBones() noexcept
    {
      delete[] mBegin;
    }

    CAniPoseBone* mBegin;
    CAniPoseBone* mEnd;
    CAniPoseBone* mCapacity;
    CAniPoseBone* mOriginal;
    CAniPoseBone mInlineStorage;
  };

#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (64-bit): see `sim_PoseDeltaRest` in
   * docs/reference/SWITCHES.md.
   */
  extern bool sim_PoseDeltaRest;
#endif

  class CAniPose
  {
  public:
    static scfa::RType* sType;

    /**
     * Initializes animation-pose state from skeleton + scalar pose factor.
     */
    CAniPose(std::shared_ptr<const CAniSkel> skeleton, float scale);

    /**
     * Initializes one pose with default storage lanes, then overwrites it from
     * another pose.
     */
    CAniPose(const CAniPose& copy);

    /**
     * Releases `mBones`' heap storage when the pose has grown past its single inline bone slot, rebinding
     * begin/end/capacity back to inline storage.
     */
    ~CAniPose();

    /**
     * Copies skeleton/transform/max-offset state and rebuilds per-bone parent
     * links from this pose's skeleton hierarchy.
     */
    void OverwritePose(const CAniPose& copy);

    /**
     * Seeds per-bone local transforms from the skeleton bind lanes, applying
     * pose scale to local position and resetting composite dirty flags.
     */
    void UpdateBones();

    /**
     * Added in our engine implementation (sim_PoseRestStart): `OverwritePose(previous)`, `UpdateBones()` and
     * `SetWorldTransform(worldTransform)` in one step.
     */
    [[nodiscard]] bool StartFromRest(const CAniPose& previous, const VTransform& worldTransform);

    /**
     * Added in our engine implementation (sim_PoseRestStart): a bone's state was written
     * past `MarkBoneDirty`.
     */
    void NoteBoneWritten() noexcept
    {
      mKnownState &= static_cast<std::uint8_t>(~kBonesAtRest);
#if SCFA_ARCH_64BIT // sim_PoseDeltaRest
      mWrittenBones = kAllBonesWritten;
      NoteEdited();
#endif
    }

    /**
     * Added in our engine implementation (sim_PoseDeltaRest): bone `index`'s state was written
     * past `MarkBoneDirty`.
     */
    void NoteBoneWrittenAt(
      const int index
    ) noexcept
    {
      mKnownState &= static_cast<std::uint8_t>(~kBonesAtRest);
#if SCFA_ARCH_64BIT // sim_PoseDeltaRest
      mWrittenBones |= (index >= 0 && index < 64) ? (std::uint64_t{1} << index) : kAllBonesWritten;
      NoteEdited();
#else
      (void)index;
#endif
    }

    /**
     * Added in our engine implementation (sim_PoseRestStart): a bone's visible flag was
     * written from outside.
     */
    void NoteBoneHidden() noexcept
    {
      mKnownState &= static_cast<std::uint8_t>(~kAllBonesVisible);
      NoteVisibilityWritten();
    }

    /**
     * Added in our engine implementation (sim_PoseVisibilityToken): a bone was made
     * visible from outside.
     */
    void NoteBoneShown() noexcept
    {
      NoteVisibilityWritten();
    }

    /**
     * Added in our engine implementation (sim_PoseRestStart): nothing is known about
     * the bones any more.
     */
    void ForgetKnownState() noexcept
    {
      mKnownState = 0u;
#if SCFA_ARCH_64BIT // sim_PoseDeltaRest
      mWrittenBones = kAllBonesWritten;
#endif
      NoteVisibilityWritten();
    }

    /**
     * Added in our engine implementation (sim_PoseVisibilityToken): a bone's visible flag changed, so this pose
     * no longer shares the flags of the poses holding its token.
     */
    void NoteVisibilityWritten() noexcept
    {
#if SCFA_ARCH_64BIT // sim_PoseVisibilityToken
      mVisibilityToken = 0u;
      NoteEdited();
#endif
    }

#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseSteadySkip): counts the writes of anything of this pose (a bone's
     * state, the world transform): every write path above, `SetWorldTransform`, `UpdateBones` and `StartFromRest`.
     */
    [[nodiscard]] std::uint32_t EditCount() const noexcept
    {
      return mEditCount;
    }

    /**
     * Added in our engine implementation (sim_PoseSteadySkip, sim_PoseEditWatch): one more write of this pose,
     * told to the watching actor.
     */
    void NoteEdited() noexcept
    {
      ++mEditCount;
      if (mEditWatch != nullptr && *mEditWatch == 0u) {
        *mEditWatch = 1u;
        UNIT_NoteInputObject(mEditWatch);
      }
    }
#endif

    /**
     * Copies local pose transform and per-bone local lanes from one source
     * pose into this pose while marking destination composite lanes dirty.
     */
    void CopyPose(const CAniPose* sourcePose, bool preserveSourceLane);

    /**
     * Updates pose world transform when orientation/position lanes differ and
     * marks affected non-local bone composite lanes dirty.
     */
    void SetWorldTransform(const VTransform& transform);

    /**
     * Interpolates pose transforms and bone lanes from two source poses using
     * the requested blend factor.
     */
    void InterpolatePose(float interp, const CAniPose* sourcePose, const CAniPose* targetPose, int bones);

    /**
     * Returns a retained copy of this pose's skeleton shared handle.
     */
    [[nodiscard]]
    std::shared_ptr<const CAniSkel> GetSkeleton() const;

    /**
     * Deserializes skeleton/shared lanes, local transform, and pose-bone
     * payload, then rebuilds per-bone pose/parent links from skeleton data.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes skeleton pointer, scalar/local transform lanes, bone array
     * payload, and max-offset cache value.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    friend class CAniPoseBone;
    friend class CBoneEntityManipulator;
    friend class CSlideManipulator;

  private:
    /**
     * Marks one bone as composite-dirty, then propagates that dirty state to
     * downstream bones whose parent is already dirty.
     */
    void MarkBoneDirty(int idx);

#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseDeltaRest): `UpdateBones` for a pose whose written bones are known:
     * only those go back to rest.
     */
    [[nodiscard]] bool ResetWrittenBones(bool sameWorld);
#endif

  public:
    std::shared_ptr<const CAniSkel> mSkeleton;
    float mScale;
    VTransform mLocalTransform;
    /**
     * Changed in our engine implementation: these ahead of the bone array, whose inline bone slot pushed them two
     * cache lines further; every pose step reads or writes them.
     */
    float mMaxOffset;
    /**
     * Added in our engine implementation (sim_PoseRestStart): what is known about the
     * bones. Never saved.
     */
    std::uint8_t mKnownState = 0u;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseVisibilityToken): poses with the same nonzero token hold the same
     * bone visible flags. Any write of a visible flag clears it; StartFromRest copies the previous pose's flags
     * only when the tokens differ, then takes the previous pose's token (giving it one first).
     */
    mutable std::uint32_t mVisibilityToken = 0u;
    /**
     * Added in our engine implementation (sim_PoseSteadySkip): see
     * `EditCount`. Never saved.
     */
    std::uint32_t mEditCount = 0u;
    /**
     * Added in our engine implementation (sim_PoseEditWatch): the byte of the one actor watching this pose
     * (CAniActor::WatchPoses), set to 1 by every write `mEditCount` counts; null when no actor watches. Never
     * copied, never saved.
     */
    std::uint8_t* mEditWatch = nullptr;
    /**
     * Added in our engine implementation (sim_PoseDeltaRest): bit i set when bone i's local transform,
     * local-space flag or interpolation-skip flag may differ from the rest pose (every such write goes
     * through `MarkBoneDirty` or `NoteBoneWritten`); all bits when unknown. Zero whenever `kBonesAtRest` is
     * set. Never saved.
     */
    std::uint64_t mWrittenBones = kAllBonesWritten;
#endif
    CAniPoseBoneArray mBones;

#if SCFA_ARCH_64BIT // sim_PoseDeltaRest
    static constexpr std::uint64_t kAllBonesWritten = ~std::uint64_t{0};
#endif

    /**
     * Every bone holds the skeleton's rest transform at `mScale`, no interpolation skip and no local space.
     */
    static constexpr std::uint8_t kBonesAtRest = 1u;
    /**
     * Every bone's visible flag is set.
     */
    static constexpr std::uint8_t kAllBonesVisible = 2u;
  };

  struct CAniPoseSerializer : scfa::SerSaveLoadHelper<CAniPose>
  {};

  struct CAniPoseBoneSerializer : scfa::SerSaveLoadHelper<CAniPoseBone>
  {};
} // namespace moho
