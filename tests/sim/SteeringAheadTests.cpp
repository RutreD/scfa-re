// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Paths and looks for collisions worked out on sim workers while the navigators run (sim_SteeringAhead,
// src/moho/ai/SteeringAhead.cpp): a crowd driven with it and one driven without it stay the same, bit for bit, whatever
// the navigators do in between.

#include "scfa/core/reflection/Reflection.h"

#if SCFA_ARCH_64BIT

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

#include <gtest/gtest.h>

#include "moho/ai/CAiSteeringImpl.h"
#include "moho/ai/SteeringAhead.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/CSimConVarInstanceBase.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "HeldWorkers.h"
#include "LoneUnit.h"

namespace
{
  using moho::math::Vector3f;
  using scfa::tests::LoneUnit;
  using scfa::tests::SimStorage;

  constexpr int kUnits = 64;
  constexpr float kFrom = 24.0f; // a field of 36 by 36, so that most ways cross others

  /**
   * A land unit with its motion and steering; the steering's task runs in `stage`.
   */
  struct SteeredUnit
  {
    SteeredUnit(
      moho::Sim& sim,
      moho::CTaskStage& stage,
      moho::RUnitBlueprint& blueprint,
      const int index,
      const Vector3f& position
    )
      : unit(LoneUnit())
      , steering(unit.get(), &motion, moho::LAYER_Land)
    {
      unit->id_ = static_cast<moho::EntId>(index + 1);
      unit->SimulationRef = &sim;
      unit->mVarDat.mLayerMask = moho::LAYER_Land;
      unit->mInfoCache.mFormationTopSpeed = blueprint.Physics.MaxSpeed;
      unit->GetAttributes().turnMult = 1.0f;
      unit->BluePrint = &blueprint;
      unit->mVarDat.mCurTransform.orient_ = {1.0f, 0.0f, 0.0f, 0.0f};
      motion.mUnit = unit.get();
      unit->UnitMotion = &motion;
      unit->AiSteering = &steering;
      moho::CTask::CreateTaskThread(static_cast<moho::CTask*>(&steering), &stage, false);
      unit->mSpatialGrid = &sim.mOGrid->mEntityOccupationManager;
      Place(position, Vector3f::Zero());
    }

    ~SteeredUnit()
    {
      unit->SetCollisionShapeNone();
      unit->AiSteering = nullptr;
      unit->UnitMotion = nullptr;
      unit->SimulationRef = nullptr;
    }

    void Place(
      const Vector3f& position,
      const Vector3f& velocity
    )
    {
      unit->SetCollisionShapeNone(); // out of the grid
      unit->mVarDat.mLastTransform.pos_ = position - velocity;
      unit->mVarDat.mCurTransform.pos_ = position;
      motion.mVelocity = velocity;
      if (velocity.x != 0.0f || velocity.z != 0.0f) {
        const float half = std::atan2(velocity.x, velocity.z) * 0.5f;
        unit->mVarDat.mCurTransform.orient_ = {std::cos(half), 0.0f, std::sin(half), 0.0f};
      }
      unit->SetCollisionSphereShape(Vector3f::Zero(), 1.0f);
    }

    std::unique_ptr<moho::Unit> unit;
    moho::CUnitMotion motion;
    moho::CAiSteeringImpl steering;
  };

  /**
   * A crowd with its own sim.
   */
  struct World
  {
    explicit World(
      moho::RUnitBlueprint& blueprint
    )
    {
      new (&mSim->mCoordEntities) decltype(mSim->mCoordEntities)();
      new (&mSim->mDirtyOrder) decltype(mSim->mDirtyOrder)();
      new (&mSim->mSimVars) decltype(mSim->mSimVars)();
      mSim->mMapData = &mMap;
      mSim->mRngState = &mRandom;
      mSim->mCurTick = 100u;
      mGrid = std::make_unique<moho::COGrid>(mSim);
      mSim->mOGrid = mGrid.get();
      for (int i = 0; i < kUnits; ++i) {
        const Vector3f at{kFrom + static_cast<float>(i % 8) * 4.5f, 0.0f, kFrom + static_cast<float>(i / 8) * 4.5f};
        mUnits.push_back(std::make_unique<SteeredUnit>(*mSim, mStage, blueprint, i, at));
      }
    }

