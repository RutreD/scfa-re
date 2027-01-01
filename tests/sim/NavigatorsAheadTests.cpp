// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Questions of the navigators' turns answered on sim workers while the armies tick (sim_NavigatorsAhead,
// src/moho/ai/NavigatorsAhead.cpp): a crowd on its ways with it and one without it stay the same, and whatever
// changes something that an answer was read from ends the answers.

#include "scfa/core/reflection/Reflection.h"

#if SCFA_ARCH_64BIT

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "lua/LuaObject.h"
#include "lua/LuaRuntimeTypes.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiPathFinder.h"
#include "moho/ai/CAiPathNavigator.h"
#include "moho/ai/NavigatorsAhead.h"
#include "moho/ai/SteeringAhead.h"
#include "moho/path/PathAhead.h"
#include "moho/path/PathTables.h"
#include "moho/path/SNavGoal.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/script/CScriptObject.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CPlatoon.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/CSimConVarInstanceBase.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimSharedField.h"
#include "moho/sim/SRuleFootprintsBlueprint.h"
#include "moho/task/CLuaTask.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/UnitTickStamps.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitPrivate.h"
#include "moho/unit/core/UnitWeapon.h"
#include "HeldWorkers.h"
#include "LoneUnit.h"

namespace moho
{
  void SimSerializerSaveThunk(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);
} // namespace moho

namespace
{
  using moho::math::Vector3f;
  using moho::navigators_ahead::gHold;

  constexpr int kMapCells = 128;
  constexpr int kArmies = 3;
  constexpr int kUnits = 72;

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

