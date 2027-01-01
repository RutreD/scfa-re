// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The sleep of an idle steering task (sim_SteeringSleep, src/moho/ai/CAiSteeringImpl.cpp) on real units without a game:
// everything that can end the idle state keeps the task from sleeping, and everything that writes it wakes the task.
// The same for the task that hands a unit its orders (sim_DispatchSleep, src/moho/ai/IAiCommandDispatchImpl.cpp).

#include "scfa/core/reflection/Reflection.h"

#if SCFA_ARCH_64BIT

#include <functional>
#include <memory>
#include <new>

#include <gtest/gtest.h>

#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/ai/CAiSteeringImpl.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/CSimConVarInstanceBase.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "LoneUnit.h"

namespace
{
  using moho::math::Vector3f;
  using scfa::tests::LoneUnit;
  using scfa::tests::SimStorage;

  /**
   * A land unit with its motion and steering; the steering's task runs in `stage`.
   */
  struct SteeredUnit
  {
    SteeredUnit(
      moho::Sim& sim,
      moho::CTaskStage& stage,
      moho::RUnitBlueprint& blueprint,
      const Vector3f& position
    )
      : unit(LoneUnit())
      , steering(unit.get(), &motion, moho::LAYER_Land)
    {
      unit->SimulationRef = &sim;
      unit->BluePrint = &blueprint;
      unit->mVarDat.mCurTransform.pos_ = position;
      unit->mVarDat.mLastTransform.pos_ = position;
      motion.mUnit = unit.get();
      unit->UnitMotion = &motion;
      unit->AiSteering = &steering;
      moho::CTask::CreateTaskThread(static_cast<moho::CTask*>(&steering), &stage, false);
      if (sim.mOGrid != nullptr) {
        unit->mSpatialGrid = &sim.mOGrid->mEntityOccupationManager;
        unit->SetCollisionSphereShape(Vector3f::Zero(), 1.0f);
      }
    }

    ~SteeredUnit()
    {
      unit->SetCollisionShapeNone();
      unit->AiSteering = nullptr;
      unit->UnitMotion = nullptr;
      unit->SimulationRef = nullptr;
    }

    std::unique_ptr<moho::Unit> unit;
    moho::CUnitMotion motion;
    moho::CAiSteeringImpl steering;
  };

  class SteeringSleep : public ::testing::Test
  {
  protected:
    SteeringSleep()
    {
      new (&mSim->mCoordEntities) decltype(mSim->mCoordEntities)();
#if SCFA_ARCH_64BIT
      new (&mSim->mDirtyOrder) decltype(mSim->mDirtyOrder)();
#endif
      new (&mSim->mSimVars) decltype(mSim->mSimVars)();
      mSim->mMapData = &mMap;
      mSim->mRngState = &mRandom;
      mGrid = std::make_unique<moho::COGrid>(mSim);
      mSim->mOGrid = mGrid.get();
      mBlueprint.Physics.MotionType = moho::RULEUMT_Land;
      mBlueprint.Physics.MaxSpeed = 1.0f;
      mBlueprint.mSizeX = mBlueprint.mSizeY = mBlueprint.mSizeZ = 1.0f;
      mUnit = std::make_unique<SteeredUnit>(*mSim, mStage, mBlueprint, Vector3f{16.0f, 0.0f, 16.0f});
    }

    ~SteeringSleep() override
    {
      moho::sim_TaskSleepCheck = false;
      mStage.Teardown();
      mMover.reset();
      mUnit.reset();
      for (moho::CSimConVarInstanceBase* const simVar : mSim->mSimVars) {
        delete simVar;
      }
      using SimVars = decltype(mSim->mSimVars);
      mSim->mSimVars.~SimVars();
    }

    [[nodiscard]] moho::CTaskThread& Thread() const
    {
      return *mUnit->steering.mOwnerThread;
    }

    /**
     * `write` must bring the sleeping task back.
     */
    void ExpectWake(
      const char* const what,
      const std::function<void()>& write
    )
    {
      SCOPED_TRACE(what);
      mStage.UserFrame();
      ASSERT_TRUE(Thread().mAsleep) << "a unit with nowhere to go sleeps";
      write();
      EXPECT_TRUE(!Thread().mAsleep || Thread().mRejoin);
    }

    /**
     * With `write` made behind the wakes' back, the check of sim_TaskSleepCheck must see that there is work.
     */
    void ExpectInput(
      const char* const what,
      const std::function<void()>& write
    )
    {
      SCOPED_TRACE(what);
      moho::sim_TaskSleepCheck = true;
      mStage.UserFrame();
      ASSERT_TRUE(Thread().mCheckAsleep) << "a unit with nowhere to go would sleep";
      moho::sim_TaskSleepCheck = false; // a run that uses the input up may ask to sleep again: not as a check
      write();
      mUnit->steering.Execute();
      EXPECT_FALSE(Thread().mCheckAsleep);
    }

