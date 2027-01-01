// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CAniSkel.h"

#include <cstring>
#include <new>

#include "CAniDefaultSkel.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/Set.h"
#include "moho/animation/CAniPose.h"
#include "moho/math/QuaternionMath.h"
#include "moho/resource/SScmFile.h"
#include "moho/math/Vector3.h"
#include "legacy/algorithms/Sort.h"
#include "platform/NanSign.h"

namespace
{
  /**
   * Ordering of `CAniSkel::mBoneNameToIndex`: by bone name (`strcmp`), then by
   * bone index.
   */
  [[nodiscard]] bool BoneNameIndexLess(
    const moho::SAniSkelBoneNameIndex& lhs,
    const moho::SAniSkelBoneNameIndex& rhs
  ) noexcept
  {
    const int order = std::strcmp(lhs.mBoneName, rhs.mBoneName);
    if (order != 0) {
      return order < 0;
    }
    return lhs.mBoneIndex < rhs.mBoneIndex;
  }

  /**
   * The floats of a bone's record: its rest transform, and its place and rotation in the parent.
   */
  struct SScmBoneFloats
  {
    float mBasisRow0[4]; // row 0: x,y,z used, w padding
    float mBasisRow1[4]; // row 1
    float mBasisRow2[4]; // row 2
    float mRestPositionX;
    float mRestPositionY;
    float mRestPositionZ;
    float mRestPositionW;
    float mLocalPositionX; // bone position in parent space
    float mLocalPositionY;
    float mLocalPositionZ;
    float mLocalRotationW; // bone rotation in parent space, w,x,y,z
    float mLocalRotationX;
    float mLocalRotationY;
    float mLocalRotationZ;
  };

  /**
   * On-disk skeleton-bone record inside the SScmFile bone chunk.
   *
   * The chunk begins at `SScmFile::mBoneTableOffset`; the SCM bone-name string
   * block that precedes each record's names starts at file offset 0x40 (see
   * `FillSScmBoneNamePointers`). Each record is 0x6C bytes and stores the local
   * rest transform as a row-major 3x4 basis (the 4th column of each of the
   * three rows is unused padding), followed by rest-position, hierarchy links,
   * and local offset/scale lanes.
   */
  struct SScmBoneRecord
  {
    SScmBoneFloats mFloats;
    std::uint32_t mNameOffset;
    std::int32_t mParentBoneIndex;
    std::uint32_t mReserved0;
    std::uint32_t mReserved1;
  };
  static_assert(
    sizeof(SScmBoneRecord) == moho::scm_file::kBoneRecordBytes,
    "SCM bone record is read in place from the file"
  );

  void DefaultAniSkelNoDelete(
    void*
  ) noexcept
  {}

  struct NoDeleteAniSkel
  {
    static void operator()(
      const moho::CAniSkel* const skeleton
    ) noexcept
    {
      DefaultAniSkelNoDelete(const_cast<moho::CAniSkel*>(skeleton));
    }
  };

  [[nodiscard]] moho::CAniDefaultSkel& DefaultAniSkelSingleton() noexcept
  {
    static moho::CAniDefaultSkel defaultSkeleton{};
    return defaultSkeleton;
  }

  /**
   * Builds the shared-pointer control lane for the process-global default
   * animation skeleton and binds the no-delete deleter.
   */
  std::shared_ptr<const moho::CAniSkel>* BuildDefaultAniSkelSharedPtr(
    std::shared_ptr<const moho::CAniSkel>* const outShared
  )
  {
    if (outShared != nullptr) {
      *outShared = std::shared_ptr<const moho::CAniSkel>(
        static_cast<const moho::CAniSkel*>(&DefaultAniSkelSingleton()), NoDeleteAniSkel{}
      );
    }

    return outShared;
  }

} // namespace

template <>
inline constexpr bool platform::kFloatsAlone<SScmBoneFloats> = true;

namespace moho
{
  scfa::RType* CAniSkel::sType = nullptr;

