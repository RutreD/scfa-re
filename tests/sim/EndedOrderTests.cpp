// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: a script that a task's step runs can end the order, which deletes the task. The
// step must then leave the task's memory alone (IsTaskDestroyed, src/moho/task/CTask.h).

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <gtest/gtest.h>

#include "LoneUnit.h"
#include "NoRules.h"
#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiBuilderImpl.h"
#include "moho/ai/CAiTransportImpl.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/misc/Listener.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/script/CUnitScriptTask.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/core/EFireStateTypeInfo.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CBuildTaskHelper.h"
#include "moho/unit/tasks/CFactoryBuildTask.h"
#include "moho/unit/tasks/CUnitCallLandTransport.h"
#include "moho/unit/tasks/CUnitCallTransport.h"
#include "moho/unit/tasks/CUnitCaptureTask.h"
#include "moho/unit/tasks/CUnitLoadUnits.h"
#include "moho/unit/tasks/CUnitMobileBuildTask.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "moho/unit/tasks/CUnitPatrolTask.h"
#include "moho/unit/tasks/CUnitRefuel.h"
#include "moho/unit/tasks/CUnitRepairTask.h"
#include "moho/unit/tasks/CUnitUpgradeTask.h"

namespace
{
  using scfa::tests::LoneUnit;

  /**
   * The memory of the last `Watched` task, and what it held when the task was deleted: its last values, as freed
   * memory mostly does. Nothing may write it afterwards.
   */
  std::vector<std::byte> gMemory;
  std::vector<std::byte> gAtDeletion;
  int gDeleted = 0;

  /**
   * `Task`, but its memory stays readable after its deletion.
   */
  template <class Task>
  class Watched final : public Task
  {
  public:
    using Task::Task;

    static void* operator new(
      const std::size_t size
    )
    {
      gMemory.assign(size, std::byte{0xCD});
      return gMemory.data();
    }

    static void operator delete(
      void* const memory
    )
    {
      EXPECT_EQ(memory, gMemory.data());
      gAtDeletion = gMemory;
      ++gDeleted;
    }
  };

  [[nodiscard]] bool FreedMemoryIsUntouched()
  {
    return gMemory == gAtDeletion;
  }

  /**
   * What an order starts its tasks from.
   */
  class Dispatch final : public moho::CCommandTask
  {
  public:
    Dispatch(
      moho::Unit* const unit,
      moho::CTaskStage& stage
    )
      : CCommandTask(unit, nullptr)
    {
      moho::CTask::CreateTaskThread(this, &stage, false);
    }

    int Execute() override
    {
      ++calls;
      return 1;
    }

    int calls = 0;
  };

  /**
   * A task that builds, reduced to its helper.
   */
  class BuildTask : public moho::CCommandTask
  {
  public:
    explicit BuildTask(
      moho::CCommandTask* const parent
    )
      : CCommandTask(parent)
      , mHelper("MobileBuild", parent->mUnit)
    {}

    int Execute() override
    {
      step(*this);
      return 1;
    }

    moho::CBuildTaskHelper mHelper;
    static inline std::function<void(BuildTask&)> step;
  };

  /**
   * A building task whose step starts with the unit in `newUnit`, as making one needs a game.
   */
  template <class Task>
  class Begins : public Task
  {
  public:
    using Task::Task;

    int Execute() override
    {
      if constexpr (std::is_same_v<Task, moho::CUnitMobileBuildTask>) {
        return this->BeginBuild(newUnit);
      } else {
        return this->BeginBuild(*newUnit);
      }
    }

    static inline moho::Unit* newUnit = nullptr;
  };

  /**
   * A navigator that knows its goal and goes nowhere.
   */
  class StillNavigator final : public moho::IAiNavigator
  {
  public:
    moho::Unit* GetUnit() override
    {
      return nullptr;
    }
    void SetGoal(
      const moho::SAiNavigatorGoal&
    ) override
    {
      ++goals;
    }
    void SetDestUnit(
      moho::Entity*
    ) override
    {}
    void AbortMove() override {}
    void BroadcastResumeTaskEvent() override {}
    void SetSpeedThroughGoal(
      bool
    ) override
    {}
    moho::math::Vector3f GetCurrentTargetPos() const override
    {
      return {};
    }
    moho::math::Vector3f GetGoalPos() const override
    {
      return {};
    }
    moho::EAiNavigatorStatus GetStatus() const override
    {
      return moho::AINAVSTATUS_Idle;
    }
    bool HasGoodPath() const override
    {
      return false;
    }
    bool FollowingLeader() const override
    {
      return false;
    }
    void IgnoreFormation(
      bool
    ) override
    {}
    bool IsIgnoringFormation() const override
    {
      return false;
    }
    bool AtGoal() const override
    {
      return false;
    }
    bool CanPathTo(
      moho::math::Vector3f*,
      const moho::SAiNavigatorGoal&
    ) const override
    {
      return false;
    }
    void Func1() override {}
    moho::SNavPath* GetNavPath() const override
    {
      return nullptr;
    }
    void PushStack(
      LuaPlus::LuaState*
    ) override
    {}
    bool NavigatorMakeIdle() override
    {
      return false;
    }