    std::unique_ptr<SimStorage> mSimStorage = std::make_unique<SimStorage>();
    moho::Sim* mSim = reinterpret_cast<moho::Sim*>(mSimStorage->bytes);
    moho::STIMap mMap{33u, 33u};
    moho::CRandomStream mRandom{1u};
    moho::RUnitBlueprint mBlueprint{nullptr, moho::RResId{}};
    std::unique_ptr<moho::COGrid> mGrid;
    moho::CTaskStage mStage;
    std::unique_ptr<SteeredUnit> mUnit;
    std::unique_ptr<SteeredUnit> mMover;
  };
} // namespace

// Each write is made without its wake. The sync log and ren_Steering also keep a task awake; both are for debugging.
TEST_F(
  SteeringSleep,
  EveryInputIsWork
)
{
  moho::Unit& unit = *mUnit->unit;
  moho::CAiSteeringImpl& steering = mUnit->steering;

  ExpectInput("a waypoint left", [&] {
    steering.mWaypointCount = 1;
  });
  steering.mWaypointCount = 0;
  ExpectInput("a path", [&] {
    steering.mPath = new moho::CAiPathSpline();
  });
  steering.Stop();
  ExpectInput("a waypoint refresh", [&] {
    steering.mNeedsWaypointRefresh = 1;
  });
  steering.mNeedsWaypointRefresh = 0;
  ExpectInput("a pause to end", [&] {
    steering.mPausedForStateTransition = 1;
  });
  steering.mPausedForStateTransition = 0;
  ExpectInput("a predicted collision", [&] {
    steering.mCollisionInfo.mCollisionType = moho::COLLISIONTYPE_1;
    steering.mCollisionInfo.mTickGate = 1000;
  });
  moho::ResetCollisionInfo(steering.mCollisionInfo);
  ExpectInput("a push", [&] {
    mUnit->motion.mIsBeingPushed = true;
  });
  mUnit->motion.mIsBeingPushed = false;
  ExpectInput("the immobile state", [&] {
    unit.mUnitVarDat.mUnitStates |= 1ull << moho::UNITSTATE_Immobile;
  });
  unit.mUnitVarDat.mUnitStates = 0;
  steering.mPausedForStateTransition = 0;
  ExpectInput("a stun", [&] {
    unit.mUnitVarDat.mStunTicks = 10;
  });
}

/**
 * A flying unit aims at its last waypoint for as long as it has one; with none left it sleeps, whatever a land unit
 * would have to do.
 */
TEST_F(
  SteeringSleep,
  AFlyingUnitSleepsOnlyWithoutWaypoints
)
{
  moho::CAiSteeringImpl& steering = mUnit->steering;
  steering.mMovementLayer = moho::LAYER_Air;
  steering.mUnitMotion = nullptr;
  steering.mWaypointCount = 1;
  steering.mCurrentWaypointIndex = 1;
  steering.mWaypoints[0] = mUnit->unit->GetPosition();
  mStage.UserFrame();
  EXPECT_FALSE(Thread().mAsleep);

  steering.SetWaypoints(nullptr, 0);
  mStage.UserFrame();
  EXPECT_TRUE(Thread().mAsleep);
}

TEST_F(
  SteeringSleep,
  EngineWritesWakeIt
)
{
  moho::CAiSteeringImpl& steering = mUnit->steering;
  const Vector3f here = mUnit->unit->GetPosition();
  ExpectWake("waypoints", [&] {
    steering.SetWaypoints(&here, 1);
  });
  steering.SetWaypoints(nullptr, 0);
  steering.Stop();
  ExpectWake("a collision response", [&] {
    steering.SetCol(moho::COLLISIONTYPE_5, here);
  });
  moho::ResetCollisionInfo(steering.mCollisionInfo);
  ExpectWake("a push along the ground", [&] {
    mUnit->motion.AddImpulse(Vector3f{1.0f, 0.0f, 0.0f}, false);
  });
  mUnit->motion.mIsBeingPushed = false;
  ExpectWake("a push into the air", [&] {
    mUnit->motion.AddImpulse(Vector3f{0.0f, 1.0f, 0.0f}, true);
  });
}

/**
 * Another unit's path crosses the standing one: the prediction goes into the standing unit's record.
 */