  /**
   * Retains the shared SScmFile, gathers the bone-name pointer table from the file's name string block, sizes the bone
   * + name->index vectors to the file's bone count, then populates each bone: name pointer, parent index.
   */
  CAniSkel::CAniSkel(
    const std::shared_ptr<const SScmFile>& file
  )
    : mFile(file)
  {
    const SScmFile& scmFile = *file;
    const std::uint32_t boneCount = scmFile.mBoneTotalCount;

    // Gather one name pointer per bone from the file's name string block.
    fa::vector<const char*> boneNamePointers{};
    moho::scm_file::FillBoneNamePointers(scmFile, boneNamePointers);

    mBones.resize(boneCount);
    mBoneNameToIndex.resize(boneCount, SAniSkelBoneNameIndex{nullptr, 0});

    const auto* const boneRecords = reinterpret_cast<const SScmBoneRecord*>(
      reinterpret_cast<const std::uint8_t*>(&scmFile) + scmFile.mBoneTableOffset
    );
    SAniSkelBone* const bones = mBones.begin();
    SAniSkelBoneNameIndex* const nameToIndex = mBoneNameToIndex.begin();
    const char* const* const namePointers = boneNamePointers.begin();

    for (std::uint32_t boneIndex = 0; boneIndex < boneCount; ++boneIndex) {
      const SScmBoneRecord& record = boneRecords[boneIndex];
      const SScmBoneFloats floats = platform::NansFromPc(record.mFloats);
      const char* const boneName = namePointers[boneIndex];

      nameToIndex[boneIndex].mBoneName = boneName;
      nameToIndex[boneIndex].mBoneIndex = static_cast<std::int32_t>(boneIndex);

      SAniSkelBone& bone = bones[boneIndex];
      bone.mBoneName = boneName;
      bone.mParentBoneIndex = record.mParentBoneIndex;

      bone.mLocalTransform.pos_.x = floats.mLocalPositionX;
      bone.mLocalTransform.pos_.y = floats.mLocalPositionY;
      bone.mLocalTransform.pos_.z = floats.mLocalPositionZ;
      bone.mLocalTransform.orient_.w = floats.mLocalRotationW;
      bone.mLocalTransform.orient_.x = floats.mLocalRotationX;
      bone.mLocalTransform.orient_.y = floats.mLocalRotationY;
      bone.mLocalTransform.orient_.z = floats.mLocalRotationZ;

      // Convert the on-disk 3x4 basis to a quaternion.
      const moho::math::Vector3f basisColumns[3] = {
        moho::math::Vector3f{floats.mBasisRow0[0], floats.mBasisRow0[1], floats.mBasisRow0[2]},
        moho::math::Vector3f{floats.mBasisRow1[0], floats.mBasisRow1[1], floats.mBasisRow1[2]},
        moho::math::Vector3f{floats.mBasisRow2[0], floats.mBasisRow2[1], floats.mBasisRow2[2]},
      };
      (void)MatrixColumnsToQuatCanonical(basisColumns, &bone.mBoneTransform.orient_);

      bone.mBoneTransform.pos_.x = floats.mRestPositionX;
      bone.mBoneTransform.pos_.y = floats.mRestPositionY;
      bone.mBoneTransform.pos_.z = floats.mRestPositionZ;
    }

    // The call seeds the recursion budget with the element count, which is
    // `fa::sort`'s own `sort_impl(first, last, last - first, comp)` entry.
    fa::sort(mBoneNameToIndex.begin(), mBoneNameToIndex.end(), BoneNameIndexLess);

    UpdateBoneBounds();
#if SCFA_ARCH_64BIT // sim_PoseDeltaRest
    BuildSubtreeMasks();
#endif
  }

#if SCFA_ARCH_64BIT
  void CAniSkel::BuildSubtreeMasks()
  {
    // sim_AnimRestCache: the rest inverses first (every skeleton gets them, whatever its bone count).
    mRestInverses = fa::vector<VTransform>{};
    mRestInverses.reserve(mBones.size());
    for (const SAniSkelBone& bone : mBones) {
      mRestInverses.push_back(bone.mLocalTransform.Inverse());
    }

    mSubtreeMasks = fa::vector<std::uint64_t>{};
    const std::size_t boneCount = mBones.size();
    if (boneCount == 0u || boneCount > 64u) {
      return;
    }

    fa::vector<std::uint64_t> masks{};
    masks.resize(boneCount, 0u);
    const SAniSkelBone* const bones = mBones.begin();
    for (std::size_t index = 0; index < boneCount; ++index) {
      const std::int32_t parent = bones[index].mParentBoneIndex;
      // A pose links a bone to its parent only when the index is in range (CAniPose's constructor and
      // OverwritePose); the parent must also come first, as MarkBoneDirty's forward walk needs.
      if (parent >= 0 && static_cast<std::size_t>(parent) < boneCount && static_cast<std::size_t>(parent) >= index) {
        return;
      }
      masks[index] = std::uint64_t{1} << index;
    }
    for (std::size_t index = boneCount; index-- > 0u;) {
      const std::int32_t parent = bones[index].mParentBoneIndex;
      if (parent >= 0 && static_cast<std::size_t>(parent) < boneCount) {
        masks[static_cast<std::size_t>(parent)] |= masks[index];
      }
    }
    mSubtreeMasks = masks;
  }
#endif