    int goals = 0;
  };

  std::function<void()> gEndOrder;

  /**
   * Stands for the script of a weapon that is told to let go of its target.
   */
  class EndsWithItsTarget final : public moho::Listener<moho::EAiAttackerEvent>
  {
  public:
    void OnEvent(
      moho::EAiAttackerEvent
    ) override
    {
      gEndOrder();
    }
  };

  int EndOrder(
    lua_State*
  )
  {
    if (gEndOrder) {
      gEndOrder();
    }
    return 0;
  }

  /**
   * The scripts `Hears` gave a unit, in the order they ran.
   */
  std::vector<std::string> gHeard;

  int Heard(
    lua_State* const L
  )
  {
    gHeard.emplace_back(lua_tostring(L, lua_upvalueindex(1)));
    return 0;
  }

  class EndedOrder : public ::testing::Test
  {
  protected:
    EndedOrder()
    {
      mBlueprint.mSizeX = mBlueprint.mSizeY = mBlueprint.mSizeZ = 1.0f;
      for (const auto& unit : {mBuilder.get(), mTarget.get(), mOther.get()}) {
        unit->BluePrint = &mBlueprint;
        unit->mVarDat.mMaxHealth = 100.0f;
        unit->mVarDat.mHealth = 50.0f;
        unit->mVarDat.mFractionComplete = 1.0f;
        LuaPlus::LuaObject script;
        script.AssignNewTable(&mState, 0, 1);
        unit->SetLuaObject(script);
      }
      mDispatch = std::make_unique<Dispatch>(mBuilder.get(), mStage);
      gHeard.clear();
      // As a cleared command queue does it.
      gEndOrder = [this] {
        ++mEnded;
        mDispatch->TaskInterruptSubtasks();
      };
    }

    ~EndedOrder() override
    {
      gEndOrder = nullptr;
      BuildTask::step = nullptr;
      mStage.Teardown();
      mDispatch.reset();
      mBuilder.reset(); // before the script state their objects live in
      mTarget.reset();
      mOther.reset();
    }

    /**
     * The unit's script `name` ends the builder's order.
     */
    void EndsTheOrder(
      moho::Unit& unit,
      const char* const name
    )
    {
      lua_State* const L = mState.GetCState();
      unit.mLuaObj.PushStack(L);
      lua_pushstring(L, name);
      lua_pushcclosure(L, &EndOrder, 0);
      lua_settable(L, -3);
      lua_settop(L, 0);
    }

    /**
     * The unit's script `name` notes itself in `gHeard`.
     */
    void Hears(
      moho::Unit& unit,
      const char* const name
    )
    {
      lua_State* const L = mState.GetCState();
      unit.mLuaObj.PushStack(L);
      lua_pushstring(L, name);
      lua_pushstring(L, name);
      lua_pushcclosure(L, &Heard, 1);
      lua_settable(L, -3);
      lua_settop(L, 0);
    }

    /**
     * The frame, counted from now, in which the order's thread runs its next task. A step's 10 is the ninth.
     */
    [[nodiscard]] int Wait() const
    {
      return mDispatch->mOwnerThread->mPendingFrames;
    }

    [[nodiscard]] bool BuilderIs(
      const moho::EUnitState state
    ) const
    {
      return mBuilder->IsUnitState(state);
    }

    LuaPlus::LuaState mState{LuaPlus::LuaState::LIB_BASE};
    moho::RUnitBlueprint mBlueprint{nullptr, moho::RResId{}};
    moho::CTaskStage mStage;
    std::unique_ptr<moho::Unit> mBuilder{LoneUnit()};
    std::unique_ptr<moho::Unit> mTarget{LoneUnit()};
    std::unique_ptr<moho::Unit> mOther{LoneUnit()};
    std::unique_ptr<Dispatch> mDispatch;
    int mEnded = 0;
  };