    [[nodiscard]] moho::SOCellPos Cell()
    {
      const int x = 20 + Roll(50);
      const int z = 20 + Roll(50);
      return {static_cast<std::int16_t>(x), static_cast<std::int16_t>(z)};
    }
  };

  struct NavigatorDelete
  {
    void operator()(
      moho::CAiPathNavigator* const navigator
    ) const
    {
      SCFA_NONVIRTUAL_DESTROY(delete navigator);
    }
  };

  /**
   * A unit with its path navigator, which walks its paths cell by cell.
   */
  class Strider
  {
  public:
    Strider(
      moho::Sim& sim,
      moho::CArmyImpl& army,
      moho::RUnitBlueprint& blueprint,
      const moho::SOCellPos cell,
      const int number
    )
      : mUnit(scfa::tests::LoneUnit())
    {
      mUnit->id_ = static_cast<moho::EntId>(number);
      mUnit->SimulationRef = &sim;
      mUnit->BluePrint = &blueprint;
      mUnit->ArmyRef = &army;
      mUnit->mVarDat.mLayerMask = moho::LAYER_Land;
      mMotion.mUnit = mUnit.get();
      mUnit->UnitMotion = &mMotion;
      mUnit->mSpatialGrid = &sim.mOGrid->mEntityOccupationManager;
      mUnit->SetCollisionSphereShape(Vector3f::Zero(), 1.0f);
      StandAt(cell);
      StandAt(cell);
      NewNavigator();
    }

    void NewNavigator()
    {
      mNavigator.reset();
      mNavigator.reset(new moho::CAiPathNavigator(mUnit.get()));
    }

    ~Strider()
    {
      mNavigator.reset();
      mUnit->SetCollisionShapeNone();
      mUnit->UnitMotion = nullptr;
      mUnit->ArmyRef = nullptr;
      mUnit->SimulationRef = nullptr;
    }

    void StandAt(
      const moho::SOCellPos cell
    )
    {
      // As before a script that moves it, and as AdvanceCoords does.
      moho::PATH_AheadBarrier(moho::EPathAheadWrite::LuaCall);
      moho::UNIT_NoteSeenInput(*mUnit);
      mUnit->mVarDat.mLastTransform.pos_ = mUnit->mVarDat.mCurTransform.pos_;
      mUnit->mVarDat.mCurTransform.pos_ = {static_cast<float>(cell.x) + 0.5f, 0.0f, static_cast<float>(cell.z) + 0.5f};
      mUnit->UpdateCollision();
    }

    void GoTo(
      const moho::SOCellPos goal
    )
    {
      mNavigator->ResetPathState();
      mNavigator->ConfigureGoal(moho::SAiNavigatorGoal(goal), true);
      mNavigator->SetCurrentPosition(mUnit->GetPosition());
      mNavigator->BeginThinking();
    }

    void Think()
    {
      if (mNavigator->mState != moho::AIPATHNAVSTATE_Idle && mNavigator->mState != moho::AIPATHNAVSTATE_Failed) {
        mNavigator->UpdateCurrentPosition(mUnit->GetPosition());
      }
    }

    /**
     * One cell nearer to its target, when no unit stands there.
     */
    void Move(
      moho::COGrid& grid
    )
    {
      moho::SOCellPos cell = mNavigator->mCurrentPos;
      const auto sign = [](const int value) {
        return (value > 0) - (value < 0);
      };
      cell.x = static_cast<std::int16_t>(cell.x + sign(mNavigator->mTargetPos.x - cell.x));
      cell.z = static_cast<std::int16_t>(cell.z + sign(mNavigator->mTargetPos.z - cell.z));
      const bool walks = mNavigator->mState == moho::AIPATHNAVSTATE_HasPath;
      StandAt(walks && !moho::COGrid::UnitIsBlocked(cell, grid, mUnit.get(), 1) ? cell : mNavigator->mCurrentPos);
    }

    [[nodiscard]] std::string Line() const
    {
      const Vector3f& at = mUnit->GetPosition();
      std::string line = "at " + std::to_string(at.x) + ',' + std::to_string(at.z) + " state " +
        std::to_string(mNavigator->mState) + " to " + std::to_string(mNavigator->mTargetPos.x) + ',' +
        std::to_string(mNavigator->mTargetPos.z) + " waits " + std::to_string(mNavigator->mPathRetryDelayFrames) +
        " stuck " + std::to_string(mNavigator->mNoProgressTickCount) + " path";
      for (const moho::SOCellPos* cell = mNavigator->mPath.start; cell != mNavigator->mPath.finish; ++cell) {
        line += ' ' + std::to_string(cell->x) + ',' + std::to_string(cell->z);
      }
      return line;
    }

    std::unique_ptr<moho::Unit> mUnit;
    std::unique_ptr<moho::CAiPathNavigator, NavigatorDelete> mNavigator;

  private:
    moho::CUnitMotion mMotion;
  };

  /**
   * Three armies with path queues and a crowd on one map.
   */
  class World
  {
  public:
    World()
    {
      new (&mSim->mSimVars) decltype(mSim->mSimVars)();
      new (&mSim->mArmiesList) decltype(mSim->mArmiesList)();
      new (&mSim->mCoordEntities) decltype(mSim->mCoordEntities)();
      new (&mSim->mDirtyOrder) decltype(mSim->mDirtyOrder)();
      new (&mSim->mDeletionQueue) decltype(mSim->mDeletionQueue)();
      mSim->mMapData = &mMap;
      mSim->mRngState = &mRandom;
      mSim->mContext.Reset();
      mSim->mCurTick = 200u;
      mGrid = std::make_unique<moho::COGrid>(mSim);
      mSim->mOGrid = mGrid.get();

      moho::SNamedFootprint footprint;
      footprint.mSizeX = footprint.mSizeZ = 1u;
      footprint.mOccupancyCaps = moho::EOccupancyCaps::OC_LAND;
      footprint.mMaxSlope = 1.0f;
      footprint.mIndex = 0;
      mFootprints.mFootprints.push_back(footprint);
      mTables = std::make_unique<moho::PathTables>(mFootprints, mGrid.get(), kMapCells, kMapCells);
      mSim->mPathTables = mTables.get();

      mBlueprint.mFootprint = mBlueprint.mAltFootprint = mFootprints.mFootprints.front();
      mBlueprint.Physics.ResolvedFootprint = &mFootprints.mFootprints.front();
      mBlueprint.Physics.MotionType = moho::RULEUMT_Land;
      mBlueprint.Physics.MaxSpeed = 1.0f;
      mBlueprint.mSizeX = mBlueprint.mSizeY = mBlueprint.mSizeZ = 1.0f;

      for (int i = 0; i < kArmies; ++i) {
        mArmies.push_back(std::make_unique<moho::CArmyImpl>());
        moho::CArmyImpl& army = *mArmies.back();
        army.Simulation = mSim;
        army.PathCapacityLand = army.PathCapacitySea = army.PathCapacityBoth = 2000;
        army.PathFinder = new moho::PathQueue(mTables.get());
        mSim->mArmiesList.push_back(&army);
      }
      Dice dice{5u};
      for (int i = 0; i < 12; ++i) {
        const moho::SOCellPos at = dice.Cell();
        Wall({at.x, at.z, at.x + 1 + dice.Roll(4), at.z + 1 + dice.Roll(4)});
      }
      for (int i = 0; i < kUnits; ++i) {
        mStriders.push_back(NewStrider(i, dice.Cell()));
      }
    }

    ~World()
    {
      mStriders.clear();
      mArmies.clear(); // each with its queue
      for (moho::CSimConVarInstanceBase* const simVar : mSim->mSimVars) {
        delete simVar;
      }
      std::destroy_at(&mSim->mSimVars);
      std::destroy_at(&mSim->mArmiesList);
      std::destroy_at(&mSim->mDeletionQueue);
    }

    [[nodiscard]] std::unique_ptr<Strider> NewStrider(
      const int number,
      const moho::SOCellPos cell
    )
    {
      moho::CArmyImpl& army = *mArmies[static_cast<std::size_t>(number % kArmies)];
      return std::make_unique<Strider>(*mSim, army, mBlueprint, cell, number);
    }

    void Wall(
      const scfa::Rect2i& rect,
      const bool stands = true
    )
    {
      if (stands) {
        mGrid->ExecuteOccupy(moho::EOccupancyCaps::OC_LAND, rect);
      } else {
        mGrid->ReleaseOccupy(moho::EOccupancyCaps::OC_LAND, rect);
      }
    }

    /**
     * One step: each army's units think, then its queue has its turn, now or later in the phase. `act` runs before each
     * turn with the number of the turn.
     */
    void Step(
      const std::function<void(int)>& act = {}
    )
    {
      ++mSim->mCurTick;
      {
        moho::PATH_BeginArmiesPhase(*mSim);
        struct SEnd
        {
          ~SEnd()
          {
            moho::PATH_EndArmiesPhase();
          }
        } end;
        const moho::NavigatorsAheadPhase ahead(*mSim);
        int turn = 0;
        for (int i = 0; i < kArmies; ++i) {
          moho::PATH_BeforeArmyTick(static_cast<std::size_t>(i));
          for (std::size_t at = static_cast<std::size_t>(i); at < mStriders.size(); at += kArmies) {
            if (act) {
              act(turn++);
            }
            mStriders[at]->Think();
          }
          moho::PATH_ArmyWork(*mSim, *mArmies[static_cast<std::size_t>(i)]->PathFinder, 400);
        }
      }
      for (const std::unique_ptr<Strider>& strider : mStriders) {
        strider->Move(*mGrid);
      }
    }

    /**
     * Whoever stands somewhere goes on, some at once to another place.
     */
    void Orders(
      Dice& dice
    )
    {
      for (const std::unique_ptr<Strider>& strider : mStriders) {
        const moho::EAiPathNavigatorState state = strider->mNavigator->mState;
        if (state == moho::AIPATHNAVSTATE_Idle || state == moho::AIPATHNAVSTATE_Failed || dice.Roll(60) == 0) {
          strider->GoTo(dice.Cell());
        }
      }
    }

    [[nodiscard]] std::string Checksum() const
    {
      return mSim->mContext.Digest().ToString().c_str();
    }

    moho::Sim& Sim()
    {
      return *mSim;
    }

    Strider& Any(
      Dice& dice
    )
    {
      return *mStriders[static_cast<std::size_t>(dice.Roll(kUnits))];
    }

    std::vector<std::unique_ptr<Strider>> mStriders;
    std::unique_ptr<moho::COGrid> mGrid;

  private:
    std::unique_ptr<scfa::tests::SimStorage> mSimStorage = std::make_unique<scfa::tests::SimStorage>();
    moho::Sim* mSim = reinterpret_cast<moho::Sim*>(mSimStorage->bytes);
    moho::STIMap mMap{static_cast<std::uint32_t>(kMapCells), static_cast<std::uint32_t>(kMapCells)};
    moho::CRandomStream mRandom{1u};
    moho::SRuleFootprintsBlueprint mFootprints;
    moho::RUnitBlueprint mBlueprint{nullptr, moho::RResId{}};
    std::unique_ptr<moho::PathTables> mTables;
    std::vector<std::unique_ptr<moho::CArmyImpl>> mArmies;
  };

  class NavigatorsAhead : public ::testing::Test
  {
  protected:
    NavigatorsAhead()
    {
      moho::sim_Workers = 3;
      moho::sim_NavigatorsAheadMin = 1;
      moho::sim_NavigatorsAhead = true;
    }

    ~NavigatorsAhead() override
    {
      moho::CSimJobStream::Get().Close();
      moho::sim_NavigatorsAhead = true;
      moho::sim_NavigatorsAheadCheck = false;
      moho::sim_NavigatorsAheadMin = mUsualMin;
      moho::sim_ParallelPath = true;
      moho::sim_PathWorkLater = mUsualLater;
      moho::sim_Workers = 0;
    }

    using Act = std::function<void(World&, Dice&, int)>;

    /**
     * Steps a crowd with the switch on, then one with it off, with the same dice: the same happens to both. In every
     * second step the workers are through before the first turn; in the others they go on beside the turns.
     */
    [[nodiscard]] static bool Same(
      const int steps,
      const std::uint32_t seed,
      const Act& act = {}
    )
    {
      const auto play = [&](const bool on) {
        moho::sim_NavigatorsAhead = on;
        std::vector<std::string> lines;
        World world;
        for (int step = 0; step < steps; ++step) {
          Dice dice{seed + static_cast<std::uint32_t>(step) * 7919u};
          world.Orders(dice);
          world.Step([&](const int turn) {
            if (on && moho::sim_Workers > 1 && step % 2 == 0 && turn == 0) {
              scfa::tests::WaitForTheWorkers();
            }
            if (act) {
              act(world, dice, turn);
            }
          });
          for (const std::unique_ptr<Strider>& strider : world.mStriders) {
            lines.push_back(strider->Line());
          }
          lines.push_back(world.Checksum());
        }
        return lines;
      };
      const std::vector<std::string> ahead = play(true);
      const std::vector<std::string> plain = play(false);
      const auto other = std::ranges::mismatch(ahead, plain);
      if (other.in1 == ahead.end()) {
        return true;
      }
      const auto at = static_cast<int>(other.in1 - ahead.begin());
      ADD_FAILURE() << "step " << at / (kUnits + 1) << ", unit " << at % (kUnits + 1) << "\n ahead: " << *other.in1
                    << "\n plain: " << *other.in2;
      return false;
    }

    /**
     * A world whose next armies phase has answers.
     */
    [[nodiscard]] static std::unique_ptr<World> Walking()
    {
      auto world = std::make_unique<World>();
      Dice dice{3u};
      for (int step = 0; step < 12; ++step) {
        world->Orders(dice);
        world->Step();
      }
      ++world->Sim().mCurTick;
      return world;
    }

  private:
    int mUsualMin = moho::sim_NavigatorsAheadMin;
    bool mUsualLater = moho::sim_PathWorkLater;
  };

  [[nodiscard]] moho::SNavigatorsAheadCounts Since(
    const moho::SNavigatorsAheadCounts& before
  )
  {
    const moho::SNavigatorsAheadCounts& now = moho::NAV_AheadCounts();
    return {
      now.mPhases - before.mPhases,
      now.mEnded - before.mEnded,
      now.mTurns - before.mTurns,
      now.mForeseen - before.mForeseen,
      now.mAsked - before.mAsked,
      now.mTaken - before.mTaken,
      now.mChecked - before.mChecked,
      now.mDifferences - before.mDifferences
    };
  }

  int sCalls = 0;

  /**
   * A function that a mod or a later version adds.
   */
  int SomethingNew(
    lua_State*
  )
  {
    ++sCalls;
    return 0;
  }
} // namespace