  /**
   * Tears down bone containers/shared state and optionally deletes `this`.
   */
  CAniSkel::~CAniSkel() = default;

  /**
   * unsigned int
   *
   * Returns a bone pointer for a valid index, otherwise null.
   */
  const SAniSkelBone* CAniSkel::GetBone(
    const std::uint32_t boneIndex
  ) const
  {
    const SAniSkelBone* const begin = mBones.begin();
    if (!begin) {
      return nullptr;
    }

    if (boneIndex >= static_cast<std::uint32_t>(mBones.size())) {
      return nullptr;
    }

    return begin + boneIndex;
  }

  /**
   * Collects the indices of every bone parented to `parentBoneIndex`. Bones only carry the upward link, so this is a
   * full scan of the bone array, comparing each bone's parent index.
   */
  void CAniSkel::CollectChildBoneIndices(
    const std::int32_t parentBoneIndex,
    fa::vector<std::int32_t>& outIndices
  ) const
  {
    outIndices.clear();

    const SAniSkelBone* const begin = mBones.begin();
    if (begin == nullptr) {
      return;
    }

    const std::size_t boneCount = mBones.size();
    for (std::size_t boneIndex = 0; boneIndex < boneCount; ++boneIndex) {
      if (begin[boneIndex].mParentBoneIndex == parentBoneIndex) {
        outIndices.push_back(static_cast<std::int32_t>(boneIndex));
      }
    }
  }

  /**
   * Binary-searches the sorted bone-name table and returns index or `-1`.
   */
  std::int32_t CAniSkel::FindBoneIndex(
    const char* const boneName
  ) const
  {
    if (!boneName) {
      return -1;
    }

    const SAniSkelBoneNameIndex* const begin = mBoneNameToIndex.begin();
    if (!begin) {
      return -1;
    }

    std::int32_t low = 0;
    std::int32_t high = static_cast<std::int32_t>(mBoneNameToIndex.size());
    while (low < high) {
      const std::int32_t middle = (low + high) >> 1;
      const char* const middleName = begin[middle].mBoneName ? begin[middle].mBoneName : "";
      const std::int32_t compareResult = std::strcmp(boneName, middleName);
      if (compareResult < 0) {
        high = middle;
        continue;
      }

      if (compareResult > 0) {
        low = middle + 1;
        continue;
      }

      return begin[middle].mBoneIndex;
    }

    return -1;
  }

  /**
   * Returns a shared pointer to process-global default skeleton storage.
   */
  std::shared_ptr<const CAniSkel> CAniSkel::GetDefaultSkeleton()
  {
    std::shared_ptr<const CAniSkel> result{};
    (void)BuildDefaultAniSkelSharedPtr(&result);
    return result;
  }