  /**
   * FAF's OnStartBuild refuses a restricted unit, and one of a player who isn't an ally, this way.
   */
  TEST_F(
    EndedOrder,
    AScriptThatRefusesTheRepairEndsIt
  )
  {
    using Repair = Watched<moho::CUnitRepairTask>;
    gDeleted = 0;
    auto* const repair = new Repair(mDispatch.get(), mTarget.get(), false);
    repair->mBuildTargetUnit.ResetFromObject(mTarget.get());
    repair->mTaskState = moho::TASKSTATE_Processing;
    EndsTheOrder(*mBuilder, "OnStartBuild");

    mStage.UserFrame();

    EXPECT_EQ(mEnded, 1);
    ASSERT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
    EXPECT_EQ(mDispatch->calls, 1) << "the next order can start in the same beat";
    EXPECT_TRUE(BuilderIs(moho::UNITSTATE_Repairing)) << "what old recordings need";
    EXPECT_FALSE(mTarget->IsUnitState(moho::UNITSTATE_NoReclaim));
    EXPECT_EQ(mBuilder->GetFocusEntity(), nullptr);
  }

  TEST_F(
    EndedOrder,
    ARepairThatIsNotRefusedGoesOn
  )
  {
    auto* const repair = new moho::CUnitRepairTask(mDispatch.get(), mTarget.get(), true);
    repair->mBuildTargetUnit.ResetFromObject(mTarget.get());
    repair->mTaskState = moho::TASKSTATE_Processing;

    EXPECT_EQ(repair->Execute(), 0);

    EXPECT_EQ(repair->mTaskState, moho::TASKSTATE_Complete);
    EXPECT_TRUE(repair->mBuildHelper.mIsSilo);
    EXPECT_TRUE(BuilderIs(moho::UNITSTATE_Repairing));
    EXPECT_EQ(mBuilder->GetFocusEntity(), mTarget.get());
  }

  /**
   * The order's events come from outside the task's step too, where no task thread watches it.
   */
  TEST_F(
    EndedOrder,
    AScriptEndsTheOrderWhileItChanges
  )
  {
    using Repair = Watched<moho::CUnitRepairTask>;
    gDeleted = 0;
    auto* const repair = new Repair(mDispatch.get(), mTarget.get(), false);
    repair->mBuildTargetUnit.ResetFromObject(mTarget.get());
    repair->mBuildHelper.SetFocus(mTarget.get(), nullptr);
    repair->mTaskState = moho::TASKSTATE_Complete; // the event puts a repair that goes on back to its start
    EndsTheOrder(*mBuilder, "OnStopBuild");

    repair->OnEvent(moho::ECommandEvent{});

    EXPECT_GE(mEnded, 1);
    ASSERT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
  }

  TEST_F(
    EndedOrder,
    ACaptureIsFinishedWhenItsFirstScriptEndsTheOrder
  )
  {
    moho::CArmyImpl army;
    mTarget->ArmyRef = &army;
    mTarget->GetAttributes().mCapturable = true;
    gDeleted = 0;
    auto* const capture = new Watched<moho::CUnitCaptureTask>(mDispatch.get(), nullptr); // its own look needs a game
    capture->mTargetEntity.ResetFromObject(mTarget.get());
    capture->mHasStarted = true;
    capture->mTaskState = moho::TASKSTATE_Complete;
    EndsTheOrder(*mBuilder, "OnStopCapture");
    Hears(*mTarget, "OnStopBeingCaptured");
    Hears(*mTarget, "OnCaptured");

    mStage.UserFrame();
    mTarget->ArmyRef = nullptr;

    EXPECT_EQ(mEnded, 1);
    EXPECT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
    EXPECT_EQ(gHeard, (std::vector<std::string>{"OnStopBeingCaptured", "OnCaptured"}));
  }

  TEST_F(
    EndedOrder,
    TheCaptorHearsOfACaptureItsTargetEnds
  )
  {
    gDeleted = 0;
    auto* const capture = new Watched<moho::CUnitCaptureTask>(mDispatch.get(), nullptr); // its own look needs a game
    capture->mTargetEntity.ResetFromObject(mTarget.get());
    capture->mHasStarted = true;
    EndsTheOrder(*mTarget, "OnFailedBeingCaptured");
    Hears(*mBuilder, "OnFailedCapture");

    capture->OnEvent(moho::ECommandEvent{});

    EXPECT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
    EXPECT_EQ(gHeard, std::vector<std::string>{"OnFailedCapture"});
  }

  /**
   * A script of the build helper, and whose it is.
   */
  struct BuildScript
  {
    const char* name;
    bool ofTheTarget;
  };

  class EndedBuild : public EndedOrder, public ::testing::WithParamInterface<BuildScript>
  {};