TEST_F(
  SteeringSleep,
  APredictedCollisionWakesTheUnitInTheWay
)
{
  mMover = std::make_unique<SteeredUnit>(*mSim, mStage, mBlueprint, Vector3f{14.0f, 0.0f, 16.0f});
  mUnit->unit->GuardedUnitRef.Set(mMover->unit.get()); // a unit gives way to the one it guards

  ExpectWake("a predicted collision", [&] {
    auto* const path = new moho::CAiPathSpline();
    moho::CPathPoint point{};
    point.mPosition = mUnit->unit->GetPosition();
    path->nodes.PushBack(point);
    path->mNodeCount = 1;
    mMover->steering.mPath = path;
    mMover->steering.CheckCollisions();
  });
  EXPECT_EQ(mUnit->steering.mCollisionInfo.mCollisionType, moho::COLLISIONTYPE_1);
  EXPECT_EQ(mUnit->steering.mCollisionInfo.mUnit.GetObjectPtr(), mMover->unit.get());
}

TEST_F(
  SteeringSleep,
  ScriptWritesWakeIt
)
{
  LuaPlus::LuaState state{LuaPlus::LuaState::LIB_BASE};
  lua_State* const L = state.GetCState();
  moho::Unit& unit = *mUnit->unit;
  LuaPlus::LuaObject script;
  script.AssignNewTable(&state, 0, 1);
  unit.SetLuaObject(script);

  const auto call = [&](int (*const function)(LuaPlus::LuaState*), const std::function<void()>& pushArguments) {
    lua_settop(L, 0);
    unit.mLuaObj.PushStack(L);
    pushArguments();
    function(&state);
    lua_settop(L, 0);
  };
  const auto settle = [&] {
    unit.mUnitVarDat.mUnitStates = 0;
    unit.mUnitVarDat.mStunTicks = 0;
    mUnit->steering.mPausedForStateTransition = 0;
  };

  ExpectWake("SetImmobile", [&] {
    call(&moho::cfunc_UnitSetImmobileL, [&] {
      lua_pushboolean(L, 1);
    });
  });
  EXPECT_TRUE(unit.IsUnitState(moho::UNITSTATE_Immobile));
  settle();
  ExpectWake("SetStunned", [&] {
    call(&moho::cfunc_UnitSetStunnedL, [&] {
      lua_pushnumber(L, 1.0f);
    });
  });
  EXPECT_EQ(unit.mUnitVarDat.mStunTicks, 10);
  settle();
  ExpectWake("SetUnitState", [&] {
    call(&moho::cfunc_UnitSetUnitStateL, [&] {
      lua_pushstring(L, "Immobile");
      lua_pushboolean(L, 1);
    });
  });
  EXPECT_TRUE(unit.IsUnitState(moho::UNITSTATE_Immobile));

  mStage.Teardown();
  mUnit.reset(); // before the script state its object lives in
}

/**
 * A unit without orders: the task that hands them out leaves the walk, and only a queued order brings it back. The
 * order here is an empty slot, which the task looks at and leaves.
 */
TEST(
  OrderDispatchSleep,
  AQueuedOrderWakesIt
)
{
  const auto storage = std::make_unique<SimStorage>();
  auto* const sim = reinterpret_cast<moho::Sim*>(storage->bytes);
  auto* const stage = new (&sim->mTaskStageB) moho::CTaskStage();
  const std::unique_ptr<moho::Unit> unit = LoneUnit();
  unit->SimulationRef = sim;
  moho::CUnitCommandQueue queue(unit.get());
  unit->CommandQueue = &queue;
  auto dispatch = std::make_unique<moho::IAiCommandDispatchImpl>(unit.get());
  unit->AiCommandDispatch = dispatch.get();
  const moho::CTaskThread* const thread = dispatch->mOwnerThread;
  ASSERT_NE(thread, nullptr);

  queue.MarkNeedsRefresh(); // tells the unit that its queue is empty
  stage->UserFrame();
  EXPECT_TRUE(thread->mAsleep) << "no order";
  queue.MarkNeedsRefresh();
  EXPECT_TRUE(thread->mAsleep && !thread->mRejoin) << "still no order";

  queue.mCommandVec.push_back(moho::WeakPtr<moho::CUnitCommand>());
  queue.MarkNeedsRefresh();
  EXPECT_TRUE(!thread->mAsleep || thread->mRejoin) << "an order";
  stage->UserFrame();
  EXPECT_FALSE(thread->mAsleep) << "the order is still there";

  queue.mCommandVec.clear();
  queue.MarkNeedsRefresh();
  moho::sim_TaskSleepCheck = true;
  stage->UserFrame();
  EXPECT_TRUE(thread->mCheckAsleep) << "it would sleep";
  queue.mCommandVec.push_back(moho::WeakPtr<moho::CUnitCommand>()); // behind the wake's back
  unit->NoteQueueChanged(true);
  stage->UserFrame();
  EXPECT_FALSE(thread->mCheckAsleep) << "the check found the order";
  moho::sim_TaskSleepCheck = false;

  queue.mCommandVec.clear();
  dispatch.reset();
  unit->AiCommandDispatch = nullptr;
  unit->CommandQueue = nullptr;
  unit->SimulationRef = nullptr;
  stage->Teardown();
  stage->~CTaskStage();
}

#endif