TEST_F(
  NavigatorsAhead,
  ACrowdGoesItsWaysAsWithoutIt
)
{
  const moho::SNavigatorsAheadCounts before = moho::NAV_AheadCounts();
  EXPECT_TRUE(Same(600, 11u));
  const moho::SNavigatorsAheadCounts did = Since(before);
  EXPECT_GT(did.mForeseen, did.mTurns / 3u);
  EXPECT_GT(did.mTaken, 2000u);
  EXPECT_GT(did.mTaken, did.mAsked / 3u);
}

TEST_F(
  NavigatorsAhead,
  TheCheckWorksEveryTakenAnswerOutAgain
)
{
  moho::sim_NavigatorsAheadCheck = true;
  const moho::SNavigatorsAheadCounts before = moho::NAV_AheadCounts();
  EXPECT_TRUE(Same(300, 29u));
  const moho::SNavigatorsAheadCounts did = Since(before);
  EXPECT_GT(did.mTaken, 1000u);
  EXPECT_EQ(did.mChecked, did.mTaken);
  EXPECT_EQ(did.mDifferences, 0u);
}

TEST_F(
  NavigatorsAhead,
  WithFewerThanTwoWorkersNothingIsDoneAhead
)
{
  for (const int workers : {0, 1}) {
    SCOPED_TRACE(workers);
    moho::CSimJobStream::Get().Close();
    moho::sim_Workers = workers;
    const moho::SNavigatorsAheadCounts before = moho::NAV_AheadCounts();
    const std::uint64_t jobs = moho::CSimJobStream::Get().Stats().mQueued;
    moho::sim_ParallelPath = false;
    EXPECT_TRUE(Same(40, 7u));
    const moho::SNavigatorsAheadCounts did = Since(before);
    EXPECT_EQ(did.mPhases, 0u);
    EXPECT_EQ(did.mAsked, 0u) << "not even counted";
    EXPECT_EQ(moho::CSimJobStream::Get().Stats().mQueued, jobs);
  }
}