  /**
   * Rebuilds per-bone min/max bounds: every SCM vertex is rotated into its
   * bone's frame and grows that bone's box.
   */
  void CAniSkel::RebindFile(
    const std::shared_ptr<const SScmFile>& file
  )
  {
    const char* const oldBase = reinterpret_cast<const char*>(mFile.get());
    const char* const newBase = reinterpret_cast<const char*>(file.get());
    for (SAniSkelBone& bone : mBones) {
      if (bone.mBoneName != nullptr) {
        bone.mBoneName = newBase + (bone.mBoneName - oldBase);
      }
    }
    for (SAniSkelBoneNameIndex& entry : mBoneNameToIndex) {
      if (entry.mBoneName != nullptr) {
        entry.mBoneName = newBase + (entry.mBoneName - oldBase);
      }
    }
    mFile = file;
  }

  void CAniSkel::UpdateBoneBounds()
  {
    SAniSkelBone* const boneStart = mBones.begin();
    SAniSkelBone* const boneFinish = mBones.end();
    for (SAniSkelBone* bone = boneStart; bone && bone != boneFinish; ++bone) {
      bone->mBoundsMinX = 0.0f;
      bone->mBoundsMinY = 0.0f;
      bone->mBoundsMinZ = 0.0f;
      bone->mBoundsMaxX = 0.0f;
      bone->mBoundsMaxY = 0.0f;
      bone->mBoundsMaxZ = 0.0f;
    }

    const SScmFile* const sourceFile = mFile.get();
    if (sourceFile == nullptr || boneStart == nullptr) {
      return;
    }

    const std::uint32_t boneCount = static_cast<std::uint32_t>(mBones.size());
    const std::uint32_t vertexCount = sourceFile->mVertexCount;
    if (vertexCount == 0u) {
      return;
    }

    const SScmVertex* const vertices = scm_file::GetVertices(*sourceFile);
    if (vertices == nullptr) {
      return;
    }

    for (std::uint32_t vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex) {
      const SScmVertex& vertex = vertices[vertexIndex];
      const std::uint32_t boneIndex = vertex.mBoneIndex;
      if (boneIndex >= boneCount) {
        scfa::Warnf("Encountered a bad SCM file. Printing data");
        for (std::uint32_t dumpIndex = 0; dumpIndex < boneCount; ++dumpIndex) {
          const char* const boneName = boneStart[dumpIndex].mBoneName ? boneStart[dumpIndex].mBoneName : "";
          scfa::Warnf(" showing bone %d name = %s", dumpIndex, boneName);
        }

        SCFA_ASSERT(!"Invalid bone index in SCM vertex");
        return;
      }

      SAniSkelBone& bone = boneStart[boneIndex];
      const moho::math::Vector3f localPosition{vertex.mLocalPositionX, vertex.mLocalPositionY, vertex.mLocalPositionZ};
      moho::math::Vector3f rotatedPosition{};
      MultQuadVec(&rotatedPosition, &localPosition, &bone.mBoneTransform.orient_);

      const float mappedX = bone.mBoneTransform.pos_.x + rotatedPosition.x;
      const float mappedY = bone.mBoneTransform.pos_.y + rotatedPosition.y;
      const float mappedZ = bone.mBoneTransform.pos_.z + rotatedPosition.z;

      if (mappedX < bone.mBoundsMinX) {
        bone.mBoundsMinX = mappedX;
      }
      if (mappedY < bone.mBoundsMinY) {
        bone.mBoundsMinY = mappedY;
      }
      if (mappedZ < bone.mBoundsMinZ) {
        bone.mBoundsMinZ = mappedZ;
      }

      if (mappedX > bone.mBoundsMaxX) {
        bone.mBoundsMaxX = mappedX;
      }
      if (mappedY > bone.mBoundsMaxY) {
        bone.mBoundsMaxY = mappedY;
      }
      if (mappedZ > bone.mBoundsMaxZ) {
        bone.mBoundsMaxZ = mappedZ;
      }
    }
  }

} // namespace moho
