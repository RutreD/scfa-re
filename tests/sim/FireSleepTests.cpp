// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The sleep of a weapon's fire task (sim_FireSleep, src/moho/unit/tasks/CFireWeaponTask.cpp): the fire clock, the
// parked tasks and the places of the threads are the same at every step as with the task run every step.

#include "scfa/core/reflection/Reflection.h"

#include <array>
#include <cstdint>
#include <memory>
#include <random>
#include <vector>

#include <gtest/gtest.h>

#include "LoneUnit.h"
#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "moho/unit/tasks/CFireWeaponTask.h"

/**
 * A saved game may hold a weapon in the middle of its wait: its thread has the steps, its own clock the last one. The
 * 32-bit game, which begins no such wait, reads the same steps and keeps them when a new target ends the wait.
 */
TEST(
  FireSleep,
  AWaitFromASavedGameCountsOnEveryArchitecture
)
{
  moho::CTaskStage stage;
  auto* const task = new moho::CFireWeaponTask(nullptr); // its thread takes it along
  (void)moho::CTask::CreateTaskThread(task, &stage, false);
  ASSERT_NE(task->mOwnerThread, nullptr);
  task->mFireClock = 1;
  task->mOwnerThread->SetPendingFrames(7);
  EXPECT_EQ(task->FireClock(), 7);
  task->RunNextStep();
  EXPECT_EQ(task->mFireClock, 7);
  EXPECT_EQ(task->mOwnerThread->mPendingFrames, 0);
  EXPECT_EQ(task->FireClock(), 7);
}

#if SCFA_ARCH_64BIT

namespace
{
  using scfa::tests::LoneUnit;

  constexpr std::size_t kWeapons = 6;

  /**
   * What each weapon's task is after a step: its clock, whether it is parked, and its place among the others.
   */
  struct SeenTask
  {
    std::int32_t mClock;
    bool mParked;
    std::size_t mPlace;
    bool operator==(const SeenTask&) const = default;
  };

  struct FireWorld
  {
    FireWorld()
    {
      mUnit->mUnitVarDat.mFireState = 1; // holds its fire: a target alone gives the tasks no work
      for (std::unique_ptr<moho::UnitWeapon>& weapon : mWeapons) {
        weapon = std::make_unique<moho::UnitWeapon>();
        weapon->mUnit = mUnit.get();
        weapon->mWeaponBlueprint = &mBlueprint;
        weapon->mEnabled = 1u;
        weapon->mFireWeaponTask = new moho::CFireWeaponTask(weapon.get());
        (void)moho::CTask::CreateTaskThread(weapon->mFireWeaponTask, &mStage, false);
        LuaPlus::LuaObject script;
        script.AssignNewTable(&mState, 0, 1);
        weapon->SetLuaObject(script);
      }
    }

    ~FireWorld()
    {
      mStage.Teardown();
      for (std::unique_ptr<moho::UnitWeapon>& weapon : mWeapons) {
        weapon.reset(); // before the script state its object lives in
      }
    }

    void Switch(
      moho::UnitWeapon& weapon,
      const bool enabled
    )
    {
      lua_State* const L = mState.GetCState();
      lua_settop(L, 0);
      weapon.mLuaObj.PushStack(L);
      lua_pushboolean(L, enabled ? 1 : 0);
      moho::cfunc_UnitWeaponSetEnabledL(&mState);
      lua_settop(L, 0);
    }

    [[nodiscard]] SeenTask See(
      const std::size_t index
    ) const
    {
      const moho::CFireWeaponTask& task = *mWeapons[index]->mFireWeaponTask;
      std::size_t place = 0;
      for (const std::unique_ptr<moho::UnitWeapon>& other : mWeapons) {
        place += other->mFireWeaponTask->mOwnerThread->mOrderKey < task.mOwnerThread->mOrderKey ? 1u : 0u;
      }
      return {task.FireClock(), task.mOwnerThread->mStaged, place};
    }

    LuaPlus::LuaState mState{LuaPlus::LuaState::LIB_BASE};
    moho::RUnitBlueprintWeapon mBlueprint{};
    std::unique_ptr<moho::Unit> mUnit = LoneUnit();
    moho::CTaskStage mStage;
    std::array<std::unique_ptr<moho::UnitWeapon>, kWeapons> mWeapons;
  };

  /**
   * A few hundred steps of shots, switches and new targets; `asleep` counts the tasks out of the walk.
   */
  std::vector<SeenTask> Play(
    const bool sleep,
    const unsigned seed,
    std::size_t& asleep
  )
  {
    moho::sim_FireSleep = sleep;
    FireWorld world;
    std::mt19937 random(seed);
    std::vector<SeenTask> seen;
    for (int step = 0; step < 400; ++step) {
      for (std::unique_ptr<moho::UnitWeapon>& weapon : world.mWeapons) {
        const unsigned what = random() % 24u;
        const unsigned clock = random() % 12u;
        moho::CFireWeaponTask& task = *weapon->mFireWeaponTask;
        if (what == 0u) {
          world.Switch(*weapon, false);
        } else if (what == 1u) {
          world.Switch(*weapon, true);
        } else if (what == 2u) { // what a new target or its loss does
          weapon->mTarget.targetType = weapon->mTarget.targetType == moho::EAiTargetType::AITARGET_None
            ? moho::EAiTargetType::AITARGET_Ground
            : moho::EAiTargetType::AITARGET_None;
          task.RunNextStep();
        } else if (
          what < 6u && task.FireClock() == 0 && weapon->mTarget.targetType != moho::EAiTargetType::AITARGET_None
        ) {
          task.mFireClock = static_cast<std::int32_t>(clock); // a shot
        }
      }
      world.mStage.UserFrame();
      for (std::size_t i = 0; i < kWeapons; ++i) {
        seen.push_back(world.See(i));
        asleep += world.mWeapons[i]->mFireWeaponTask->mOwnerThread->mAsleep ? 1u : 0u;
      }
    }
    moho::sim_FireSleep = true;
    return seen;
  }
} // namespace

TEST(
  FireSleep,
  ClocksAndPlacesAreThoseOfTheFullWalk
)
{
  for (unsigned seed = 1; seed <= 40; ++seed) {
    SCOPED_TRACE(seed);
    std::size_t asleep = 0;
    std::size_t none = 0;
    const std::vector<SeenTask> slept = Play(true, seed, asleep);
    const std::vector<SeenTask> walked = Play(false, seed, none);
    ASSERT_TRUE(slept == walked);
    EXPECT_GT(asleep, slept.size() / 4u) << "most tasks have nothing to do";
    EXPECT_EQ(none, 0u);
  }
}

/**
 * The step at which a wait ends, seen on one weapon: the clock reads the same whether the task waits or counts.
 */
TEST(
  FireSleep,
  AWaitForTheNextShotKeepsTheClock
)
{
  FireWorld world;
  moho::CFireWeaponTask& task = *world.mWeapons[0]->mFireWeaponTask;
  world.mWeapons[0]->mTarget.targetType = moho::EAiTargetType::AITARGET_Ground;
  world.mStage.UserFrame();
  EXPECT_FALSE(task.mOwnerThread->mAsleep) << "it looks at its target every step";
  task.mFireClock = 5;
  for (const std::int32_t left : {4, 3, 2, 1, 0}) {
    world.mStage.UserFrame();
    EXPECT_EQ(task.FireClock(), left);
    EXPECT_EQ(task.mOwnerThread->mAsleep, left > 0) << "the step that takes the last frame runs it";
  }
}

#endif
