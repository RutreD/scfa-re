// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CAniDefaultSkel.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/reflection/Reflection.h"

namespace moho
{
  scfa::RType* CAniDefaultSkel::sType = nullptr;

  /**
   * Initializes the process-default skeleton with one `Root` bone and one
   * matching bone-name index entry, then rebuilds bounds.
   */
  CAniDefaultSkel::CAniDefaultSkel()
  {
    mFile.reset();
    mBones = fa::vector<SAniSkelBone>{};
    mBoneNameToIndex = fa::vector<SAniSkelBoneNameIndex>{};

    SAniSkelBone rootBone{};
    rootBone.mBoneName = "Root";
    rootBone.mParentBoneIndex = -1;
    rootBone.mLocalTransform.orient_.w = 1.0f;
    rootBone.mBoneTransform.orient_.w = 1.0f;
    mBones.push_back(rootBone);

    SAniSkelBoneNameIndex rootNameIndex{};
    rootNameIndex.mBoneName = "Root";
    rootNameIndex.mBoneIndex = 0;
    mBoneNameToIndex.push_back(rootNameIndex);

    UpdateBoneBounds();
#if SCFA_ARCH_64BIT // sim_PoseDeltaRest
    BuildSubtreeMasks();
#endif
  }

  CAniDefaultSkel::~CAniDefaultSkel() = default;
} // namespace moho

namespace moho
{
  void CAniDefaultSkel::MemberConstruct(
    scfa::ReadArchive& /*archive*/,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetShared(CAniSkel::GetDefaultSkeleton(), 1u);
  }

  void CAniDefaultSkel::MemberSaveConstructArgs(
    scfa::WriteArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerSaveConstructArgsResult& result
  )
  {
    // The ownership isn't written to the file: the bytes are the same, the writer's check now agrees with
    // how the skeleton is held.
    result.SetShared(1u);
  }

  struct CAniDefaultSkelSaveConstruct : scfa::SerSaveConstructHelper<CAniDefaultSkel>
  {};

  struct CAniDefaultSkelConstruct : scfa::SerConstructHelper<CAniDefaultSkel>
  {};
} // namespace moho

namespace
{
  moho::CAniDefaultSkelSaveConstruct gCAniDefaultSkelSaveConstruct;

  moho::CAniDefaultSkelConstruct gCAniDefaultSkelConstruct;
} // namespace