  /**
   * A builder leaves its work item for the next one, and one of the scripts on the way ends the order.
   */
  TEST_P(
    EndedBuild,
    LeavesTheDeletedTaskAlone
  )
  {
    auto* const build = new Watched<BuildTask>(mDispatch.get());
    build->mHelper.SetFocus(mTarget.get(), nullptr);
    build->mHelper.mDelta = 0.5f; // a rebuild's head start, which the new unit must not get from a deleted task
    mOther->CreatorRef.ResetFromObject(mBuilder.get());
    mOther->mVarDat.mFractionComplete = 0.25f;
    EndsTheOrder(GetParam().ofTheTarget ? *mTarget : *mBuilder, GetParam().name);
    gDeleted = 0;
    bool toldInTime = false;
    BuildTask::step = [&](BuildTask& task) {
      const bool* const destroyed = task.mDestroyFlag;
      task.mHelper.SetFocus(mOther.get(), destroyed);
      toldInTime = moho::IsTaskDestroyed(destroyed);
    };

    mStage.UserFrame();

    EXPECT_TRUE(toldInTime);
    EXPECT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
    EXPECT_EQ(mOther->mVarDat.mFractionComplete, 0.25f);
    EXPECT_EQ(mDispatch->mOwnerThread->mTaskTop, mDispatch.get());
  }

  INSTANTIATE_TEST_SUITE_P(
    Scripts,
    EndedBuild,
    ::testing::Values(
      BuildScript{"OnFailedToBuild", false},
      BuildScript{"OnFailedToBeBuilt", true},
      BuildScript{"OnStopBuild", false},
      BuildScript{"OnAssignedFocusEntity", false},
      BuildScript{"OnStartBuild", false}
    ),
    [](const ::testing::TestParamInfo<BuildScript>& info) {
      return std::string(info.param.name);
    }
  );

  /**
   * Rules in which every unit is a shield generator.
   */
  class ShieldRules final : public scfa::tests::NoRules
  {
  public:
    explicit ShieldRules(
      const moho::RUnitBlueprint& blueprint
    )
    {
      (void)mShields.mBits.Add(static_cast<unsigned int>(blueprint.mBlueprintOrdinal));
    }

    const moho::EntityCategorySet* GetEntityCategory(
      const char* const name
    ) const override
    {
      return std::string_view(name) == "SHIELD" ? &mShields : nullptr;
    }

  private:
    moho::EntityCategorySet mShields;
  };

  /**
   * A builder that helps an unharmed shield generator whose shield is low and switched off. The game asks for its
   * ShieldIsOn in two places: with the shield repair fix of newer games, and without.
   */
  class EndedShieldAssist : public EndedOrder, public ::testing::WithParamInterface<bool>
  {
  protected:
    EndedShieldAssist()
    {
      constexpr std::uint32_t kFix = 1u << static_cast<std::uint32_t>(moho::EScfaSimFix::ShieldRepair);
      moho::gScfaSessionSimFixes = GetParam() ? (mFixesBefore | kFix) : (mFixesBefore & ~kFix);
      auto* const sim = reinterpret_cast<moho::Sim*>(mSimStorage->bytes);
      sim->mRules = &mRules;
      mTarget->SimulationRef = sim;
      mTarget->mVarDat.mHealth = mTarget->mVarDat.mMaxHealth;
      mTarget->FocusEntityRef.ResetFromObject(mOther.get());
      mBlueprint.Economy.BuildTime = 1.0f;
      mBuilder->GetAttributes().buildRate = 1.0f;
      mBuilder->ResourceConsumed = 1.0f;
    }

    ~EndedShieldAssist() override
    {
      mTarget->SimulationRef = nullptr;
      moho::gScfaSessionSimFixes = mFixesBefore;
    }

    const std::uint32_t mFixesBefore = moho::gScfaSessionSimFixes;
    ShieldRules mRules{mBlueprint};
    std::unique_ptr<scfa::tests::SimStorage> mSimStorage = std::make_unique<scfa::tests::SimStorage>();
  };

  TEST_P(
    EndedShieldAssist,
    IsNotReportedAsDone
  )
  {
    auto* const build = new Watched<BuildTask>(mDispatch.get());
    build->mHelper.SetFocus(mTarget.get(), nullptr);
    bool done = false;
    BuildTask::step = [&](BuildTask& task) {
      done = task.mHelper.UpdateWorkProgress(task.mDestroyFlag);
    };
    Hears(*mTarget, "ShieldIsOn");
    mStage.UserFrame();
    ASSERT_EQ(gHeard, std::vector<std::string>{"ShieldIsOn"});
    ASSERT_TRUE(done) << "nothing to do for a shield that is off, as long as the order goes on";
    gDeleted = 0;
    EndsTheOrder(*mTarget, "ShieldIsOn");

    mStage.UserFrame();

    EXPECT_FALSE(done);
    EXPECT_EQ(mEnded, 1);
    EXPECT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
  }

