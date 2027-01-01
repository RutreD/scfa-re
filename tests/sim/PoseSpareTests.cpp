// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A unit's pose update while someone else holds its poses, as a client's sync data does: the new pose goes into the
// pose retired one update earlier once nobody else holds it, and never into a pose someone still holds.
#include <cstdint>
#include <cstring>
#include <memory>

#include <gtest/gtest.h>

#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"

namespace
{
#if SCFA_ARCH_64BIT
  /**
   * What a client's sync data holds of a unit between two beats: its current and its prior pose.
   */
  struct SClientHandles
  {
    std::shared_ptr<moho::CAniPose> mPose;
    std::shared_ptr<moho::CAniPose> mPriorPose;

    void Sync(
      const moho::CAniActor& actor
    )
    {
      mPose = actor.mPose;
      mPriorPose = actor.mPriorPose;
    }
  };
#endif

  [[nodiscard]] moho::VTransform WorldAt(
    const float x
  )
  {
    moho::VTransform world{};
    world.pos_.x = x;
    return world;
  }

  [[nodiscard]] std::shared_ptr<moho::CAniPose> NewPose()
  {
    return std::make_shared<moho::CAniPose>(moho::CAniSkel::GetDefaultSkeleton(), 1.0f);
  }
} // namespace

TEST(
  PoseSpare,
  PosesNobodyElseHoldsAreReusedInPlace
)
{
  moho::CAniActor actor(NewPose(), NewPose());
  const moho::CAniPose* const pose = actor.mPose.get();
  const moho::CAniPose* const priorPose = actor.mPriorPose.get();

  actor.UpdateManipulators(WorldAt(1.0f));

  EXPECT_EQ(actor.mPose.get(), priorPose);
  EXPECT_EQ(actor.mPriorPose.get(), pose);
#if SCFA_ARCH_64BIT
  EXPECT_EQ(actor.mSparePose, nullptr);
#endif
}

#if SCFA_ARCH_64BIT
TEST(
  PoseSpare,
  UpdateWritesIntoThePoseTheClientLetGoOf
)
{
  moho::CAniActor actor(NewPose(), NewPose());
  SClientHandles client;
  client.Sync(actor);

  // Both poses are held: the update makes a new one, and the one it retired waits.
  const moho::CAniPose* const retired = actor.mPriorPose.get();
  actor.UpdateManipulators(WorldAt(1.0f));
  EXPECT_NE(actor.mPose.get(), retired);
  EXPECT_EQ(actor.mSparePose.get(), retired);

  // The client takes the next beat's poses and lets go of the retired one.
  client.Sync(actor);
  const moho::CAniPose* const retiredNext = actor.mPriorPose.get();
  actor.UpdateManipulators(WorldAt(2.0f));

  EXPECT_EQ(actor.mPose.get(), retired);
  EXPECT_EQ(actor.mPose.use_count(), 1);
  EXPECT_EQ(actor.mSparePose.get(), retiredNext);
  EXPECT_EQ(actor.ReusedPoseDifference(WorldAt(2.0f)), nullptr);

  // And so on: three pose objects take turns, and no update makes a new one.
  client.Sync(actor);
  actor.UpdateManipulators(WorldAt(3.0f));
  EXPECT_EQ(actor.mPose.get(), retiredNext);
  EXPECT_EQ(actor.ReusedPoseDifference(WorldAt(3.0f)), nullptr);
}

TEST(
  PoseSpare,
  APoseSomeoneStillHoldsIsNotWritten
)
{
  moho::CAniActor actor(NewPose(), NewPose());
  SClientHandles client;
  client.Sync(actor);
  actor.UpdateManipulators(WorldAt(1.0f));

  // A frame still draws the retired pose when the next update comes.
  const std::shared_ptr<moho::CAniPose> drawn = actor.mSparePose;
  ASSERT_NE(drawn, nullptr);
  const std::uint32_t edits = drawn->EditCount();
  const moho::VTransform world = drawn->mLocalTransform;

  client.Sync(actor);
  actor.UpdateManipulators(WorldAt(2.0f));

  EXPECT_NE(actor.mPose.get(), drawn.get());
  EXPECT_NE(actor.mSparePose.get(), drawn.get());
  EXPECT_EQ(drawn->EditCount(), edits);
  EXPECT_EQ(std::memcmp(&drawn->mLocalTransform, &world, sizeof(world)), 0);
}

TEST(
  PoseSpare,
  NewPosesDropTheSpare
)
{
  moho::CAniActor actor(NewPose(), NewPose());
  SClientHandles client;
  client.Sync(actor);
  actor.UpdateManipulators(WorldAt(1.0f));
  ASSERT_NE(actor.mSparePose, nullptr);

  actor.AssignPoses(NewPose(), NewPose());

  EXPECT_EQ(actor.mSparePose, nullptr);
}

TEST(
  PoseSpare,
  TheSpareIsReleasedOnceNobodyElseHoldsThePoses
)
{
  moho::CAniActor actor(NewPose(), NewPose());
  SClientHandles client;
  client.Sync(actor);
  actor.UpdateManipulators(WorldAt(1.0f));
  ASSERT_NE(actor.mSparePose, nullptr);

  // The client goes away: the next update overwrites its own retired pose in place and keeps no spare.
  client = {};
  const moho::CAniPose* const retired = actor.mPriorPose.get();
  actor.UpdateManipulators(WorldAt(2.0f));

  EXPECT_EQ(actor.mPose.get(), retired);
  EXPECT_EQ(actor.mSparePose, nullptr);
}

TEST(
  PoseSpare,
  OnePoseInBothPlacesIsNeverTheSpare
)
{
  const std::shared_ptr<moho::CAniPose> both = NewPose();
  const moho::CAniPose* const first = both.get();
  moho::CAniActor actor(both, both);

  actor.UpdateManipulators(WorldAt(1.0f));
  EXPECT_EQ(actor.mSparePose, nullptr);
  EXPECT_EQ(actor.mPriorPose.get(), first);
  EXPECT_NE(actor.mPose.get(), first);
}

TEST(
  PoseSpare,
  AUnitThatFallsAsleepReleasesItsSpare
)
{
  moho::CAniActor actor(NewPose(), NewPose());
  SClientHandles client;
  client.Sync(actor);
  const moho::VTransform world = WorldAt(1.0f);

  actor.UpdateManipulators(world);
  client.Sync(actor);
  actor.UpdateManipulators(world); // the same pose again: found steady
  client.Sync(actor);
  ASSERT_NE(actor.mSparePose, nullptr);

  actor.UpdateManipulators(world); // skipped, and asleep from here on

  EXPECT_TRUE(actor.mPoseAsleep);
  EXPECT_EQ(actor.mSparePose, nullptr);
}
#endif
