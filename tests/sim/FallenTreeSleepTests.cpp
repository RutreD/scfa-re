// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The sleep of a broken tree that lies on the ground (sim_FallenTreeSleep, src/moho/entity/MotorFallDown.cpp) on real
// props without a game: the same trees as without it, everything that can move one wakes it, and the check mode finds
// each of those writes when it is made behind the wake's back.

#include "scfa/core/reflection/Reflection.h"

#if SCFA_ARCH_64BIT

#include <bit>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "LoneUnit.h"
#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/entity/CTextureScroller.h"
#include "moho/entity/MotorFallDown.h"
#include "moho/entity/Prop.h"
#include "moho/sim/CSimConVarBase.h"
#include "moho/sim/CSimConVarInstanceBase.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimStartupRegistrations.h"
#include "moho/task/CTaskThread.h"

namespace
{
  using scfa::tests::SimStorage;

  /**
   * A forest in a sim that is only its clock, its settings and the stage of the entities' ticks.
   */
  class Forest
  {
  public:
    explicit Forest(
      const std::size_t trees
    )
    {
      new (&mSim->mCoordEntities) decltype(mSim->mCoordEntities)();
      new (&mSim->mDirtyOrder) decltype(mSim->mDirtyOrder)();
      new (&mSim->mSimVars) decltype(mSim->mSimVars)();
      new (&mSim->mTaskStageA) moho::CTaskStage();
      for (std::size_t i = 0u; i < trees; ++i) {
        auto tree = std::make_unique<moho::Prop>(nullptr);
        tree->SimulationRef = mSim;
        moho::VTransform place{};
        place.pos_ = moho::math::Vector3f{8.0f * static_cast<float>(i + 1u), 2.0f, 8.0f};
        tree->mPendingTransform = place;
        tree->AdvanceCoords();
        tree->AdvanceCoords();
        moho::CTask::CreateTaskThread(static_cast<moho::CTask*>(tree.get()), &mSim->mTaskStageA, false);
        Plant(*tree);
        mTrees.push_back(std::move(tree));
      }
      Step();
    }

    ~Forest()
    {
      mSim->mTaskStageA.Teardown();
      mTrees.clear();
      for (moho::CSimConVarInstanceBase* const simVar : mSim->mSimVars) {
        delete simVar;
      }
      using SimVars = decltype(mSim->mSimVars);
      mSim->mSimVars.~SimVars();
      mSim->mTaskStageA.~CTaskStage();
    }

    static void Plant(
      moho::Entity& tree
    )
    {
      fa::auto_ptr<moho::Motor> motor(new moho::MotorFallDown());
      tree.SetMotor(motor);
    }

    /**
     * What a game's step does with the trees: their ticks, and then the places that changed.
     */
    void Step(
      const int steps = 1
    )
    {
      for (int i = 0; i < steps; ++i) {
        ++mSim->mCurTick;
        mSim->mTaskStageA.UserFrame();
        for (const std::unique_ptr<moho::Prop>& tree : mTrees) {
          if (!tree->ListIsSingleton()) {
            tree->AdvanceCoords();
            tree->SettleUnsynced();
          }
        }
      }
    }

    [[nodiscard]] moho::Prop& Tree(
      const std::size_t at = 0u
    ) const
    {
      return *mTrees[at];
    }

    [[nodiscard]] moho::MotorFallDown& Motor(
      const std::size_t at = 0u
    ) const
    {
      return static_cast<moho::MotorFallDown&>(*Tree(at).mMotor);
    }

    [[nodiscard]] moho::CTaskThread& Thread(
      const std::size_t at = 0u
    ) const
    {
      return *static_cast<moho::CTask&>(Tree(at)).mOwnerThread;
    }

    [[nodiscard]] bool Asleep(
      const std::size_t at = 0u
    ) const
    {
      return Thread(at).mAsleep;
    }

    /**
     * Broken, and as long in the step loop as a fall takes.
     */
    void Fell(
      const std::size_t at = 0u
    )
    {
      moho::MotorFallDown& motor = Motor(at);
      motor.mFallDirectionRadians = 0.7f;
      motor.mFallDepth = 0.05f;
      motor.mBreakOnWhack = true;
      Step(60);
    }