    ~World()
    {
      mStage.Teardown();
      mUnits.clear();
      for (moho::CSimConVarInstanceBase* const simVar : mSim->mSimVars) {
        delete simVar;
      }
      using SimVars = decltype(mSim->mSimVars);
      mSim->mSimVars.~SimVars();
    }

    /**
     * One step: `navigators`, `between`, the steerings, and every unit goes on to the node its steering has come to.
     */
    template <class TNavigators, class TBetween>
    void Step(
      const bool ahead,
      const TNavigators& navigators,
      const TBetween& between
    )
    {
      moho::sim_SteeringAhead = ahead;
      {
        moho::SteeringAheadStage work(&mStage, mSim);
        navigators(*this);
        work.Ready();
        between(*this);
        mStage.UserFrame();
      }
      for (const auto& unit : mUnits) {
        const moho::CAiPathSpline* const path = unit->steering.mPath;
        const moho::CPathPoint* const node = path != nullptr ? path->TryGetNode(path->mCurrentNodeIndex) : nullptr;
        const Vector3f from = unit->unit->GetPosition();
        unit->Place(node != nullptr ? node->mPosition : from, node != nullptr ? node->mPosition - from : Vector3f{});
      }
      ++mSim->mCurTick;
    }

    std::unique_ptr<SimStorage> mSimStorage = std::make_unique<SimStorage>();
    moho::Sim* mSim = reinterpret_cast<moho::Sim*>(mSimStorage->bytes);
    moho::STIMap mMap{129u, 129u};
    moho::CRandomStream mRandom{1u};
    std::unique_ptr<moho::COGrid> mGrid;
    moho::CTaskStage mStage;
    std::vector<std::unique_ptr<SteeredUnit>> mUnits;
  };

  [[nodiscard]] bool SameBits(
    const Vector3f& a,
    const Vector3f& b
  )
  {
    return std::memcmp(&a, &b, sizeof(a)) == 0;
  }

  /**
   * The first unit whose steering is not the same in both worlds, or -1.
   */
  [[nodiscard]] int FirstOther(
    const World& a,
    const World& b
  )
  {
    for (int i = 0; i < kUnits; ++i) {
      const moho::CAiSteeringImpl& one = a.mUnits[i]->steering;
      const moho::CAiSteeringImpl& two = b.mUnits[i]->steering;
      const moho::Unit* const inWayA = one.mCollisionInfo.mUnit.GetObjectPtr();
      const moho::Unit* const inWayB = two.mCollisionInfo.mUnit.GetObjectPtr();
      const bool same = SameBits(a.mUnits[i]->unit->GetPosition(), b.mUnits[i]->unit->GetPosition()) &&
        (one.mPath == nullptr) == (two.mPath == nullptr) && SameBits(one.mDestination, two.mDestination) &&
        one.mNeedsWaypointRefresh == two.mNeedsWaypointRefresh &&
        one.mCurrentWaypointIndex == two.mCurrentWaypointIndex &&
        one.mCollisionInfo.mCollisionType == two.mCollisionInfo.mCollisionType &&
        one.mCollisionInfo.mTickGate == two.mCollisionInfo.mTickGate &&
        SameBits(one.mCollisionInfo.mPos, two.mCollisionInfo.mPos) && (inWayA == nullptr) == (inWayB == nullptr) &&
        (inWayA == nullptr || inWayA->id_ == inWayB->id_);
      if (!same) {
        return i;
      }
      if (one.mPath != nullptr) {
        const moho::CAiPathSpline& pathA = *one.mPath;
        const moho::CAiPathSpline& pathB = *two.mPath;
        if (
          pathA.mNodeCount != pathB.mNodeCount || pathA.mCurrentNodeIndex != pathB.mCurrentNodeIndex ||
          pathA.mPathType != pathB.mPathType || pathA.nodes.size() != pathB.nodes.size() ||
          std::memcmp(pathA.nodes.begin(), pathB.nodes.begin(), pathA.nodes.size() * sizeof(moho::CPathPoint)) != 0
        ) {
          return i;
        }
      }
    }
    return -1;
  }