  TEST_P(
    EndedShieldAssist,
    LeavesTheDeletedRepairAlone
  )
  {
    auto* const repair = new Watched<moho::CUnitRepairTask>(mDispatch.get(), mTarget.get(), false);
    repair->mBuildTargetUnit.ResetFromObject(mTarget.get());
    repair->mBuildHelper.SetFocus(mTarget.get(), nullptr);
    repair->mTaskState = moho::TASKSTATE_Complete;
    gDeleted = 0;
    EndsTheOrder(*mTarget, "ShieldIsOn");

    mStage.UserFrame();

    EXPECT_EQ(mEnded, 1);
    ASSERT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
    EXPECT_EQ(mDispatch->mOwnerThread->mTaskTop, mDispatch.get());
  }

  INSTANTIATE_TEST_SUITE_P(Rules, EndedShieldAssist, ::testing::Bool(), [](const ::testing::TestParamInfo<bool>& info) {
    return std::string(info.param ? "WithTheRepairFix" : "WithoutTheRepairFix");
  });

  /**
   * Old recordings depend on what is left when a script refuses the unit: a factory that counts as building, holds
   * nothing and looks at its orders again in the ninth frame after this one.
   */
  TEST_F(
    EndedOrder,
    AFactoryWhoseScriptRefusesTheUnitWaits
  )
  {
    using Factory = Begins<moho::CFactoryBuildTask>;
    Factory::newUnit = mTarget.get();
    mBuilder->mUnitVarDat.mFireState = moho::FIRESTATE_HoldFire;
    gDeleted = 0;
    new Watched<Factory>(mDispatch.get(), &mBlueprint, nullptr, nullptr);
    EndsTheOrder(*mBuilder, "OnStartBuild");
    Hears(*mBuilder, "OnFailedToBuild");
    Hears(*mTarget, "OnFailedToBeBuilt");

    mStage.UserFrame();

    EXPECT_EQ(mEnded, 1);
    ASSERT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
    EXPECT_EQ(gHeard, (std::vector<std::string>{"OnFailedToBuild", "OnFailedToBeBuilt"}));
    EXPECT_EQ(mTarget->mUnitVarDat.mFireState, moho::FIRESTATE_HoldFire);
    EXPECT_TRUE(BuilderIs(moho::UNITSTATE_Building));
    EXPECT_EQ(mBuilder->GetFocusEntity(), nullptr);
    EXPECT_EQ(Wait(), 9);
    for (int frame = 1; frame < 9; ++frame) {
      mStage.UserFrame();
    }
    EXPECT_EQ(mDispatch->calls, 0);
    mStage.UserFrame();
    EXPECT_EQ(mDispatch->calls, 1);
  }

  TEST_F(
    EndedOrder,
    AFactoryThatIsNotRefusedBuildsInTheSameStep
  )
  {
    auto* const factory = new moho::CFactoryBuildTask(mDispatch.get(), &mBlueprint, nullptr, nullptr);

    EXPECT_EQ(factory->BeginBuild(*mTarget), 0);

    EXPECT_EQ(factory->mTaskState, moho::TASKSTATE_Waiting);
    EXPECT_TRUE(BuilderIs(moho::UNITSTATE_Building));
    EXPECT_EQ(mBuilder->GetFocusEntity(), mTarget.get());
  }

  /**
   * A script on the way to a builder's new unit, and whose it is; `seed` when the unit grows into the wanted one.
   */
  struct BeginScript
  {
    const char* name;
    bool ofTheNewUnit;
    bool seed;
  };

  class EndedBegin : public EndedOrder, public ::testing::WithParamInterface<BeginScript>
  {};

  TEST_P(
    EndedBegin,
    AMobileBuilderLeavesTheDeletedTaskAlone
  )
  {
    using Builder = Begins<moho::CUnitMobileBuildTask>;
    Builder::newUnit = mTarget.get();
    if (GetParam().seed) {
      mBlueprint.General.SeedUnit.name = "seed";
    }
    gDeleted = 0;
    new Watched<Builder>(
      mDispatch.get(),
      &mBlueprint,
      moho::math::Vector3f::Zero(),
      moho::math::Quaternionf{1.0f, 0.0f, 0.0f, 0.0f},
      moho::math::Vector3f::Zero()
    );
    EndsTheOrder(GetParam().ofTheNewUnit ? *mTarget : *mBuilder, GetParam().name);

    mStage.UserFrame();

    EXPECT_EQ(mEnded, 1);
    ASSERT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
    EXPECT_FALSE(mTarget->IsUnitState(moho::UNITSTATE_NoReclaim));
    EXPECT_EQ(mBuilder->GetFocusEntity(), nullptr);
    EXPECT_EQ(Wait(), 1);
  }

  INSTANTIATE_TEST_SUITE_P(
    Scripts,
    EndedBegin,
    ::testing::Values(
      BeginScript{"OnSeedUnitBuilt", true, true},
      BeginScript{"OnAssignedFocusEntity", false, false},
      BeginScript{"OnStartBuild", false, false}
    ),
    [](const ::testing::TestParamInfo<BeginScript>& info) {
      return std::string(info.param.name);
    }
  );