    void Set(
      const char* const value
    )
    {
      std::vector<std::string> arguments{"tree_AccelFactor", value};
      moho::gSimConVar_tree_AccelFactor.Run(mSim, &arguments, nullptr, nullptr, nullptr);
    }

    /**
     * Every bit of the trees that a save holds and a tick writes.
     */
    [[nodiscard]] std::vector<std::uint32_t> State() const
    {
      std::vector<std::uint32_t> state;
      const auto put = [&](const moho::VTransform& transform) {
        for (const float value :
             {transform.orient_.w,
              transform.orient_.x,
              transform.orient_.y,
              transform.orient_.z,
              transform.pos_.x,
              transform.pos_.y,
              transform.pos_.z}) {
          state.push_back(std::bit_cast<std::uint32_t>(value));
        }
      };
      for (std::size_t i = 0u; i < mTrees.size(); ++i) {
        const moho::Prop& tree = *mTrees[i];
        put(tree.mVarDat.mCurTransform);
        put(tree.mVarDat.mLastTransform);
        put(tree.mPendingTransform);
        const auto& start = tree.mVarDat.mScrollBeatStart;
        const auto& end = tree.mVarDat.mScrollBeatEnd;
        for (const float value : {start.x, start.y, end.x, end.y}) {
          state.push_back(std::bit_cast<std::uint32_t>(value));
        }
        state.push_back(tree.LastTickProcessed());
        if (const auto* const motor = dynamic_cast<const moho::MotorFallDown*>(tree.mMotor); motor != nullptr) {
          state.push_back(std::bit_cast<std::uint32_t>(motor->mFallDirectionRadians));
          state.push_back(std::bit_cast<std::uint32_t>(motor->mFallAngleRadians));
          state.push_back(std::bit_cast<std::uint32_t>(motor->mFallDepth));
        }
      }
      return state;
    }

  private:
    std::unique_ptr<SimStorage> mStorage = std::make_unique<SimStorage>();

  public:
    moho::Sim* mSim = reinterpret_cast<moho::Sim*>(mStorage->bytes);

  private:
    std::vector<std::unique_ptr<moho::Prop>> mTrees;
  };

  /**
   * Sets a switch for one test.
   */
  class WithSwitch
  {
  public:
    WithSwitch(
      bool& which,
      const bool value
    )
      : mValue(which)
      , mBefore(which)
    {
      mValue = value;
    }
    ~WithSwitch()
    {
      mValue = mBefore;
    }
    WithSwitch(const WithSwitch&) = delete;
    WithSwitch& operator=(const WithSwitch&) = delete;

  private:
    bool& mValue;
    bool mBefore;
  };

  /**
   * A script hits a tree: Motor:Whack(nx, ny, nz, force, dobreak).
   */
  class Script
  {
  public:
    void Whack(
      moho::MotorFallDown& motor,
      const float force
    )
    {
      lua_State* const L = mState.GetCState();
      LuaPlus::LuaObject object;
      object.AssignNewTable(&mState, 0, 1);
      motor.SetLuaObject(object);
      lua_settop(L, 0);
      motor.mLuaObj.PushStack(L);
      for (const float value : {1.0f, 0.0f, 0.5f, force}) {
        lua_pushnumber(L, value);
      }
      lua_pushboolean(L, 1);
      moho::cfunc_MotorFallDownWhackL(&mState);
      lua_settop(L, 0);
      motor.mLuaObj = LuaPlus::LuaObject{}; // the forest outlives the script
      motor.cObject = LuaPlus::LuaObject{};
    }

  private:
    LuaPlus::LuaState mState{LuaPlus::LuaState::LIB_BASE};
  };

  struct Input
  {
    const char* mName;
    std::function<void(Forest&)> mWrite;  // as the game does it
    std::function<void(Forest&)> mBehind; // the same without what wakes the tree; null: there is no such way
  };

