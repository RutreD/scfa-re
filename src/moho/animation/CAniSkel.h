// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "legacy/containers/Vector.h"
#include "moho/render/camera/VTransform.h"

namespace scfa
{
  class RType;
}

namespace moho
{
  class CAniDefaultSkel;
  struct SScmFile;

  struct SAniSkelBoneNameIndex
  {
    const char* mBoneName;
    std::int32_t mBoneIndex;
  };

  struct SAniSkelBone
  {
    const char* mBoneName;
    std::int32_t mParentBoneIndex;
    /**
     * The bone's rest transform in parent space. CAnimationManipulator::
     * MoveManipulator inverts it, and CAniDefaultSkel seeds the orientation's
     * scalar lane with 1.0f, the identity quaternion. Layout is orient_
     * (w,x,y,z) then pos_, exactly the SCM bone record's rotation lanes followed
     * by its position lanes, which CAniSkel's loader copies verbatim.
     */
    VTransform mLocalTransform;
    VTransform mBoneTransform;
    float mBoundsMinX;
    float mBoundsMinY;
    float mBoundsMinZ;
    float mBoundsMaxX;
    float mBoundsMaxY;
    float mBoundsMaxZ;
  };

  class CAniSkel
  {
  public:
    static scfa::RType* sType;

    /**
     * Parses the SScmFile skeleton chunk: fills the bone vector and the bone-name to index table, converts each on-disk
     * 3x4 bone matrix to a quaternion transform, sorts the name table (strcmp, index tie-break).
     */
    explicit CAniSkel(const std::shared_ptr<const SScmFile>& file);

    /**
     * Added in our engine implementation (`RScmResource::DropGeometry`): the same file's start in
     * another buffer. The bone names point into it. Nothing recomputes the bone bounds afterwards.
     */
    void RebindFile(const std::shared_ptr<const SScmFile>& file);

    /**
     * Tears down bone containers/shared state and optionally deletes `this`.
     */
    virtual ~CAniSkel();

    /**
     * unsigned int
     *
     * Returns a bone pointer for a valid index, otherwise null.
     */
    [[nodiscard]] const SAniSkelBone* GetBone(std::uint32_t boneIndex) const;

    /**
     * Binary-searches the sorted bone-name table and returns index or `-1`.
     */
    [[nodiscard]] std::int32_t FindBoneIndex(const char* boneName) const;

    /**
     * Returns a shared pointer to process-global default skeleton storage.
     */
    [[nodiscard]] static std::shared_ptr<const CAniSkel> GetDefaultSkeleton();

    /**
     * Rebuilds per-bone min/max bounds from SCM sample mapping data.
     */
    void UpdateBoneBounds();

    /**
     * Collects the indices of every bone whose parent is `parentBoneIndex`. The
     * skeleton stores only the upward link (`SAniSkelBone::mParentBoneIndex`).
     */
    void CollectChildBoneIndices(std::int32_t parentBoneIndex, fa::vector<std::int32_t>& outIndices) const;

#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseDeltaRest): fills `mSubtreeMasks` from the bones' parent
     * indices. Both constructors call it after the bones are set.
     */
    void BuildSubtreeMasks();

    /**
     * Added in our engine implementation (sim_PoseDeltaRest): per bone, the bits of the bone itself and of every
     * bone below it. Empty when the skeleton has more than 64 bones or a bone whose parent does not come before
     * it.
     */
    fa::vector<std::uint64_t> mSubtreeMasks;

    /**
     * Added in our engine implementation (sim_AnimRestCache): per bone, `mLocalTransform.Inverse()`, made with
     * the subtree masks. The rest transforms never change after the bones are set, so each entry is the value the
     * update would compute.
     */
    fa::vector<VTransform> mRestInverses;

    /**
     * Added in our engine implementation (sim_AnimRestCache): bone `boneIndex`'s rest inverse, or
     * null when out of range.
     */
    [[nodiscard]] const VTransform* RestInverse(
      const std::uint32_t boneIndex
    ) const noexcept
    {
      return boneIndex < mRestInverses.size() ? &mRestInverses[boneIndex] : nullptr;
    }
#endif

  public:
    fa::vector<SAniSkelBone> mBones;
    fa::vector<SAniSkelBoneNameIndex> mBoneNameToIndex;
    std::shared_ptr<const SScmFile> mFile;

  protected:
    CAniSkel() = default;
  };
} // namespace moho
