// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <memory>

#include <gtest/gtest.h>

#include "moho/animation/CAniPose.h"
#include "moho/entity/UserEntity.h"
#include "moho/mesh/Mesh.h"

TEST(
  MeshPose,
  LosingSightFreezesTheMeshAtTheEndPoseAndOnlyReadsIt
)
{
  moho::SpatialDB<moho::MeshInstance> db;
  moho::MeshInstance mesh({1.0f, 1.0f, 1.0f}, &db, 0, 0, true, {});
  ASSERT_NE(mesh.curPose->mBones.begin(), mesh.curPose->mBones.end());
  const auto sharedPose = std::make_shared<moho::CAniPose>(*mesh.curPose);
  sharedPose->mLocalTransform.pos_.x = 368.5f;
  sharedPose->mBones.begin()->mLocalTransform.pos_.y = 2.0f;
  sharedPose->mBones.begin()->mCompositeDirty = 0u;
  mesh.curPose->mLocalTransform.pos_.x = 368.0f;
  mesh.curPose->mBones.begin()->mLocalTransform.pos_.y = 1.5f;
  ASSERT_TRUE(mesh.ApplyStance(mesh.startTransform, mesh.endTransform, true, sharedPose, sharedPose));

  mesh.LockPose(true);
  EXPECT_EQ(mesh.isLocked, 1u);
  EXPECT_EQ(sharedPose->mLocalTransform.pos_.x, 368.5f);
  EXPECT_EQ(sharedPose->mBones.begin()->mLocalTransform.pos_.y, 2.0f);
  EXPECT_EQ(sharedPose->mBones.begin()->mCompositeDirty, 0u);
  EXPECT_EQ(mesh.curPose->mLocalTransform.pos_.x, 368.5f);
  EXPECT_EQ(mesh.curPose->mBones.begin()->mLocalTransform.pos_.y, 2.0f);

  mesh.currInterpolant = 0.5f;
  mesh.poseStill = 1u;
  mesh.LockPose(false);
  EXPECT_EQ(mesh.isLocked, 0u);
  EXPECT_EQ(mesh.currInterpolant, -1.0f);
  EXPECT_EQ(mesh.poseStill, 0u);
}

/**
 * Issue #1437: a building first seen as a memory is locked in the sync that makes its mesh, before any blend.
 */
TEST(
  MeshPose,
  AMeshLockedBeforeItsFirstBlendStandsAtItsPlaceInItsPose
)
{
  moho::SpatialDB<moho::MeshInstance> db;
  moho::MeshInstance mesh({1.0f, 1.0f, 1.0f}, &db, 0, 0, true, {});
  const auto pose = std::make_shared<moho::CAniPose>(*mesh.curPose);
  pose->mLocalTransform.pos_ = {100.0f, 20.0f, 300.0f};
  pose->mBones.begin()->mVisible = 0u;
  ASSERT_TRUE(mesh.ApplyStance(mesh.startTransform, mesh.endTransform, true, pose, pose));

  mesh.LockPose(true);
  const moho::VTransform& bone = mesh.curPose->mBones.begin()->GetCompositeTransform();
  EXPECT_EQ(bone.pos_.x, 100.0f + mesh.curPose->mBones.begin()->mLocalTransform.pos_.x);
  EXPECT_EQ(bone.pos_.z, 300.0f + mesh.curPose->mBones.begin()->mLocalTransform.pos_.z);
  EXPECT_EQ(mesh.curPose->mBones.begin()->mVisible, 0u);

  // Another army's view of the same mesh, which remembers the building in another pose; without one it keeps this.
  const auto otherPose = std::make_shared<moho::CAniPose>(*pose);
  otherPose->mBones.begin()->mVisible = 1u;
  ASSERT_TRUE(mesh.ApplyStance(mesh.startTransform, mesh.endTransform, true, otherPose, otherPose));
  EXPECT_EQ(mesh.isLocked, 1u);
  EXPECT_EQ(mesh.curPose->mBones.begin()->mVisible, 1u);
  ASSERT_TRUE(mesh.ApplyStance(mesh.startTransform, mesh.endTransform, true, nullptr, nullptr));
  EXPECT_EQ(mesh.curPose->mBones.begin()->mVisible, 1u);

  // Without poses in the stance the mesh keeps the one it has.
  mesh.LockPose(false);
  ASSERT_TRUE(mesh.ApplyStance(mesh.startTransform, mesh.endTransform, true, nullptr, nullptr));
  mesh.LockPose(true);
  EXPECT_EQ(mesh.curPose->mLocalTransform.pos_.x, 100.0f);
}

/**
 * Added in our engine implementation (issue #783): after a sync the unit's spatial box also holds the box the screen
 * shows until the next render, so the hover pick finds a moving unit where it is drawn; a box many stances old doesn't.
 */