  class EndedUpgrade : public EndedOrder, public ::testing::WithParamInterface<const char*>
  {};

  TEST_P(
    EndedUpgrade,
    LeavesTheDeletedTaskAlone
  )
  {
    using Upgrade = Begins<moho::CUnitUpgradeTask>;
    Upgrade::newUnit = mTarget.get();
    mTarget->DestroyQueuedFlag = 1; // the order's end destroys it, which needs a game
    gDeleted = 0;
    new Watched<Upgrade>(mDispatch.get(), &mBlueprint);
    EndsTheOrder(*mBuilder, GetParam());

    mStage.UserFrame();

    EXPECT_EQ(mEnded, 1);
    ASSERT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
    EXPECT_EQ(mBuilder->GetFocusEntity(), nullptr);
    EXPECT_FALSE(BuilderIs(moho::UNITSTATE_Upgrading));
    EXPECT_EQ(Wait(), 9);
  }

  INSTANTIATE_TEST_SUITE_P(
    Scripts,
    EndedUpgrade,
    ::testing::Values("OnAssignedFocusEntity", "OnStartBuild"),
    [](const ::testing::TestParamInfo<const char*>& info) {
      return std::string(info.param);
    }
  );

  /**
   * The launch still sends the unit off: it left the carrier whatever became of its order.
   */
  TEST_F(
    EndedOrder,
    AScriptEndsTheOrderAsARefuelledUnitLeavesItsCarrier
  )
  {
    mTarget->AiTransport = new moho::CAiTransportImpl(mTarget.get());
    mBuilder->mUnitVarDat.mUnitStates = 1ull << moho::UNITSTATE_Attached;
    mBuilder->mUnitVarDat.mFuelRatio = 1.0f;
    mBuilder->mVarDat.mHealth = mBuilder->mVarDat.mMaxHealth;
    gDeleted = 0;
    auto* const refuel = new Watched<moho::CUnitRefuel>(
      mTarget.get(), static_cast<moho::IAiCommandDispatchImpl*>(static_cast<moho::CCommandTask*>(mDispatch.get()))
    );
    refuel->mIsCarrier = true;
    refuel->mTaskState = moho::TASKSTATE_Waiting;
    EndsTheOrder(*mBuilder, "OnRemoveFromStorage");

    mStage.UserFrame();

    EXPECT_EQ(mEnded, 1);
    ASSERT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
    EXPECT_EQ(Wait(), 1);
  }

  /**
   * Its memory goes back while its constructor still runs; AddressSanitizer sees what is written after that.
   */
  TEST_F(
    EndedOrder,
    AScriptEndsTheOrderWhileItsRepairIsMade
  )
  {
    mTarget->mUnitVarDat.mUnitStates = 1ull << moho::UNITSTATE_Enhancing;
    EndsTheOrder(*mBuilder, "InheritWork");

    moho::CUnitRepairTask::Allocate(mDispatch.get(), mTarget.get(), false);

    EXPECT_EQ(mEnded, 1);
    EXPECT_EQ(mDispatch->mOwnerThread->mTaskTop, mDispatch.get());
  }

  /**
   * Who asks for the walk: the order's task itself, or the dispatcher in its name, as a ferry's task does it.
   */
  class EndedWalk : public EndedOrder, public ::testing::WithParamInterface<bool>
  {
  protected:
    EndedWalk()
    {
      mBlueprint.AI.NeedUnpack = 1; // it packs up before it walks, so its weapons let go of their targets
      mBuilder->mUnitVarDat.mUnitStates = 1ull << moho::UNITSTATE_Immobile;
      mBuilder->AiNavigator = mNavigator = new StillNavigator;
      mAttacker->mUnit = mBuilder.get();
      mAttacker->mReportingState = static_cast<moho::EAiAttackerEvent>(moho::CAiAttackerImpl::State::AAS_CanTarget);
      mAttacker->AddListener(&mWeapon);
      mBuilder->AiAttacker = mAttacker;
    }

    StillNavigator* mNavigator = nullptr;
    moho::CAiAttackerImpl* mAttacker = new moho::CAiAttackerImpl;
    EndsWithItsTarget mWeapon;
  };