/**
 * Queues that are served after later armies' turns write the navigators of their own army.
 */
TEST_F(
  NavigatorsAhead,
  WithSearchesServedLater
)
{
  moho::sim_PathWorkLater = true;
  EXPECT_TRUE(Same(400, 13u));
}

/**
 * Between two turns units are moved, get another state, goal or navigator, and walls come and go.
 */
TEST_F(
  NavigatorsAhead,
  WhatChangesMeanwhileIsSeen
)
{
  const moho::SNavigatorsAheadCounts before = moho::NAV_AheadCounts();
  EXPECT_TRUE(Same(900, 17u, [](World& world, Dice& dice, const int) {
    if (dice.Roll(90) != 0) {
      return;
    }
    Strider& strider = world.Any(dice);
    const moho::SOCellPos cell = dice.Cell();
    switch (dice.Roll(5)) {
    case 0:
      strider.StandAt(cell);
      break;
    case 1: {
      std::uint64_t& states = strider.mUnit->mUnitVarDat.mUnitStates;
      moho::SIM_SharedWrite(states, states ^ (1ull << moho::UNITSTATE_Attached));
      break;
    }
    case 2: {
      const moho::SOCellPos at = strider.mNavigator->mCurrentPos;
      world.Wall({at.x + 2, at.z - 1, at.x + 3, at.z + 2}, dice.Roll(2) != 0);
      break;
    }
    case 3:
      strider.GoTo(cell);
      break;
    default:
      strider.NewNavigator();
      strider.GoTo(cell);
      break;
    }
  }));
  const moho::SNavigatorsAheadCounts did = Since(before);
  EXPECT_GT(did.mEnded, 50u);
  EXPECT_GT(did.mTaken, 1000u);
}