  /**
   * The same numbers for both worlds.
   */
  struct Dice
  {
    std::uint32_t mState;

    [[nodiscard]] int Roll(
      const int sides
    )
    {
      mState = mState * 1664525u + 1013904223u;
      return static_cast<int>((mState >> 12u) % static_cast<std::uint32_t>(sides));
    }
  };

  void SendSomewhere(
    SteeredUnit& unit,
    Dice& dice
  )
  {
    const float x = kFrom + static_cast<float>(dice.Roll(360)) * 0.1f;
    const float z = kFrom + static_cast<float>(dice.Roll(360)) * 0.1f;
    const Vector3f point{x, 0.0f, z};
    unit.steering.UseTopSpeed(dice.Roll(2) != 0);
    unit.steering.CalcAtTopSpeed2(dice.Roll(2) != 0);
    unit.steering.SetWaypoints(&point, 1);
  }

  class SteeringAhead : public ::testing::Test
  {
  protected:
    SteeringAhead()
    {
      moho::sim_Workers = 3;
      moho::sim_SteeringAheadMin = 1;
      mBlueprint.Physics.MotionType = moho::RULEUMT_Land;
      mBlueprint.Physics.MaxSpeed = 4.0f;
      mBlueprint.Physics.MaxAcceleration = 3.0f;
      mBlueprint.Physics.MaxBrake = 3.0f;
      mBlueprint.Physics.MaxSteerForce = 10.0f;
      mBlueprint.Physics.TurnRate = 90.0f;
      mBlueprint.Physics.TurnRadius = 2.0f;
      mBlueprint.mSizeX = mBlueprint.mSizeY = mBlueprint.mSizeZ = 1.0f;
      mAhead = std::make_unique<World>(mBlueprint);
      mPlain = std::make_unique<World>(mBlueprint);
    }

    ~SteeringAhead() override
    {
      moho::CSimJobStream::Get().Close();
      mAhead.reset();
      mPlain.reset();
      moho::sim_SteeringAhead = true;
      moho::sim_SteeringAheadCheck = false;
      moho::sim_SteeringAheadMin = mUsualMin;
      moho::sim_Workers = 0;
    }

    /**
     * Steps both worlds with the same dice; every second time the workers get ahead of the navigators.
     */
    template <class TNavigators, class TBetween>
    [[nodiscard]] bool Same(
      const int steps,
      const std::uint32_t seed,
      const TNavigators& navigators,
      const TBetween& between
    )
    {
      for (int step = 0; step < steps; ++step) {
        const std::uint32_t state = seed + static_cast<std::uint32_t>(step) * 7919u;
        for (World* const world : {mAhead.get(), mPlain.get()}) {
          Dice dice{state};
          const auto meanwhile = [&](World& at) {
            navigators(at, dice);
            if (world == mAhead.get() && moho::sim_Workers > 1 && step % 2 == 0) {
              scfa::tests::WaitForTheWorkers();
            }
          };
          world->Step(world == mAhead.get(), meanwhile, [&](World& at) {
            between(at, dice);
          });
        }
        mContacts += static_cast<std::size_t>(std::ranges::count_if(mAhead->mUnits, [](const auto& unit) {
          return unit->steering.mCollisionInfo.mCollisionType != moho::COLLISIONTYPE_None;
        }));
        if (const int other = FirstOther(*mAhead, *mPlain); other >= 0) {
          ADD_FAILURE() << "unit " << other << " in step " << step;
          return false;
        }
      }
      return true;
    }

    template <class TNavigators>
    [[nodiscard]] bool Same(
      const int steps,
      const std::uint32_t seed,
      const TNavigators& navigators
    )
    {
      return Same(steps, seed, navigators, [](World&, Dice&) {});
    }

