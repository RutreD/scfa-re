// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A unit whose builder arm has a target (sim_ParallelPoseBuilderArm): its update goes to a worker only when the script
// function the arm would call does nothing. Any other script function runs inside the update, as without workers.
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

#include <gtest/gtest.h>

#include "LoneUnit.h"
#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/ai/CAiBuilderImpl.h"
#include "moho/ai/CBuilderArmManipulator.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/animation/PoseJobs.h"
#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimWorkerPool.h"

namespace
{
  constexpr const char* kStart = "OnStartBuilderTracking";
  constexpr const char* kStop = "OnStopBuilderTracking";

  [[nodiscard]] std::shared_ptr<moho::CAniPose> NewPose()
  {
    return std::make_shared<moho::CAniPose>(moho::CAniSkel::GetDefaultSkeleton(), 1.0f);
  }

  class BuilderArmJob : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      moho::sim_Workers = 1;
      ASSERT_TRUE(moho::CSimWorkerPool::ParallelEnabled());
      LuaPlus::LuaObject script;
      script.AssignNewTable(&mState, 0, 1);
      mUnit->SetLuaObject(script);
      mUnit->mPendingTransform = moho::VTransform{};
      mUnit->AniActor = new moho::CAniActor(NewPose(), NewPose());
      mUnit->AiBuilder = new moho::CAiBuilderImpl(mUnit.get());
      mUnit->AiBuilder->BuilderSetAimTarget(moho::math::Vector3f{10.0f, 0.0f, 0.0f});
      mArm = ArmOf(*mUnit);
      moho::CSimJobStream::Get().Warm();
    }

    void TearDown() override
    {
      moho::POSE_FinishStage();
      moho::sim_ParallelPoseBuilderArm = true;
      mArm.reset();
      mUnit.reset(); // before the script state its object lives in
    }

    /**
     * The unit's script function `name` with this body.
     */
    void Script(
      const char* const name,
      const char* const body
    )
    {
      lua_State* const L = mState.GetCState();
      const std::string code = std::string("return function(self) ") + body + " end";
      mUnit->mLuaObj.PushStack(L);
      lua_pushstring(L, name);
      ASSERT_EQ(luaL_loadbuffer(L, code.c_str(), code.size(), "=script"), 0);
      lua_call(L, 0, 1);
      lua_settable(L, -3);
      lua_settop(L, 0);
    }

    [[nodiscard]] bool Ran() const
    {
      return static_cast<bool>(mState.GetGlobal("ran"));
    }

    /**
     * One update; whether it went to the workers.
     */
    bool Update()
    {
      const std::uint64_t queued = moho::CSimJobStream::Get().Stats().mQueued;
      moho::POSE_UpdateManipulators(*mUnit);
      return moho::CSimJobStream::Get().Stats().mQueued != queued;
    }

    /**
     * The class itself, not one derived from it: the queue asks for the exact type.
     */
    [[nodiscard]] static std::unique_ptr<moho::CBuilderArmManipulator> ArmOf(
      moho::Unit& unit
    )
    {
      auto arm = std::make_unique<moho::CBuilderArmManipulator>();
      arm->mOwnerActor = unit.AniActor;
      arm->mGoalUnit.ResetFromObject(&unit);
      arm->mEnabled = true;
      arm->mReferenceBoneIdx = 0;
      arm->AddWatchBone(0);
      arm->mActorOrderLink.ListLinkBefore(&unit.AniActor->mManipulatorsByPrecedence);
      return arm;
    }

    mutable LuaPlus::LuaState mState{LuaPlus::LuaState::LIB_BASE};
    std::unique_ptr<moho::Unit> mUnit{scfa::tests::LoneUnit()};
    std::unique_ptr<moho::CBuilderArmManipulator> mArm;
  };
} // namespace

TEST_F(
  BuilderArmJob,
  AScriptThatDoesSomethingRunsInsideTheUpdate
)
{
  Script(kStart, "ran = true");
  EXPECT_FALSE(Update());
  EXPECT_TRUE(Ran()) << "the next unit's update would run before this unit's script";
  EXPECT_TRUE(mArm->mTrackingScriptActive);
}

TEST_F(
  BuilderArmJob,
  AStopThatDoesSomethingKeepsATurningArmHere
)
{
  Script(kStart, "");
  Script(kStop, "ran = true");
  mArm->mTrackingScriptActive = true;
  EXPECT_FALSE(Update()) << "the arm may come to rest in this update";

  // At rest: the angle that the target asks for, so that the arm stops turning.
  for (int i = 0; i < 200 && mArm->mTrackingScriptActive; ++i) {
    EXPECT_FALSE(Ran());
    (void)Update();
  }
  EXPECT_FALSE(mArm->mTrackingScriptActive);
  EXPECT_TRUE(Ran());
}

TEST_F(
  BuilderArmJob,
  EmptyScriptsLetTheWorkersTurnTheArm
)
{
  Script(kStart, "");
  Script(kStop, "return");

  // The same arm turned here, for every step to compare with.
  const std::unique_ptr<moho::Unit> here = scfa::tests::LoneUnit();
  here->SetLuaObject(mUnit->mLuaObj);
  here->mPendingTransform = mUnit->mPendingTransform;
  here->AniActor = new moho::CAniActor(NewPose(), NewPose());
  here->AiBuilder = new moho::CAiBuilderImpl(here.get());
  here->AiBuilder->BuilderSetAimTarget(mUnit->AiBuilder->BuilderGetAimTarget());
  auto expected = ArmOf(*here);

  int changes = 0;
  for (int i = 0; i < 200; ++i) {
    const bool wasTracking = mArm->mTrackingScriptActive;
    moho::CSimJobStream::Get().Warm();
    EXPECT_TRUE(Update()) << "step " << i;
    moho::POSE_FinishStage();
    here->AniActor->UpdateManipulators(here->mPendingTransform);

    EXPECT_EQ(std::memcmp(&mArm->mHeading, &expected->mHeading, sizeof(float)), 0) << "step " << i;
    EXPECT_EQ(mArm->mTrackingScriptActive, expected->mTrackingScriptActive) << "step " << i;
    EXPECT_EQ(mArm->mOnTarget, expected->mOnTarget) << "step " << i;
    EXPECT_EQ(mArm->mTriggered, expected->mTriggered) << "step " << i;
    EXPECT_EQ(mUnit->AiBuilder->BuilderGetOnTarget(), here->AiBuilder->BuilderGetOnTarget()) << "step " << i;
    changes += wasTracking != mArm->mTrackingScriptActive ? 1 : 0;
  }
  EXPECT_EQ(changes, 2) << "it started and stopped turning";
  EXPECT_TRUE(mArm->mOnTarget);
  expected.reset();
}

TEST_F(
  BuilderArmJob,
  OffKeepsAnArmWithATargetHere
)
{
  Script(kStart, "");
  moho::sim_ParallelPoseBuilderArm = false;
  EXPECT_FALSE(Update());
}