/**
 * A goal or another end of a navigator concerns only itself: the answers of the others hold.
 */
TEST_F(
  NavigatorsAhead,
  ANavigatorMayChangeOrGoAlone
)
{
  const std::unique_ptr<World> world = Walking();
  const moho::NavigatorsAheadPhase ahead(world->Sim());
  ASSERT_TRUE(gHold);
  world->mStriders[40]->GoTo({30, 30});
  EXPECT_TRUE(gHold);
  world->mStriders[41]->mNavigator.reset();
  EXPECT_TRUE(gHold);
  moho::UNIT_NoteOwnInput(*world->mStriders[42]->mUnit);
  EXPECT_TRUE(gHold);
}

/**
 * While every worker is busy elsewhere a navigator gets another goal: none of them looks at it once they are free.
 */
TEST_F(
  NavigatorsAhead,
  ANavigatorThatChangedIsLeftAlone
)
{
  const std::unique_ptr<World> world = Walking();
  moho::PATH_BeginArmiesPhase(world->Sim());
  auto held = std::make_unique<scfa::tests::HeldWorkers>();
  {
    const moho::NavigatorsAheadPhase ahead(world->Sim());
    ASSERT_TRUE(gHold);
    Strider& changed = *world->mStriders[40];
    moho::NAV_AheadBeforeChange(*changed.mNavigator);
    held.reset();
    scfa::tests::WaitForTheWorkers();
    const moho::SNavigatorsAheadCounts before = moho::NAV_AheadCounts();
    changed.Think();
    EXPECT_EQ(Since(before).mTurns, 1u);
    EXPECT_EQ(Since(before).mForeseen, 0u);
    for (const std::unique_ptr<Strider>& strider : world->mStriders) {
      if (strider.get() != &changed) {
        strider->Think();
      }
    }
    EXPECT_GT(Since(before).mForeseen, 0u) << "others are foreseen";
  }
  moho::PATH_EndArmiesPhase();
}