    std::size_t mContacts = 0u; // records of a predicted collision after each step
    int mUsualMin = moho::sim_SteeringAheadMin;
    moho::RUnitBlueprint mBlueprint{nullptr, moho::RResId{}};
    std::unique_ptr<World> mAhead;
    std::unique_ptr<World> mPlain;
  };
} // namespace

TEST_F(
  SteeringAhead,
  ACrowdGoesItsWaysAsWithoutIt
)
{
  const moho::SSteeringAheadCounts before = moho::STEER_AheadCounts();
  EXPECT_TRUE(Same(400, 11u, [](World& world, Dice& dice) {
    for (const auto& unit : world.mUnits) {
      if (dice.Roll(12) == 0) {
        SendSomewhere(*unit, dice);
      }
    }
  }));
  const moho::SSteeringAheadCounts& after = moho::STEER_AheadCounts();
  EXPECT_GT(after.mPathsTaken, before.mPathsTaken + 100u);
  EXPECT_GT(after.mLooksTaken, before.mLooksTaken + 100u);
  EXPECT_GT(after.mLooksAgain, before.mLooksAgain) << "a neighbour's turn came out otherwise";
  EXPECT_GT(after.mPairsAgain, before.mPairsAgain) << "a record had changed by then";
  EXPECT_GT(mContacts, 2000u) << "they get in each other's way";
}

/**
 * Stops, orders taken back and given anew, and units that go to sleep and wake again.
 */
TEST_F(
  SteeringAhead,
  NavigatorsMayStopAndSendThemMeanwhile
)
{
  EXPECT_TRUE(Same(400, 23u, [](World& world, Dice& dice) {
    for (const auto& unit : world.mUnits) {
      switch (dice.Roll(40)) {
      case 0:
        unit->steering.Stop();
        break;
      case 1:
        unit->steering.SetWaypoints(nullptr, 0);
        break;
      case 2:
        SendSomewhere(*unit, dice);
        unit->steering.Stop();
        break;
      case 3:
        SendSomewhere(*unit, dice);
        SendSomewhere(*unit, dice);
        break;
      case 4:
        SendSomewhere(*unit, dice);
        unit->steering.UseTopSpeed(dice.Roll(2) != 0);
        break;
      case 5:
        unit->steering.SetCol(moho::COLLISIONTYPE_5, unit->unit->GetPosition());
        break;
      case 6:
      case 7:
      case 8:
        SendSomewhere(*unit, dice);
        break;
      default:
        break;
      }
    }
  }));
}

TEST_F(
  SteeringAhead,
  PushedHeldAndStunnedUnitsAmongThem
)
{
  EXPECT_TRUE(Same(300, 31u, [](World& world, Dice& dice) {
    for (const auto& unit : world.mUnits) {
      if (dice.Roll(10) == 0) {
        SendSomewhere(*unit, dice);
      }
    }
    moho::STEER_BeforeOther(); // what follows the workers have read
    for (const auto& unit : world.mUnits) {
      unit->motion.mIsBeingPushed = dice.Roll(30) == 0 ? 1 : 0;
      unit->unit->mUnitVarDat.mStunTicks = dice.Roll(30) == 0 ? 1 : 0;
    }
  }));
}

TEST_F(
  SteeringAhead,
  TheCheckComparesEverythingTaken
)
{
  moho::sim_SteeringAheadCheck = true;
  const moho::SSteeringAheadCounts before = moho::STEER_AheadCounts();
  EXPECT_TRUE(Same(200, 47u, [](World& world, Dice& dice) {
    for (const auto& unit : world.mUnits) {
      if (dice.Roll(12) == 0) {
        SendSomewhere(*unit, dice);
      }
    }
  }));
  const moho::SSteeringAheadCounts& after = moho::STEER_AheadCounts();
  EXPECT_EQ(
    after.mChecked - before.mChecked, after.mPathsTaken - before.mPathsTaken + after.mLooksTaken - before.mLooksTaken
  );
  EXPECT_GT(after.mChecked, before.mChecked);
  EXPECT_EQ(after.mDifferences, before.mDifferences);
}

