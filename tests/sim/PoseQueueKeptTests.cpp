// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// An actor keeps that all its manipulators can run in a pose job (sim_PoseQueueKept). Everything that can change that
// answer wakes the actor, and the next update asks the manipulators again.
#include <cstdint>
#include <memory>

#include <gtest/gtest.h>

#include "LoneUnit.h"
#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/ai/CAiBuilderImpl.h"
#include "moho/ai/CAimManipulator.h"
#include "moho/ai/CBuilderArmManipulator.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/animation/CStorageManipulator.h"
#include "moho/animation/PoseJobs.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/core/UnitWeapon.h"
#include "moho/unit/tasks/CFireWeaponTask.h"

#if SCFA_ARCH_64BIT
namespace moho
{
  int cfunc_IAniManipulatorEnable(lua_State* luaContext);
  int cfunc_CAimManipulatorSetHeadingPitch(lua_State* luaContext);
  int cfunc_CBuilderArmManipulatorSetHeadingPitch(lua_State* luaContext);
} // namespace moho

namespace
{
  constexpr std::uint8_t kAllAtRest =
    moho::CAniActor::kPoseQueueYes | moho::CAniActor::kPoseQueueAim | moho::CAniActor::kPoseQueueArm;

  [[nodiscard]] std::shared_ptr<moho::CAniPose> NewPose()
  {
    return std::make_shared<moho::CAniPose>(moho::CAniSkel::GetDefaultSkeleton(), 1.0f);
  }

  /**
   * A manipulator of a class the pose queue does not know: its unit's update stays on the sim thread.
   */
  class CForeignManipulator final : public moho::IAniManipulator
  {
  public:
    explicit CForeignManipulator(
      moho::CAniActor* const actor
    )
      : IAniManipulator(nullptr, actor, 0)
    {}
  };

  /**
   * A builder with a weapon, its aim manipulator and its builder arm, both at rest.
   */
  class PoseQueueKept : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      moho::sim_Workers = 1;
      ASSERT_TRUE(moho::CSimWorkerPool::ParallelEnabled());
      GiveScript(*mUnit);
      mUnit->mPendingTransform = moho::VTransform{};
      mUnit->AniActor = new moho::CAniActor(NewPose(), NewPose());
      mUnit->AiBuilder = new moho::CAiBuilderImpl(mUnit.get());

      mWeapon = std::make_unique<moho::UnitWeapon>();
      mWeapon->mUnit = mUnit.get();
      mWeapon->mSim = reinterpret_cast<moho::Sim*>(mSim.bytes);
      mWeapon->mWeaponBlueprint = &mWeaponBlueprint;
      mWeapon->mFireWeaponTask = new moho::CFireWeaponTask(mWeapon.get());
      (void)moho::CTask::CreateTaskThread(mWeapon->mFireWeaponTask, &mStage, false);
      GiveScript(*mWeapon);

      mAim = NewAim();
      mArm = std::make_unique<moho::CBuilderArmManipulator>();
      mArm->mGoalUnit.ResetFromObject(mUnit.get());
      mArm->mReferenceBoneIdx = 0;
      Install(*mArm);

      moho::CSimJobStream::Get().Warm();
      ASSERT_TRUE(Update());
      ASSERT_EQ(Kept(), kAllAtRest);
    }

    void TearDown() override
    {
      moho::POSE_FinishStage();
      mAim.reset();
      mArm.reset();
      mStage.Teardown();
      mWeapon.reset();
      mUnit.reset(); // before the script state its object lives in
    }

    /**
     * One update to its end; whether it went to the workers.
     */
    bool Update()
    {
      const std::uint64_t queued = moho::CSimJobStream::Get().Stats().mQueued;
      moho::POSE_UpdateManipulators(*mUnit);
      const bool onWorkers = moho::CSimJobStream::Get().Stats().mQueued != queued;
      moho::POSE_FinishStage();
      moho::CSimJobStream::Get().Warm();
      return onWorkers;
    }

    [[nodiscard]] std::uint8_t Kept() const
    {
      return mUnit->AniActor->mPoseQueueKept;
    }

    void GiveScript(
      moho::CScriptObject& object
    )
    {
      LuaPlus::LuaObject script;
      script.AssignNewTable(&mState, 0, 1);
      object.SetLuaObject(script);
    }

    void Install(
      moho::IAniManipulator& manipulator
    )
    {
      manipulator.mOwnerActor = mUnit->AniActor;
      manipulator.mEnabled = true;
      manipulator.AddWatchBone(0);
      manipulator.mActorOrderLink.ListLinkBefore(&mUnit->AniActor->mManipulatorsByPrecedence);
      GiveScript(manipulator);
    }

    [[nodiscard]] std::unique_ptr<moho::CAimManipulator> NewAim()
    {
      auto aim = std::make_unique<moho::CAimManipulator>();
      aim->mUnit.ResetFromObject(mUnit.get());
      aim->mWeapon.ResetFromObject(mWeapon.get());
      aim->SetEnabled(true);
      aim->mMaxHeading = 3.0f;
      aim->mHeadingMaxSlew = 0.1f;
      Install(*aim);
      return aim;
    }

    /**
     * A script's call of the engine function `method` on `object` with `numbers` arguments of 1.
     */
    void Call(
      const lua_CFunction method,
      moho::CScriptObject& object,
      const int numbers
    )
    {
      lua_State* const L = mState.GetCState();
      lua_pushcfunction(L, method);
      object.mLuaObj.PushStack(L);
      for (int i = 0; i < numbers; ++i) {
        lua_pushnumber(L, 1.0f);
      }
      lua_call(L, numbers + 1, 0);
      lua_settop(L, 0);
    }

    mutable LuaPlus::LuaState mState{LuaPlus::LuaState::LIB_BASE};
    scfa::tests::SimStorage mSim;
    moho::RUnitBlueprintWeapon mWeaponBlueprint{};
    moho::CTaskStage mStage;
    std::unique_ptr<moho::Unit> mUnit{scfa::tests::LoneUnit()};
    std::unique_ptr<moho::UnitWeapon> mWeapon;
    std::unique_ptr<moho::CAimManipulator> mAim;
    std::unique_ptr<moho::CBuilderArmManipulator> mArm;
  };
} // namespace