/**
 * An answer counts for the same cells, the same question and the same kind of units, and until something changes.
 */
TEST_F(
  NavigatorsAhead,
  AnAnswerIsForItsQuestionOnly
)
{
  const std::unique_ptr<World> world = Walking();
  const moho::NavigatorsAheadPhase ahead(world->Sim());
  ASSERT_TRUE(gHold);
  const moho::SNavAnswer known{{3, 4}, {5, 6}, moho::ENavQuestion::Step, 1u, true};
  moho::CNavAnswers answers;
  answers.Read(&known, 1u);
  const auto taken = [&answers](const moho::SNavAnswer& question) {
    return answers.Ask(question, [] {
      return false;
    });
  };
  EXPECT_TRUE(taken(known));
  EXPECT_FALSE(taken({{4, 4}, {5, 6}, moho::ENavQuestion::Step, 1u, true}));
  EXPECT_FALSE(taken({{3, 5}, {5, 6}, moho::ENavQuestion::Step, 1u, true}));
  EXPECT_FALSE(taken({{3, 4}, {6, 6}, moho::ENavQuestion::Step, 1u, true}));
  EXPECT_FALSE(taken({{3, 4}, {5, 7}, moho::ENavQuestion::Step, 1u, true}));
  EXPECT_FALSE(taken({{3, 4}, {5, 6}, moho::ENavQuestion::Reach, 1u, true}));
  EXPECT_FALSE(taken({{3, 4}, {5, 6}, moho::ENavQuestion::Step, 2u, true}));
  moho::NAV_AheadEnd(); // as a turn does that changes its own footprint
  EXPECT_FALSE(taken(known));
}