  /**
   * Everything that can give a fallen tree's tick something to do.
   */
  std::vector<Input> Inputs()
  {
    return {
      {"a warp",
       [](Forest& forest) {
      moho::VTransform place = forest.Tree().mVarDat.mCurTransform;
      place.pos_.x += 3.0f;
      forest.Tree().Warp(place);
    },
       [](Forest& forest) {
      forest.Tree().mPendingTransform.pos_.x += 3.0f;
      forest.Tree().AdvanceCoords();
    }},
      {"stood up",
       [](Forest& forest) {
      moho::VTransform place{};
      place.pos_ = forest.Tree().mVarDat.mCurTransform.pos_;
      forest.Tree().Warp(place);
    },
       [](Forest& forest) {
      moho::VTransform place{};
      place.pos_ = forest.Tree().mVarDat.mCurTransform.pos_;
      forest.Tree().mPendingTransform = place;
      forest.Tree().AdvanceCoords();
      forest.Tree().AdvanceCoords();
    }},
      {"stood up once the walk is over",
       [](Forest& forest) {
      moho::VTransform place{};
      place.pos_ = forest.Tree().mVarDat.mCurTransform.pos_;
      forest.Tree().SetPendingTransform(place, 1.0f);
    },
       [](Forest& forest) {
      forest.Tree().mPendingTransform.orient_ = moho::VTransform{}.orient_;
    }},
      {"a hit from below",
       [](Forest& forest) {
      Script script;
      script.Whack(forest.Motor(), -0.4f);
    },
       [](Forest& forest) {
      forest.Motor().mFallDepth -= 0.4f;
    }},
      {"a hit from above",
       [](Forest& forest) {
      Script script;
      script.Whack(forest.Motor(), 0.4f);
    },
       [](Forest& forest) {
      forest.Motor().mFallDepth += 0.4f;
    }},
      {"another motor",
       [](Forest& forest) {
      Forest::Plant(forest.Tree());
    },
       [](Forest& forest) {
      forest.Motor().mBreakOnWhack = false;
    }},
      {"trees that rise",
       [](Forest& forest) {
      forest.Set("-0.01");
    },
       nullptr},
      {"attached to another",
       [](Forest& forest) {
      moho::SEntAttachInfo info(&forest.Tree(1u), -2, -2, moho::VTransform{});
      ASSERT_TRUE(forest.Tree().AttachTo(info));
    },
       [](Forest& forest) {
      forest.Tree().mAttachInfo.TargetWeakLink().Set(&forest.Tree(1u));
    }},
      {"another attached to it",
       [](Forest& forest) {
      moho::SEntAttachInfo info(&forest.Tree(), -2, -2, moho::VTransform{});
      ASSERT_TRUE(forest.Tree(1u).AttachTo(info));
    },
       [](Forest& forest) {
      forest.Tree().mAttachedEntities.push_back(&forest.Tree(1u));
    }},
      {"a scroller",
       [](Forest& forest) {
      moho::SScroller scroller;
      scroller.mType = moho::SCROLLTYPE_Manual;
      scroller.mPingSpeed1 = 0.25f;
      scroller.mPongSpeed1 = 0.125f;
      forest.Tree().ChangeScroller(scroller);
    },
       nullptr},
      {"a shooter", [](Forest& forest) {
      forest.Tree().AddShooter(&forest.Tree(1u));
    }, [](Forest& forest) {
      (void)forest.Tree().mShooters.Add(&forest.Tree(1u));
    }},
    };
  }
} // namespace