  TEST_P(
    EndedWalk,
    IsToldToTheTaskThatAsked
  )
  {
    gDeleted = 0;
    new Watched<BuildTask>(mDispatch.get());
    bool goesOn = true;
    BuildTask::step = [&](BuildTask& task) {
      moho::CCommandTask* const asks = GetParam() ? static_cast<moho::CCommandTask*>(&task) : mDispatch.get();
      goesOn = moho::NewMoveTask(moho::SNavGoal{}, asks, 0, nullptr, 0);
    };

    mStage.UserFrame();

    EXPECT_FALSE(goesOn);
    EXPECT_EQ(mEnded, 1);
    EXPECT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
    EXPECT_EQ(mNavigator->goals, 1);
    EXPECT_EQ(mDispatch->mOwnerThread->mTaskTop, mDispatch.get());
  }

  INSTANTIATE_TEST_SUITE_P(Askers, EndedWalk, ::testing::Bool(), [](const ::testing::TestParamInfo<bool>& info) {
    return std::string(info.param ? "TheTask" : "TheDispatcher");
  });

  TEST_F(
    EndedOrder,
    AWalkGoesOnWhereNothingEndsTheOrder
  )
  {
    EXPECT_TRUE(moho::NewMoveTask(moho::SNavGoal{}, mDispatch.get(), 0, nullptr, 0)) << "no navigator, no walk";
    EXPECT_EQ(mDispatch->mOwnerThread->mTaskTop, mDispatch.get());
    mBuilder->AiNavigator = new StillNavigator;
    EXPECT_TRUE(moho::NewMoveTask(moho::SNavGoal{}, mDispatch.get(), 0, nullptr, 0));
    EXPECT_NE(dynamic_cast<moho::CUnitMoveTask*>(mDispatch->mOwnerThread->mTaskTop), nullptr);
  }

  TEST_F(
    EndedOrder,
    AScriptEndsTheRepairAsItsArmIsRaised
  )
  {
    mBuilder->AiBuilder = new moho::CAiBuilderImpl(mBuilder.get());
    gDeleted = 0;
    auto* const repair = new Watched<moho::CUnitRepairTask>(mDispatch.get(), mTarget.get(), false);
    repair->mInPosition = true;
    repair->mTaskState = moho::TASKSTATE_Waiting;
    EndsTheOrder(*mBuilder, "OnPrepareArmToBuild");

    mStage.UserFrame();

    EXPECT_EQ(mEnded, 1);
    ASSERT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
    EXPECT_FALSE(BuilderIs(moho::UNITSTATE_Repairing));
  }

  /**
   * The formation's script runs before the patrol's task is made, and can have ended the patrol by then.
   */
  TEST_F(
    EndedOrder,
    APatrolWhoseOrderIsGoneIsNotStarted
  )
  {
    const moho::SNavGoal goal{};

    moho::CUnitPatrolTask::Create(mDispatch.get(), &goal, true);
    moho::CUnitPatrolTask::CreateWithFormation(mDispatch.get(), &goal, nullptr);

    EXPECT_EQ(mDispatch->mOwnerThread->mTaskTop, mDispatch.get());
    EXPECT_FALSE(BuilderIs(moho::UNITSTATE_Patrolling));
  }

  /**
   * A task that another one asked for, as a guard asks for a repair, and the script its end runs.
   */
  struct AskedTask
  {
    const char* name;
    const char* script;
    void (*make)(moho::CCommandTask& asks, moho::RUnitBlueprint& blueprint, moho::Unit& other);
  };

  class EndedAsker : public EndedOrder, public ::testing::WithParamInterface<AskedTask>
  {};

  TEST_P(
    EndedAsker,
    IsLeftAloneByTheTaskItAskedFor
  )
  {
    mTarget->DestroyQueuedFlag = 1;
    auto* const asks = new Watched<BuildTask>(mDispatch.get());
    GetParam().make(*asks, mBlueprint, *mTarget);
    ASSERT_NE(mDispatch->mOwnerThread->mTaskTop, asks);
    asks->mLinkResult = static_cast<moho::EAiResult>(7);
    EndsTheOrder(*mBuilder, GetParam().script);
    gDeleted = 0;

    mDispatch->TaskInterruptSubtasks();

    EXPECT_GE(mEnded, 1);
    ASSERT_EQ(gDeleted, 1);
    EXPECT_TRUE(FreedMemoryIsUntouched());
    EXPECT_EQ(mDispatch->mOwnerThread->mTaskTop, mDispatch.get());
  }