TEST_F(
  NavigatorsAhead,
  EveryChangeOfWhatTheyWereReadFromEndsThem
)
{
  const std::unique_ptr<World> world = Walking();
  moho::Unit& unit = *world->mStriders[7]->mUnit;
  std::uint64_t& states = unit.mUnitVarDat.mUnitStates;
  const auto toggle = [&](const moho::EUnitState state) {
    return [&states, state] {
      moho::SIM_SharedWrite(states, states ^ (std::uint64_t{1} << state));
    };
  };
  struct SChange
  {
    const char* mName;
    std::function<void()> mChange;
  };
  const std::vector<SChange> changes{
    {"a unit in other cells",
     [&] {
    world->mStriders[7]->StandAt({21, 22});
  }},
    {"the units of a grid cell",
     [] {
    moho::STEER_BeforeOther();
  }},
    {"a shape",
     [&] {
    unit.SetCollisionSphereShape(Vector3f::Zero(), 1.5f);
  }},
    {"immobile", toggle(moho::UNITSTATE_Immobile)},
    {"moving", toggle(moho::UNITSTATE_Moving)},
    {"attacking", toggle(moho::UNITSTATE_Attacking)},
    {"attached", toggle(moho::UNITSTATE_Attached)},
    {"upgrading", toggle(moho::UNITSTATE_Upgrading)},
    {"waiting for a transport", toggle(moho::UNITSTATE_WaitingForTransport)},
    {"a wall",
     [&] {
    world->Wall({30, 30, 32, 32});
  }},
    {"no wall",
     [&] {
    world->Wall({30, 30, 32, 32}, false);
  }},
    {"heights or terrain",
     [&] {
    moho::UNIT_NoteGround({1, 1, 2, 2});
  }},
    {"a layer, a formation or a guarded unit",
     [&] {
    moho::UNIT_NoteSeenInput(unit);
  }},
    {"what an attacker's unit is after",
     [&] {
    moho::CAiAttackerImpl attacker;
    attacker.mUnit = &unit;
    attacker.ForceEngage(nullptr);
  }},
    {"another footprint",
     [&] {
    moho::SIM_SharedWrite(unit.mVarDat.mUsingAltFootprint, std::uint8_t{1});
    world->mStriders[7]->mNavigator->ResetPathState();
  }},
    {"a unit that dies",
     [&] {
    moho::UNIT_NoteGone(unit);
  }},
    {"a unit that is destroyed",
     [&] {
    unit.Destroy();
  }},
    {"a save", [&] {
    moho::SimSerializerSaveThunk(nullptr, &world->Sim(), 0, nullptr);
  }},
  };
  for (const SChange& change : changes) {
    SCOPED_TRACE(change.mName);
    const moho::SNavigatorsAheadCounts before = moho::NAV_AheadCounts();
    {
      const moho::NavigatorsAheadPhase ahead(world->Sim());
      ASSERT_TRUE(gHold);
      scfa::tests::WaitForTheWorkers(); // there are answers to end
      change.mChange();
      EXPECT_FALSE(gHold);
      for (const std::unique_ptr<Strider>& strider : world->mStriders) {
        strider->Think(); // so that the next phase has an order and questions
      }
    }
    const moho::SNavigatorsAheadCounts did = Since(before);
    EXPECT_EQ(did.mEnded, 1u);
    EXPECT_EQ(did.mTaken, 0u);
    EXPECT_GT(did.mAsked, 0u);
    ++world->Sim().mCurTick;
  }
}

/**
 * The states a path queue writes are read by no answer.
 */
TEST_F(
  NavigatorsAhead,
  ThePathStatesDoNotEndThem
)
{
  const std::unique_ptr<World> world = Walking();
  std::uint64_t& states = world->mStriders[7]->mUnit->mUnitVarDat.mUnitStates;
  const moho::NavigatorsAheadPhase ahead(world->Sim());
  for (const moho::EUnitState state :
       {moho::UNITSTATE_PathFinding, moho::UNITSTATE_ProblemGettingToGoal, moho::UNITSTATE_NeedToTerminateTask}) {
    moho::SIM_SharedWrite(states, states ^ (std::uint64_t{1} << state));
    EXPECT_TRUE(gHold);
  }
}

/**
 * Scripts: the listed engine functions (HarmlessCalls.h) and those of the Lua libraries go through, every other one
 * ends the answers, as does a garbage collection. The gate is there with and without searches ahead, and gone after the
 * phase.
 */