TEST(
  FallenTreeSleep,
  OnlyATreeOnTheGroundSleeps
)
{
  Forest forest(3u);
  forest.Step(5);
  EXPECT_FALSE(forest.Asleep(0u)) << "a standing tree may sway";
  forest.Motor(0u).mFallDepth = 0.2f;
  forest.Step(5);
  EXPECT_FALSE(forest.Asleep(0u)) << "swaying";
  Forest::Plant(forest.Tree(0u));
  forest.Motor(0u).mBreakOnWhack = true;
  forest.Step(5);
  EXPECT_FALSE(forest.Asleep(0u)) << "broken, but still upright";
  forest.Fell(1u);
  EXPECT_TRUE(forest.Asleep(1u));
  EXPECT_FALSE(forest.Asleep(2u));
  EXPECT_GT(forest.Tree(1u).LastTickProcessed(), 0u);
  EXPECT_EQ(forest.Tree(1u).LastTickProcessed(), forest.Tree(2u).LastTickProcessed());

  const WithSwitch off(moho::sim_FallenTreeSleep, false);
  forest.Fell(2u);
  EXPECT_FALSE(forest.Asleep(2u));
}

TEST(
  FallenTreeSleep,
  NothingRestsWhereTheGroundDoesNotHoldIt
)
{
  Forest forest(1u);
  forest.Set("0");
  moho::MotorFallDown& motor = forest.Motor();
  motor.mBreakOnWhack = true;
  motor.mFallDepth = 0.2f; // falls at one speed, and is stopped at the ground
  forest.Step(40);
  EXPECT_FALSE(forest.Asleep()) << "only the pull of the next step stops it again";
}

/**
 * Each input wakes the tree, and the trees stay those of a run without the sleep, step by step.
 */
TEST(
  FallenTreeSleep,
  EveryInputWakesIt
)
{
  for (const Input& input : Inputs()) {
    SCOPED_TRACE(input.mName);
    std::vector<std::vector<std::uint32_t>> states[2];
    for (const bool sleeps : {false, true}) {
      const WithSwitch on(moho::sim_FallenTreeSleep, sleeps);
      Forest forest(3u);
      forest.Fell(0u);
      forest.Fell(2u);
      ASSERT_EQ(forest.Asleep(), sleeps);
      input.mWrite(forest);
      EXPECT_TRUE(!forest.Asleep() || forest.Thread().mRejoin);
      for (int i = 0; i < 80; ++i) {
        states[sleeps ? 1 : 0].push_back(forest.State());
        forest.Step();
      }
    }
    EXPECT_EQ(states[0], states[1]);
  }
}

/**
 * The same writes without their wakes: the check must see each. It must say nothing of those that are made right.
 */
TEST(
  FallenTreeSleep,
  TheCheckFindsAMissedWake
)
{
  const WithSwitch check(moho::sim_TaskSleepCheck, true);
  for (const Input& input : Inputs()) {
    SCOPED_TRACE(input.mName);
    for (const bool behind : {false, true}) {
      const std::function<void(Forest&)>& write = behind ? input.mBehind : input.mWrite;
      if (!write) {
        continue;
      }
      const std::uint32_t first = moho::TREE_MissedWakes();
      Forest forest(3u);
      forest.Fell();
      ASSERT_FALSE(forest.Asleep());
      ASSERT_TRUE(forest.Thread().mCheckAsleep);
      forest.Step(3);
      const std::uint32_t before = moho::TREE_MissedWakes();
      EXPECT_EQ(before, first) << "a tree that is left alone";
      write(forest);
      forest.Step();
      EXPECT_EQ(moho::TREE_MissedWakes() - before, behind ? 1u : 0u);
      forest.Tree().mAttachInfo.TargetWeakLink().Set(nullptr);
      forest.Tree().mAttachedEntities.clear();
    }
  }
}

/**
 * The tick that a save writes, whoever wakes the tree and wherever the walk is.
 */
TEST(
  FallenTreeSleep,
  ItsLastTickGoesOnWhileItSleeps
)
{
  Forest forest(2u);
  forest.Fell(0u);
  ASSERT_TRUE(forest.Asleep());
  const auto now = [&] {
    return forest.mSim->mCurTick;
  };
  EXPECT_EQ(forest.Tree().LastTickProcessed(), now());
  forest.Step(7);
  EXPECT_EQ(forest.Tree().LastTickProcessed(), now());
  ++forest.mSim->mCurTick; // a step begins: no tree has had its tick
  EXPECT_EQ(forest.Tree().LastTickProcessed() + 1u, now());
  --forest.mSim->mCurTick;

  forest.mSim->mTaskStageA.FlushSleepers(); // as a save does
  EXPECT_FALSE(forest.Asleep());
  EXPECT_EQ(forest.Tree().LastTickProcessed(), now());
  forest.Step();
  EXPECT_TRUE(forest.Asleep());
  EXPECT_EQ(forest.Tree().LastTickProcessed(), now());
  forest.Tree().WakeIfAsleep();
  EXPECT_EQ(forest.Tree().mLastTickProcessed, now());
  forest.Step();
  EXPECT_EQ(forest.Tree().LastTickProcessed(), now());
}