TEST(
  MeshPose,
  SpatialBoxHoldsTheDrawnBoxWhileItIsAFewStancesOld
)
{
  moho::SpatialDB<moho::MeshInstance> db;
  moho::MeshInstance mesh({1.0f, 1.0f, 1.0f}, &db, 0, 0, true, {});
  // The swept box of the stance the sync applies (the mesh has no resource to build it from).
  const auto sweptIs = [&mesh] {
    mesh.boundsValid = 0u;
    mesh.renderMinX = 10.0f;
    mesh.renderMinY = 0.0f;
    mesh.renderMinZ = 0.0f;
    mesh.renderMaxX = 11.0f;
    mesh.renderMaxY = 1.0f;
    mesh.renderMaxZ = 1.0f;
  };
  // A box never drawn (NaN) gives the swept box alone.
  ASSERT_TRUE(mesh.ApplyStance(mesh.startTransform, mesh.endTransform, true, nullptr, nullptr));
  sweptIs();
  moho::math::AxisAlignedBox3f box = mesh.GetSweptAndDrawnBox();
  EXPECT_EQ(box.Min.x, 10.0f);
  EXPECT_EQ(box.Max.x, 11.0f);

  // Drawn, then a tick's stance: both, where the screen shows it and where the stance goes.
  mesh.xMin = 8.0f;
  mesh.yMin = 0.0f;
  mesh.zMin = 0.0f;
  mesh.xMax = 9.0f;
  mesh.yMax = 1.0f;
  mesh.zMax = 1.0f;
  mesh.stancesSinceDrawn = 0u;
  ASSERT_TRUE(mesh.ApplyStance(mesh.startTransform, mesh.endTransform, true, nullptr, nullptr));
  sweptIs();
  box = mesh.GetSweptAndDrawnBox();
  EXPECT_EQ(box.Min.x, 8.0f);
  EXPECT_EQ(box.Max.x, 11.0f);
  EXPECT_EQ(box.Max.y, 1.0f);

  // Still with as many stances as a slow frame at the highest speed brings; not after more without a draw (off screen,
  // a replay's fast-forward), whose box would reach back to where the unit was long ago.
  while (mesh.stancesSinceDrawn < moho::MeshInstance::kDrawnBoxStances) {
    ASSERT_TRUE(mesh.ApplyStance(mesh.startTransform, mesh.endTransform, true, nullptr, nullptr));
  }
  sweptIs();
  EXPECT_EQ(mesh.GetSweptAndDrawnBox().Min.x, 8.0f);
  ASSERT_TRUE(mesh.ApplyStance(mesh.startTransform, mesh.endTransform, true, nullptr, nullptr));
  sweptIs();
  box = mesh.GetSweptAndDrawnBox();
  EXPECT_EQ(box.Min.x, 10.0f);
  EXPECT_EQ(box.Max.x, 11.0f);
  // The count stops at its top, not wrapping round to a fresh one.
  for (int i = 0; i < 300; ++i) {
    (void)mesh.ApplyStance(mesh.startTransform, mesh.endTransform, true, nullptr, nullptr);
  }
  EXPECT_EQ(mesh.stancesSinceDrawn, 0xFFu);
}

TEST(
  MeshPose,
  MeshRebuildRestoresOnlyAPoseTheEntityOwns
)
{
  moho::SpatialDB<moho::MeshInstance> db;
  moho::MeshInstance mesh({1.0f, 1.0f, 1.0f}, &db, 0, 0, true, {});
  ASSERT_NE(mesh.curPose->mBones.begin(), mesh.curPose->mBones.end());

  const auto oldPose = std::make_shared<moho::CAniPose>(*mesh.curPose);
  oldPose->mLocalTransform.pos_.x = 12.0f;
  oldPose->mBones.begin()->mLocalTransform.pos_.y = 3.0f;

  // A pose the sync still shares with the sim's animation actor keeps the sim's frame.
  const auto simPose = std::make_shared<moho::CAniPose>(*mesh.curPose);
  simPose->mLocalTransform.pos_.x = 368.5f;
  simPose->mBones.begin()->mLocalTransform.pos_.y = 2.0f;
  simPose->mBones.begin()->mCompositeDirty = 0u;
  const std::shared_ptr<moho::CAniPose> entityHandle = simPose;
  EXPECT_TRUE(moho::UserEntity::RestorePoseAfterMeshRebuild(entityHandle, oldPose));
  EXPECT_EQ(simPose->mLocalTransform.pos_.x, 368.5f);
  EXPECT_EQ(simPose->mBones.begin()->mLocalTransform.pos_.y, 2.0f);
  EXPECT_EQ(simPose->mBones.begin()->mCompositeDirty, 0u);

  // A pose made for the new mesh alone takes the old mesh's pose.
  const auto ownPose = std::make_shared<moho::CAniPose>(*mesh.curPose);
  EXPECT_TRUE(moho::UserEntity::RestorePoseAfterMeshRebuild(ownPose, oldPose));
  EXPECT_EQ(ownPose->mLocalTransform.pos_.x, 12.0f);
  EXPECT_EQ(ownPose->mBones.begin()->mLocalTransform.pos_.y, 3.0f);
}