TEST_F(
  NavigatorsAhead,
  OnlyFunctionsKnownToBeHarmlessGoThrough
)
{
  LuaPlus::LuaState lua{LuaPlus::LuaState::LIB_BASE};
  lua_State* const L = lua.GetCState();
  lua_register(L, "SomethingNew", &SomethingNew);
  const auto run = [L](const std::string_view script) {
    ASSERT_EQ(luaL_loadbuffer(L, script.data(), script.size(), "=test"), 0);
    ASSERT_EQ(LuaCallProtected(L, 0, 0), 0);
  };
  const std::unique_ptr<World> world = Walking();
  for (const bool searches : {true, false}) {
    SCOPED_TRACE(searches ? "searches ahead" : "none");
    moho::sim_ParallelPath = searches;
    moho::PATH_BeginArmiesPhase(world->Sim());
    {
      const moho::NavigatorsAheadPhase ahead(world->Sim());
      ASSERT_TRUE(gHold);
      for (const moho::LuaCFunctionPtr harmless :
           {&moho::cfunc_UnitWeaponHasTarget,
            &moho::cfunc_CPlatoonGetBrain,
            &moho::cfunc_UnitGetFuelRatio,
            &moho::cfunc_IsDestroyed,
            &moho::cfunc_EntityBeenDestroyed,
            &moho::cfunc_ForkThread,
            &moho::cfunc_KillThread}) {
        moho::NAV_AheadScriptCall(harmless);
        EXPECT_TRUE(gHold);
      }
      run("local t = {} for i = 1, 20 do t[i] = tostring(i) end");
      EXPECT_TRUE(gHold);
      const int calls = sCalls;
      run("SomethingNew()");
      EXPECT_EQ(sCalls, calls + 1);
      EXPECT_FALSE(gHold);
      for (const std::unique_ptr<Strider>& strider : world->mStriders) {
        strider->Think();
      }
    }
    moho::PATH_EndArmiesPhase();
    ++world->Sim().mCurTick;
    {
      const moho::NavigatorsAheadPhase ahead(world->Sim());
      ASSERT_TRUE(gHold);
      moho::NAV_AheadScriptCall(nullptr);
      EXPECT_FALSE(gHold);
      for (const std::unique_ptr<Strider>& strider : world->mStriders) {
        strider->Think();
      }
    }
    ++world->Sim().mCurTick;
  }
}

/**
 * Functions the scripts of this phase call too, which write a unit or were not looked at.
 */
TEST_F(
  NavigatorsAhead,
  OtherEngineFunctionsEndThem
)
{
  const std::unique_ptr<World> world = Walking();
  for (const moho::LuaCFunctionPtr other :
       {&moho::cfunc_UnitSetSpeedMult,
        &moho::cfunc_UnitSetBreakOffTriggerMult,
        &moho::cfunc_UnitSetBreakOffDistanceMult,
        &moho::cfunc_UnitIsUnitState}) {
    const moho::NavigatorsAheadPhase ahead(world->Sim());
    ASSERT_TRUE(gHold);
    moho::NAV_AheadScriptCall(other);
    EXPECT_FALSE(gHold);
    for (const std::unique_ptr<Strider>& strider : world->mStriders) {
      strider->Think();
    }
    ++world->Sim().mCurTick;
  }
}

/**
 * Outside of the armies phase nothing is noted, and the order of another game or from before a load is not used.
 */
TEST_F(
  NavigatorsAhead,
  OnlyTheStepBeforeCounts
)
{
  const std::unique_ptr<World> world = Walking();
  EXPECT_FALSE(gHold);
  EXPECT_EQ(moho::tUnitTicksAhead, moho::EUnitTicksAhead::Off);
  world->Sim().mCurTick += 3u;
  {
    const moho::NavigatorsAheadPhase ahead(world->Sim());
    EXPECT_FALSE(gHold);
  }
  const std::unique_ptr<World> other = Walking();
  {
    const moho::NavigatorsAheadPhase ahead(world->Sim());
    EXPECT_FALSE(gHold);
  }
}

#endif