TEST_F(
  SteeringAhead,
  WithFewerThanTwoWorkersNothingIsDoneAhead
)
{
  for (const int workers : {0, 1}) {
    SCOPED_TRACE(workers);
    moho::CSimJobStream::Get().Close();
    moho::sim_Workers = workers;
    const std::uint64_t before = moho::STEER_AheadCounts().mStages;
    EXPECT_TRUE(Same(40, 5u, [](World& world, Dice& dice) {
      for (const auto& unit : world.mUnits) {
        if (dice.Roll(12) == 0) {
          SendSomewhere(*unit, dice);
        }
      }
    }));
    EXPECT_EQ(moho::STEER_AheadCounts().mStages, before);
  }
}

/**
 * A unit that turns up in other cells while the work goes on or between the turns.
 */
TEST_F(
  SteeringAhead,
  AUnitMovedMeanwhileIsSeen
)
{
  const auto move = [](World& world, Dice& dice) {
    const Vector3f to{kFrom + static_cast<float>(dice.Roll(36)), 0.0f, kFrom + static_cast<float>(dice.Roll(36))};
    world.mUnits[static_cast<std::size_t>(dice.Roll(kUnits))]->Place(to, Vector3f::Zero());
  };
  const auto send = [](World& world, Dice& dice) {
    for (const auto& unit : world.mUnits) {
      if (dice.Roll(8) == 0) {
        SendSomewhere(*unit, dice);
      }
    }
  };
  EXPECT_TRUE(Same(200, 61u, send, move));
  EXPECT_TRUE(Same(200, 67u, [&](World& world, Dice& dice) {
    send(world, dice);
    moho::STEER_BeforeOther(); // workers may read the unit's shape and place
    move(world, dice);
  }));
}

/**
 * A turn that was foreseen and does not come leaves its unit's path as it was.
 */
TEST_F(
  SteeringAhead,
  ATurnMayNotCome
)
{
  const auto send = [](World& world, Dice& dice) {
    for (const auto& unit : world.mUnits) {
      if (dice.Roll(8) == 0) {
        SendSomewhere(*unit, dice);
      }
    }
  };
  EXPECT_TRUE(Same(300, 71u, send, [](World& world, Dice& dice) {
    for (const auto& unit : world.mUnits) {
      if (dice.Roll(6) == 0) {
        static_cast<moho::CTask&>(unit->steering).mOwnerThread->SetPendingFrames(3);
      }
    }
  }));
}

/**
 * A steering that goes away ends the work ahead of its stage before anything of it is gone.
 */
TEST_F(
  SteeringAhead,
  AUnitMayGoMeanwhile
)
{
  const auto send = [](World& world, Dice& dice) {
    for (const auto& unit : world.mUnits) {
      SendSomewhere(*unit, dice);
    }
  };
  ASSERT_TRUE(Same(4, 3u, send));
  moho::sim_SteeringAhead = true;
  World& world = *mAhead;
  auto passing =
    std::make_unique<SteeredUnit>(*world.mSim, world.mStage, mBlueprint, 100, Vector3f{60.0f, 0.0f, 60.0f});
  moho::SteeringAheadStage work(&world.mStage, world.mSim);
  EXPECT_EQ(moho::steering_ahead::gPhase, moho::steering_ahead::EPhase::Navigators);
  moho::STEER_BeforeChange(passing->steering); // the workers are through, and the work ahead still counts
  EXPECT_EQ(moho::steering_ahead::gPhase, moho::steering_ahead::EPhase::Navigators);
  passing.reset();
  EXPECT_EQ(moho::steering_ahead::gPhase, moho::steering_ahead::EPhase::None);
  work.Ready();
  EXPECT_EQ(moho::steering_ahead::gPhase, moho::steering_ahead::EPhase::Walk) << "all of it once more";
  world.mStage.UserFrame();
}

#endif