TEST_F(
  PoseQueueKept,
  StaysWhileNothingHappens
)
{
  for (int i = 0; i < 5; ++i) {
    (void)Update();
    EXPECT_EQ(Kept(), kAllAtRest);
  }
}

TEST_F(
  PoseQueueKept,
  ANewWeaponTargetDropsIt
)
{
  moho::CAiTarget ground{};
  ground.targetType = moho::EAiTargetType::AITARGET_Ground;
  mWeapon->SetTarget(&ground);
  EXPECT_EQ(Kept(), 0u) << "a worker would aim as if there were no target";
}

TEST_F(
  PoseQueueKept,
  AScriptCallOnTheWeaponDropsIt
)
{
  EXPECT_EQ(moho::SCR_FromLua_UnitWeapon(mWeapon->mLuaObj, &mState), mWeapon.get());
  EXPECT_EQ(Kept(), 0u);
}

TEST_F(
  PoseQueueKept,
  AScriptCallOnTheAimManipulatorDropsIt
)
{
  Call(&moho::cfunc_CAimManipulatorSetHeadingPitch, *mAim, 2);
  EXPECT_EQ(Kept(), 0u);
  EXPECT_FALSE(Update()) << "it starts to turn back, which calls a script function";
}

TEST_F(
  PoseQueueKept,
  AScriptCallOnTheBuilderArmDropsIt
)
{
  Call(&moho::cfunc_CBuilderArmManipulatorSetHeadingPitch, *mArm, 2);
  EXPECT_EQ(Kept(), 0u);
  EXPECT_FALSE(Update()) << "it starts to turn back, which calls a script function";
}

TEST_F(
  PoseQueueKept,
  AManipulatorEnabledByAScriptDropsIt
)
{
  // Of no unit: the queue refuses it.
  const std::unique_ptr<moho::CAimManipulator> other = NewAim();
  other->mUnit.ResetFromObject(nullptr);
  static_cast<moho::IAniManipulator&>(*other).mEnabled = false;
  (void)Update();
  ASSERT_EQ(Kept(), kAllAtRest) << "a disabled one is not asked";

  Call(&moho::cfunc_IAniManipulatorEnable, *other, 0);
  EXPECT_EQ(Kept(), 0u);
  EXPECT_FALSE(Update());
}

TEST_F(
  PoseQueueKept,
  ANewManipulatorDropsIt
)
{
  const CForeignManipulator foreign(mUnit->AniActor);
  EXPECT_EQ(Kept(), 0u);
  EXPECT_FALSE(Update());
}

TEST_F(
  PoseQueueKept,
  AThreadThatWaitsOnAManipulatorDropsIt
)
{
  auto* const thread = new moho::CTaskThread(&mStage);
  mAim->EventSetSignaled(false);
  ASSERT_NE(mAim->EventWait(thread), nullptr);
  EXPECT_EQ(Kept(), 0u);
  EXPECT_FALSE(Update()) << "the update may wake the thread";
  mAim->EventSetSignaled(true);
}

TEST_F(
  PoseQueueKept,
  ATargetOfTheBuilderIsSeenWithoutAWake
)
{
  mUnit->AiBuilder->BuilderSetAimTarget(moho::math::Vector3f{10.0f, 0.0f, 0.0f});
  EXPECT_EQ(Kept(), kAllAtRest) << "nothing wakes the actor here: every update asks for this target";
  (void)Update();
  EXPECT_EQ(Kept(), 0u);
}

TEST_F(
  PoseQueueKept,
  AMovingAimManipulatorKeepsNothingWhateverComesAfterIt
)
{
  mArm.reset();
  moho::CStorageManipulator storage;
  storage.mUnit = mUnit.get();
  Install(storage);
  mAim->SetHeadingPitch(1.0f, 0.0f);
  mAim->mIsTracking = true; // turning already: no script to call
  moho::POSE_WakeActor(mUnit->AniActor);
  EXPECT_TRUE(Update());
  EXPECT_EQ(Kept(), 0u) << "the storage manipulator behind it does not make the answer last";
}
#endif