/**
 * Two trees, and a task between them that asks both in the middle of the walk.
 */
TEST(
  FallenTreeSleep,
  ItsLastTickInsideAWalk
)
{
  struct Asks : moho::CTask
  {
    Asks()
      : CTask(nullptr, false)
    {}

    int Execute() override
    {
      mSeen = {mForest->Tree(0u).LastTickProcessed(), mForest->Tree(1u).LastTickProcessed()};
      if (mWakes) {
        mForest->Tree(0u).WakeIfAsleep();
        mForest->Tree(1u).WakeIfAsleep();
        mSeen.push_back(mForest->Tree(0u).mLastTickProcessed);
        mSeen.push_back(mForest->Tree(1u).mLastTickProcessed);
      }
      return 1;
    }
    Forest* mForest = nullptr;
    bool mWakes = false;
    std::vector<std::uint32_t> mSeen;
  };

  Forest forest(2u);
  Asks task;
  task.mForest = &forest;
  moho::CTask::CreateTaskThread(&task, &forest.mSim->mTaskStageA, false);
  forest.Plant(forest.Tree(1u));
  forest.Tree(1u).mOwnerThread->Stage(); // behind the task in the walk
  forest.Tree(1u).mOwnerThread->Unstage();
  forest.Fell(0u);
  forest.Fell(1u);
  ASSERT_TRUE(forest.Asleep(0u) && forest.Asleep(1u));

  for (const bool wakes : {false, true}) {
    task.mWakes = wakes;
    forest.Step();
    const std::uint32_t now = forest.mSim->mCurTick;
    std::vector<std::uint32_t> expected{now, now - 1u};
    if (wakes) {
      expected = {now, now - 1u, now, now - 1u};
    }
    EXPECT_EQ(task.mSeen, expected);
    EXPECT_EQ(forest.Tree(1u).LastTickProcessed(), now);
  }
  forest.mSim->mTaskStageA.Teardown();
}

/**
 * A tree that is gone leaves the sleepers with its task.
 */
TEST(
  FallenTreeSleep,
  ATreeCanDieAsleep
)
{
  Forest forest(3u);
  forest.Fell(0u);
  forest.Fell(1u);
  forest.Fell(2u);
  const auto storage = std::make_unique<SimStorage>();
  {
    auto tree = std::make_unique<moho::Prop>(nullptr);
    tree->SimulationRef = forest.mSim;
    moho::CTask::CreateTaskThread(static_cast<moho::CTask*>(tree.get()), &forest.mSim->mTaskStageA, false);
    Forest::Plant(*tree);
    auto& motor = static_cast<moho::MotorFallDown&>(*tree->mMotor);
    motor.mBreakOnWhack = true;
    motor.mFallAngleRadians = 1.5707964f;
    for (int i = 0; i < 10 && !tree->mOwnerThread->mAsleep; ++i) {
      forest.Step();
      if (!tree->ListIsSingleton()) {
        tree->AdvanceCoords();
        tree->SettleUnsynced();
      }
    }
    ASSERT_TRUE(tree->mOwnerThread->mAsleep);
    EXPECT_EQ(forest.mSim->mTaskStageA.mSleepers.size(), 4u);
  }
  EXPECT_EQ(forest.mSim->mTaskStageA.mSleepers.size(), 3u);
  forest.Step(3);
  EXPECT_TRUE(forest.Asleep(0u) && forest.Asleep(1u) && forest.Asleep(2u));
}

#endif