  INSTANTIATE_TEST_SUITE_P(
    Tasks,
    EndedAsker,
    ::testing::Values(
      AskedTask{
        "Repair",
        "ClearWork",
        [](moho::CCommandTask& asks, moho::RUnitBlueprint&, moho::Unit& other) {
          moho::CUnitRepairTask::Allocate(&asks, &other, false);
        }
      },
      AskedTask{
        "MobileBuild",
        "OnFailedToBuild",
        [](moho::CCommandTask& asks, moho::RUnitBlueprint& blueprint, moho::Unit&) {
          new moho::CUnitMobileBuildTask(
            &asks,
            &blueprint,
            moho::math::Vector3f::Zero(),
            moho::math::Quaternionf{1.0f, 0.0f, 0.0f, 0.0f},
            moho::math::Vector3f::Zero()
          );
        }
      },
      AskedTask{
        "FactoryBuild",
        "OnFailedToBuild",
        [](moho::CCommandTask& asks, moho::RUnitBlueprint& blueprint, moho::Unit& other) {
          (void)(new moho::CFactoryBuildTask(&asks, &blueprint, nullptr, nullptr))->BeginBuild(other);
        }
      },
      AskedTask{
        "Upgrade",
        "OnFailedToBuild",
        [](moho::CCommandTask& asks, moho::RUnitBlueprint& blueprint, moho::Unit& other) {
          (void)(new moho::CUnitUpgradeTask(&asks, &blueprint))->BeginBuild(other);
        }
      },
      AskedTask{
        "LoadUnits",
        "OnStopTransportLoading",
        [](moho::CCommandTask& asks, moho::RUnitBlueprint&, moho::Unit&) {
          new moho::CUnitLoadUnits(&asks, moho::EntitySetTemplate<moho::Unit>{});
        }
      },
      AskedTask{
        "CallTransport",
        "OnStopTransportBeamUp",
        [](moho::CCommandTask& asks, moho::RUnitBlueprint&, moho::Unit& other) {
          new moho::CUnitCallTransport(&asks, &other);
          asks.mUnit->mUnitVarDat.mUnitStates |= 1ull << moho::UNITSTATE_Teleporting;
        }
      },
      AskedTask{
        "CallLandTransport",
        "OnStopTransportBeamUp",
        [](moho::CCommandTask& asks, moho::RUnitBlueprint&, moho::Unit& other) {
          new moho::CUnitCallLandTransport(&asks, &other);
          asks.mUnit->mUnitVarDat.mUnitStates |= 1ull << moho::UNITSTATE_Teleporting;
        }
      }
    ),
    [](const ::testing::TestParamInfo<AskedTask>& info) {
      return std::string(info.param.name);
    }
  );

  /**
   * A script task's own scripts: its file and its class. As above, AddressSanitizer sees what is written late.
   */
  struct TaskScript
  {
    const char* name;
    std::string source;
  };

  class EndedScript : public EndedOrder, public ::testing::WithParamInterface<TaskScript>
  {};

  TEST_P(
    EndedScript,
    EndsTheOrderWhileItsTaskIsMade
  )
  {
    lua_State* const L = mState.GetCState();
    lua_register(L, "EndOrder", &EndOrder);
    ASSERT_EQ(luaL_loadbuffer(L, GetParam().source.data(), GetParam().source.size(), "=test"), 0);
    ASSERT_EQ(LuaCallProtected(L, 0, 0), 0);
    LuaPlus::LuaObject args;
    args.AssignNewTable(&mState, 0, 1);

    moho::CUnitScriptTask::Create(
      static_cast<moho::IAiCommandDispatchImpl*>(static_cast<moho::CCommandTask*>(mDispatch.get())), &args
    );

    EXPECT_EQ(mEnded, 1);
    EXPECT_EQ(mDispatch->mOwnerThread->mTaskTop, mDispatch.get());
  }

  INSTANTIATE_TEST_SUITE_P(
    Scripts,
    EndedScript,
    ::testing::Values(
      TaskScript{"File", "function import() EndOrder() return { ScriptTask = {} } end"},
      TaskScript{
        "Class",
        "local class = setmetatable({}, { __call = function() EndOrder() return {} end })\n"
        "function import() return { ScriptTask = class } end"
      }
    ),
    [](const ::testing::TestParamInfo<TaskScript>& info) {
      return std::string(info.param.name);
    }
  );

  TEST_F(
    EndedOrder,
    AWatchPassesTheNewsOn
  )
  {
    bool destroyed = false;
    {
      BuildTask task(mDispatch.get());
      task.mDestroyFlag = &destroyed;
      {
        const moho::CTaskDestroyWatch watch(task);
        EXPECT_FALSE(moho::IsTaskDestroyed(watch.Flag()));
      }
      EXPECT_EQ(task.mDestroyFlag, &destroyed);
    }
    EXPECT_TRUE(destroyed);

    destroyed = false;
    auto* const task = new BuildTask(mDispatch.get());
    task->mDestroyFlag = &destroyed;
    {
      const moho::CTaskDestroyWatch watch(*task);
      mDispatch->TaskInterruptSubtasks();
      EXPECT_TRUE(moho::IsTaskDestroyed(watch.Flag()));
      EXPECT_FALSE(destroyed);
    }
    EXPECT_TRUE(destroyed);
  }
} // namespace
