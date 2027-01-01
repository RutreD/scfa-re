// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The armies' path queues with their passes run ahead (sim_PathAheadAcrossTicks), on real queues, finders and units
// without a game: whatever happens between a pass and its army's turn, the same units get the same paths on the same
// turn, for the same budget, as from the queues without passes.

#include "scfa/core/reflection/Reflection.h"

#if SCFA_ARCH_64BIT

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "lua/LuaObject.h"
#include "moho/ai/CAiNavigatorLand.h"
#include "moho/ai/CAiPathFinder.h"
#include "moho/ai/CAiPathNavigator.h"
#include "moho/entity/Entity.h"
#include "moho/misc/Listener.h"
#include "moho/path/PathAhead.h"
#include "moho/path/PathCapProof.h"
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
#include "moho/sim/SimConVarAccess.h"
#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimSharedField.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/sim/SRuleFootprintsBlueprint.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitPrivate.h"
#include "moho/unit/core/UnitWeapon.h"
#include "scfa/core/algorithms/AStarSearch.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/Global.h"
#include "../core/CommitLimit.h"
#include "HeldWorkers.h"
#include "LoneUnit.h"
#include "NoRules.h"

namespace moho
{
  extern bool sim_PathCapEarly;
  extern bool sim_PathCapEarlyCheck;
  extern bool sim_PathReplay;
  extern bool sim_PathReplayCheck;
} // namespace moho

namespace
{
  using moho::math::Vector3f;

  constexpr int kMapCells = 128;
  constexpr int kArmies = 3;
  constexpr int kBudget = 400;

  /**
   * Changes a state searches read, telling nobody. Atomic: a worker's search may read it at the same time.
   */
  void ToggleAttached(
    moho::Unit& unit
  )
  {
    std::atomic_ref(unit.mUnitVarDat.mUnitStates)
      .fetch_xor(1ull << moho::UNITSTATE_Attached, std::memory_order_relaxed);
  }

  /**
   * When the passes of a step end at the latest.
   */
  enum class EPasses
  {
    EndFirst,          // before `act`, and those the turns leave before the phase ends
    EndBeforeTheTurns, // after `act`, which meets them running
    RunOn,             // whenever a worker is through
  };

  /**
   * How far the workers may come in a step that is played army by army.
   */
  enum class EWorkers
  {
    Free,
    EndAfterTheFirstCall, // none begins before the first army's `act` is over, and all have ended before its turn
    BeginAfterTheFirstTurn,
  };

  struct PathDelete
  {
    void operator()(
      moho::CAiPathFinder* const finder
    ) const
    {
      SCFA_NONVIRTUAL_DESTROY(delete finder);
    }

    void operator()(
      moho::CAiPathNavigator* const navigator
    ) const
    {
      SCFA_NONVIRTUAL_DESTROY(delete navigator);
    }
  };

  /**
   * A unit with its path finder; every path it gets goes into the log.
   */
  class Walker final : public moho::Listener<const moho::SNavPath&>
  {
  public:
    Walker(
      moho::Sim& sim,
      moho::CArmyImpl& army,
      moho::RUnitBlueprint& blueprint,
      const moho::SOCellPos cell,
      const std::size_t number,
      std::vector<std::string>& log
    )
      : mUnit(scfa::tests::LoneUnit())
      , mCell(cell)
      , mNumber(number)
      , mLog(log)
    {
      const Vector3f position{static_cast<float>(cell.x) + 0.5f, 0.0f, static_cast<float>(cell.z) + 0.5f};
      mUnit->SimulationRef = &sim;
      mUnit->BluePrint = &blueprint;
      mUnit->ArmyRef = &army;
      mUnit->mVarDat.mLayerMask = moho::LAYER_Land;
      mUnit->mVarDat.mCurTransform.pos_ = position;
      mUnit->mVarDat.mLastTransform.pos_ = position;
      mMotion.mUnit = mUnit.get();
      mUnit->UnitMotion = &mMotion;
      mUnit->mSpatialGrid = &sim.mOGrid->mEntityOccupationManager;
      mUnit->SetCollisionSphereShape(Vector3f::Zero(), 1.0f);
      NewFinder();
    }

    ~Walker()
    {
      mFinder.reset();
      mUnit->SetCollisionShapeNone();
      mUnit->UnitMotion = nullptr;
      mUnit->ArmyRef = nullptr;
      mUnit->SimulationRef = nullptr;
    }

    void NewFinder()
    {
      mFinder.reset();
      mFinder.reset(new moho::CAiPathFinder());
      mFinder->SetUnit(mUnit.get());
      mFinder->AddListener(this);
    }

    void GoTo(
      const moho::SOCellPos goal
    )
    {
      GoTo(moho::SNavGoal(goal));
    }

    void GoTo(
      const moho::SNavGoal& goal
    )
    {
      moho::PATH_AheadFinderWrite(*mFinder);
      mFinder->mAnchorCell = {static_cast<std::uint16_t>(mCell.x), static_cast<std::uint16_t>(mCell.z)};
      mFinder->mSearchType = moho::AIPATHSEARCH_Leader; // the units standing in the way count
      mFinder->SetGoal(goal);
      mFinder->QueueSearch();
    }

    /**
     * `GoTo` without the last searches' rectangles, which are part of what a record stands for.
     */
    void GoToAfresh(
      const moho::SOCellPos goal
    )
    {
      mFinder->ClearRectHistory();
      GoTo(goal);
    }

    void OnEvent(
      const moho::SNavPath& path
    ) override
    {
      std::string line = "unit " + std::to_string(mNumber) + (mFinder->mHasPathResult != 0u ? " gets" : " ends with");
      for (const moho::SOCellPos* cell = path.start; cell != path.finish; ++cell) {
        line += ' ' + std::to_string(cell->x) + ',' + std::to_string(cell->z);
      }
      mLog.push_back(line);
    }

    std::unique_ptr<moho::Unit> mUnit;
    std::unique_ptr<moho::CAiPathFinder, PathDelete> mFinder;
    moho::SOCellPos mCell;

  private:
    moho::CUnitMotion mMotion;
    std::size_t mNumber;
    std::vector<std::string>& mLog;
  };

  /**
   * A unit with its path navigator, which walks its paths cell by cell; what it asks and gets shows in the log.
   */
  class Strider
  {
  public:
    Strider(
      moho::Sim& sim,
      moho::CArmyImpl& army,
      moho::RUnitBlueprint& blueprint,
      const moho::SOCellPos cell,
      const std::size_t number,
      std::vector<std::string>& log
    )
      : mUnit(scfa::tests::LoneUnit())
      , mNumber(number)
      , mLog(log)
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

    ~Strider()
    {
      mNavigator.reset();
      mUnit->SetCollisionShapeNone();
      mUnit->UnitMotion = nullptr;
      mUnit->ArmyRef = nullptr;
      mUnit->SimulationRef = nullptr;
    }

    void NewNavigator()
    {
      mNavigator.reset();
      mNavigator.reset(new moho::CAiPathNavigator(mUnit.get()));
    }

    void StandAt(
      const moho::SOCellPos cell
    )
    {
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

    /**
     * Its army's task stages come to it.
     */
    void Think()
    {
      if (mNavigator->mState != moho::AIPATHNAVSTATE_Idle && mNavigator->mState != moho::AIPATHNAVSTATE_Failed) {
        mNavigator->UpdateCurrentPosition(mUnit->GetPosition());
      }
      std::string line = "unit " + std::to_string(mNumber) + " state " + std::to_string(mNavigator->mState) + " to " +
        std::to_string(mNavigator->mTargetPos.x) + ',' + std::to_string(mNavigator->mTargetPos.z) + " states " +
        std::to_string(mUnit->mUnitVarDat.mUnitStates) + " path";
      for (const moho::SOCellPos* cell = mNavigator->mPath.start; cell != mNavigator->mPath.finish; ++cell) {
        line += ' ' + std::to_string(cell->x) + ',' + std::to_string(cell->z);
      }
      mLog.push_back(line);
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

    std::unique_ptr<moho::Unit> mUnit;
    std::unique_ptr<moho::CAiPathNavigator, PathDelete> mNavigator;

  private:
    moho::CUnitMotion mMotion;
    std::size_t mNumber;
    std::vector<std::string>& mLog;
  };

  /**
   * A goal no earlier test asked for: the records outlive a world, and the next one may stand at the same address.
   */
  [[nodiscard]] std::int16_t NewGoal()
  {
    static int goals = 0;
    return static_cast<std::int16_t>(88 + goals++ % 32);
  }

  /**
   * Rules in which every unit favours water.
   */
  class WaterRules final : public scfa::tests::NoRules
  {
  public:
    WaterRules()
    {
      (void)mAll.mBits.Add(0u);
    }

    const moho::EntityCategorySet* GetEntityCategory(
      const char* const name
    ) const override
    {
      return std::string_view(name) == "FAVORSWATER" ? &mAll : nullptr;
    }

  private:
    moho::EntityCategorySet mAll;
  };

  /**
   * Three armies with path queues on one map.
   */
  class World
  {
  public:
    World()
    {
      new (&mSim->mSimVars) decltype(mSim->mSimVars)();
      new (&mSim->mArmiesList) decltype(mSim->mArmiesList)();
      mSim->mMapData = &mMap;
      mSim->mRngState = &mRandom;
      mSim->mContext.Reset();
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
      SetBudget(kBudget);
    }

    /**
     * What the passes plan with, and the turns of `Tick` spend.
     */
    void SetBudget(
      const int budget
    )
    {
      mBudget = budget;
      Set("path_ArmyBudget", budget);
    }

    void Set(
      const char* const name,
      const int value
    )
    {
      *static_cast<int*>(mSim->GetSimVar(moho::FindSimConVarByName(name))->GetValueStorage()) = value;
    }

    void SetPathCap(
      const int cap
    )
    {
      for (const std::unique_ptr<moho::CArmyImpl>& army : mArmies) {
        army->PathCapacityLand = army->PathCapacitySea = army->PathCapacityBoth = cap;
      }
    }

    /**
     * As a map's script does when the map grows.
     */
    void SetPlayableArea(
      const scfa::Rect2i& area
    )
    {
      mMap.mPlayableRect = area;
    }

    /**
     * The background work between two ticks, until no cluster waits for its rebuild or `budget` is spent.
     */
    void RebuildClusters(
      int budget
    )
    {
      mTables->UpdateBackground(&budget);
    }

    void FavourWater()
    {
      mSim->mRules = &mWaterRules;
    }

    ~World()
    {
      mStriders.clear();
      mWalkers.clear();
      mArmies.clear(); // each with its queue
      for (moho::CSimConVarInstanceBase* const simVar : mSim->mSimVars) {
        delete simVar;
      }
      using SimVars = decltype(mSim->mSimVars);
      mSim->mSimVars.~SimVars();
      using Armies = decltype(mSim->mArmiesList);
      mSim->mArmiesList.~Armies();
    }

    Walker& Add(
      const int army,
      const moho::SOCellPos cell
    )
    {
      mWalkers.push_back(
        std::make_unique<Walker>(
          *mSim, *mArmies[static_cast<std::size_t>(army)], mBlueprint, cell, mWalkers.size(), mLog
        )
      );
      return *mWalkers.back();
    }

    Strider& AddStrider(
      const int army,
      const moho::SOCellPos cell
    )
    {
      mStriders.push_back(
        std::make_unique<Strider>(
          *mSim, *mArmies[static_cast<std::size_t>(army)], mBlueprint, cell, mStriders.size(), mLog
        )
      );
      return *mStriders.back();
    }

    /**
     * One tick of the units with navigators: they think as the armies tick, then walk. What they queue as they think
     * is searched before `act` too when the passes end first.
     */
    void Tick(
      const std::function<void()>& act = {},
      const EPasses passes = EPasses::EndFirst
    )
    {
      ++mSim->mCurTick;
      Step([&] {
        for (const std::unique_ptr<Strider>& strider : mStriders) {
          strider->Think();
        }
        if (passes == EPasses::EndFirst) {
          moho::CSimJobStream::Get().FinishAll();
        }
        if (act) {
          act();
        }
      }, {mBudget, mBudget, mBudget}, passes);
      for (const std::unique_ptr<Strider>& strider : mStriders) {
        strider->Move(*mGrid);
      }
    }

    /**
     * One tick as the game runs it: each army's units think, then its queue has its turn, now or later in the phase.
     * `act` runs before each army's turn. The log ends with the checksum, which holds every path in its order.
     */
    void TickArmyByArmy(
      const std::function<void(int)>& act = {},
      const EWorkers workers = EWorkers::Free
    )
    {
      ++mSim->mCurTick;
      std::optional<scfa::tests::HeldWorkers> held;
      if (workers != EWorkers::Free && moho::sim_ParallelPath) {
        held.emplace();
      }
      moho::PATH_BeginArmiesPhase(*mSim);
      for (int i = 0; i < kArmies; ++i) {
        moho::PATH_BeforeArmyTick(static_cast<std::size_t>(i));
        mSim->mContext.Update(&i, sizeof(i));
        for (std::size_t at = static_cast<std::size_t>(i); at < mStriders.size(); at += kArmies) {
          mStriders[at]->Think();
        }
        if (act) {
          act(i);
        }
        if (workers == EWorkers::EndAfterTheFirstCall) {
          held.reset();
          moho::CSimJobStream::Get().FinishAll();
        }
        moho::PATH_ArmyWork(*mSim, *mArmies[static_cast<std::size_t>(i)]->PathFinder, mBudget);
        held.reset();
      }
      moho::PATH_EndArmiesPhase();
      mLog.push_back("checksum " + std::string(mSim->mContext.Digest().ToString().c_str()));
      for (const std::unique_ptr<Strider>& strider : mStriders) {
        strider->Move(*mGrid);
      }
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
     * One armies phase: `act` runs between the passes and the armies' turns; `budgets` below 0 keep an army away.
     */
    void Step(
      const std::function<void()>& act = {},
      const std::vector<int>& budgets = {kBudget, kBudget, kBudget},
      const EPasses passes = EPasses::EndFirst
    )
    {
      moho::PATH_BeginArmiesPhase(*mSim);
      if (passes == EPasses::EndFirst) {
        moho::CSimJobStream::Get().FinishAll();
      }
      if (act) {
        act();
      }
      if (passes == EPasses::EndBeforeTheTurns) {
        moho::CSimJobStream::Get().FinishAll();
      }
      for (int i = 0; i < kArmies; ++i) {
        moho::PATH_BeforeArmyTick(static_cast<std::size_t>(i));
        int budget = budgets[static_cast<std::size_t>(i)];
        if (budget >= 0) {
          mArmies[static_cast<std::size_t>(i)]->PathFinder->Work(budget);
          mLog.push_back("army " + std::to_string(i) + " has " + std::to_string(budget) + " left");
        }
      }
      if (passes != EPasses::RunOn) {
        moho::CSimJobStream::Get().FinishAll(); // what the turns left to the rest of the phase
      }
      moho::PATH_EndArmiesPhase();
      mLog.push_back("step");
    }

    std::vector<std::string> mLog;
    std::vector<std::unique_ptr<Walker>> mWalkers;
    std::vector<std::unique_ptr<Strider>> mStriders;

  private:
    int mBudget = kBudget;
    std::unique_ptr<scfa::tests::SimStorage> mSimStorage = std::make_unique<scfa::tests::SimStorage>();
    moho::Sim* mSim = reinterpret_cast<moho::Sim*>(mSimStorage->bytes);
    moho::STIMap mMap{static_cast<std::uint32_t>(kMapCells), static_cast<std::uint32_t>(kMapCells)};
    moho::CRandomStream mRandom{1u};
    WaterRules mWaterRules;
    moho::SRuleFootprintsBlueprint mFootprints;
    moho::RUnitBlueprint mBlueprint{nullptr, moho::RResId{}};
    std::unique_ptr<moho::COGrid> mGrid;
    std::unique_ptr<moho::PathTables> mTables;
    std::vector<std::unique_ptr<moho::CArmyImpl>> mArmies;
  };

  /**
   * The parameters: whether finished searches are recorded and handed over to later ones (sim_PathReplay), and whether
   * the switches that ship off are on: a queue may wait for its search (sim_PathWorkLater), and searches begin before
   * they are asked for (sim_PathAheadExpected) or before their queue's turn (sim_PathAheadQueued).
   */
  class PathQueuePass : public ::testing::TestWithParam<std::tuple<bool, bool>>
  {
  protected:
    [[nodiscard]] static bool Records()
    {
      return std::get<0>(GetParam());
    }

    void SetUp() override
    {
      if (!scfa::AStarFlatNodeTableEnabled()) {
        GTEST_SKIP() << "a pass runs ahead only with the flat node table";
      }
      moho::sim_Workers = 2;
      moho::sim_PathWorkLater = std::get<1>(GetParam());
      moho::sim_PathAheadExpected = std::get<1>(GetParam());
      moho::sim_PathAheadQueued = std::get<1>(GetParam());
      ASSERT_TRUE(moho::CSimWorkerPool::ParallelEnabled());
      moho::CSimJobStream::Get().Warm();
    }

    void TearDown() override
    {
      moho::CSimJobStream::Get().Close(); // or the program doesn't end after a test that left out its steps
      moho::sim_ParallelPath = true;
      moho::sim_ParallelPathCheck = false;
      moho::sim_ParallelPathJobLinks = true;
      moho::sim_PathAheadAcrossTicks = true;
      moho::sim_PathAheadAcrossTicksCheck = false;
      moho::sim_PathAheadExpected = false;
      moho::sim_PathAheadQueued = false;
      moho::sim_PathAheadReadingCalls = true;
      moho::sim_PathWorkLater = false;
      moho::sim_PathWorkLaterCheck = false;
      moho::sim_PathReplay = true;
      moho::sim_PathReplayCheck = false;
      moho::sim_PathCapEarly = true;
      moho::sim_PathCapEarlyCheck = false;
    }

    /**
     * Plays `play` without anything run ahead or recorded, then with passes; the logs must be the same. What the
     * passes did.
     */
    static moho::SPathPassCounts ExpectSame(
      const std::function<void(World&)>& play
    )
    {
      moho::SPathPassCounts counts;
      const auto run = [&](const bool ahead) {
        moho::sim_ParallelPath = ahead;
        moho::sim_PathAheadAcrossTicks = ahead;
        moho::sim_PathReplay = ahead && Records();
        World world;
        const moho::SPathPassCounts before = moho::PATH_PassCounts();
        play(world);
        counts = moho::PATH_PassCounts() - before; // before the queues go: they take the counts of the records along
        return world.mLog;
      };
      const std::vector<std::string> serial = run(false);
      const std::vector<std::string> ahead = run(true);
      EXPECT_EQ(serial.size(), ahead.size());
      for (std::size_t i = 0; i < serial.size() && i < ahead.size(); ++i) {
        if (serial[i] != ahead[i]) {
          ADD_FAILURE() << "line " << i << " serial: " << serial[i] << "\n  with passes: " << ahead[i];
          break;
        }
      }
      EXPECT_EQ(counts.mRecordMismatches, 0u);
      return counts;
    }
  };

  /**
   * The tests of the waiting queues themselves.
   */
  class PathQueueLater : public PathQueuePass
  {};

  std::string NameOf(
    const ::testing::TestParamInfo<std::tuple<bool, bool>>& info
  )
  {
    return std::string(std::get<0>(info.param) ? "Kept" : "Off") + (std::get<1>(info.param) ? "Later" : "");
  }

  INSTANTIATE_TEST_SUITE_P(Records, PathQueuePass, ::testing::Combine(::testing::Bool(), ::testing::Bool()), NameOf);
  INSTANTIATE_TEST_SUITE_P(
    Records,
    PathQueueLater,
    ::testing::Combine(::testing::Bool(), ::testing::Values(true)),
    NameOf
  );

  /**
   * A map with walls, five units an army; each unit with nothing to do gets a goal now and then.
   */
  struct Crowd
  {
    explicit Crowd(
      World& world,
      const std::uint32_t seed
    )
      : mWorld(world)
      , mRandom(seed)
    {
      for (int i = 0; i < 90; ++i) {
        const int x = Pick(4, kMapCells - 20);
        const int z = Pick(4, kMapCells - 20);
        const bool along = Pick(0, 2) != 0;
        world.Wall({x, z, x + (along ? Pick(4, 14) : 1), z + (along ? 1 : Pick(4, 14))});
      }
      for (int i = 0; i < kArmies * 5; ++i) {
        world.Add(i % kArmies, {static_cast<std::int16_t>(58 + i % 5 * 3), static_cast<std::int16_t>(58 + i / 5 * 3)});
      }
    }

    [[nodiscard]] int Pick(
      const int from,
      const int to
    )
    {
      return from + static_cast<int>(mRandom() % static_cast<unsigned>(to - from));
    }

    /**
     * A goal; with mGoals set, one of so many, or no search would ever repeat another.
     */
    [[nodiscard]] moho::SOCellPos Cell()
    {
      if (mGoals > 0) {
        const int goal = Pick(0, mGoals);
        return {static_cast<std::int16_t>(20 + goal * 37 % 88), static_cast<std::int16_t>(15 + goal * 53 % 97)};
      }
      const int x = Pick(3, kMapCells - 3);
      const int z = Pick(3, kMapCells - 3);
      return {static_cast<std::int16_t>(x), static_cast<std::int16_t>(z)};
    }

    [[nodiscard]] Walker& Any()
    {
      return *mWorld.mWalkers[static_cast<std::size_t>(Pick(0, static_cast<int>(mWorld.mWalkers.size())))];
    }

    void Orders()
    {
      for (const std::unique_ptr<Walker>& walker : mWorld.mWalkers) {
        const bool wanted = Pick(0, 3) == 0;
        const moho::SOCellPos goal = Cell();
        if (wanted && walker->mFinder->mIsQueuedOnPathQueue == 0u) {
          walker->GoTo(goal);
        }
      }
    }

    World& mWorld;
    std::mt19937 mRandom;
    int mGoals = 0;
  };

  /**
   * Units with navigators in small yards: most goals are in another one, so the searches spend their whole cap, and
   * the navigators ask again, right away or after a while.
   */
  struct Yards
  {
    explicit Yards(
      World& world,
      const std::uint32_t seed
    )
      : mWorld(world)
      , mRandom(seed)
    {
      world.SetBudget(2500);
      for (int line = 24; line < kMapCells - 8; line += 24) {
        for (int from = 4; from < kMapCells - 8; from += 24) {
          world.Wall({line, from, line + 1, from + (from % 48 == 4 ? 24 : 21)}); // every other wall has a gap
          world.Wall({from, line, from + (from % 48 == 4 ? 21 : 24), line + 1});
        }
      }
      for (int i = 0; i < kArmies * 5; ++i) {
        world.AddStrider(i % kArmies, Cell());
      }
    }

    [[nodiscard]] int Pick(
      const int from,
      const int to
    )
    {
      return from + static_cast<int>(mRandom() % static_cast<unsigned>(to - from));
    }

    [[nodiscard]] moho::SOCellPos Cell()
    {
      const int x = Pick(5, kMapCells - 10);
      const int z = Pick(5, kMapCells - 10);
      return {static_cast<std::int16_t>(x), static_cast<std::int16_t>(z)};
    }

    [[nodiscard]] Strider& Any()
    {
      return *mWorld.mStriders[static_cast<std::size_t>(Pick(0, static_cast<int>(mWorld.mStriders.size())))];
    }

    void Orders()
    {
      for (const std::unique_ptr<Strider>& strider : mWorld.mStriders) {
        const bool wanted = Pick(0, 60) == 0;
        const moho::SOCellPos goal = Cell();
        if (wanted) {
          strider->GoTo(goal);
          if (mInFormations) {
            // A formation's units ask one after the other, each a few steps later.
            strider->mNavigator->mPathRequestCountdown = Pick(1, 7);
            moho::PATH_AheadWatch(*strider->mNavigator, strider->mNavigator->mPathRequestCountdown);
          }
        }
      }
    }

    World& mWorld;
    std::mt19937 mRandom;
    bool mInFormations = false;
  };

  /**
   * Units that are sent to where they can't come, on open ground with a few walls: into solid blocks, and to cells
   * others stand on. Their searches run to the cap.
   */
  struct Shut
  {
    explicit Shut(
      World& world,
      const std::uint32_t seed
    )
      : mWorld(world)
      , mRandom(seed)
    {
      world.SetBudget(900);
      world.SetPathCap(500);
      world.Set("path_UnreachableTimeoutSearchSteps", 400);
      for (int i = 0; i < 30; ++i) {
        const int x = Pick(4, kMapCells - 20);
        const int z = Pick(4, kMapCells - 20);
        const bool along = Pick(0, 2) != 0;
        world.Wall({x, z, x + (along ? Pick(4, 14) : 1), z + (along ? 1 : Pick(4, 14))});
      }
      for (int i = 0; i < 4; ++i) {
        const moho::SOCellPos middle{static_cast<std::int16_t>(20 + i * 24), static_cast<std::int16_t>(84 - i * 16)};
        world.Wall({middle.x - 4, middle.z - 4, middle.x + 5, middle.z + 5});
        mGoals.push_back(middle);
      }
      for (int i = 0; i < kArmies * 4; ++i) {
        world.Add(i % kArmies, {static_cast<std::int16_t>(58 + i % 4 * 3), static_cast<std::int16_t>(58 + i / 4 * 3)});
      }
      for (int i = 0; i < 4; ++i) { // they stand, inside a cluster, and are never sent
        mGoals.push_back({static_cast<std::int16_t>(28 + i * 16), static_cast<std::int16_t>(36 + i % 2 * 48)});
        mPosts.push_back(&world.Add(i % kArmies, mGoals.back()));
      }
    }

    [[nodiscard]] int Pick(
      const int from,
      const int to
    )
    {
      return from + static_cast<int>(mRandom() % static_cast<unsigned>(to - from));
    }

    void Orders()
    {
      for (std::size_t i = 0; i + mPosts.size() < mWorld.mWalkers.size(); ++i) {
        Walker& walker = *mWorld.mWalkers[i];
        const bool wanted = Pick(0, 6) == 0;
        const moho::SOCellPos goal = mGoals[static_cast<std::size_t>(Pick(0, static_cast<int>(mGoals.size())))];
        if (wanted && walker.mFinder->mIsQueuedOnPathQueue == 0u) {
          walker.GoToAfresh(goal);
        }
      }
    }

    /**
     * A step; `act` between the passes and the turns. The background work rebuilds `rebuilt` clusters' worth first.
     */
    void Step(
      const std::function<void()>& act,
      const int rebuilt = 1 << 20
    )
    {
      mWorld.RebuildClusters(rebuilt);
      mWorld.Step([&] {
        act();
        Orders();
      }, {900, 900, 900});
    }

    World& mWorld;
    std::mt19937 mRandom;
    std::vector<moho::SOCellPos> mGoals;
    std::vector<Walker*> mPosts;
  };

  /**
   * Two halves with a door between them, far from a unit that is sent into a solid block: its own half is enough for no
   * more than a part of the cap, and the search hasn't come to the door yet when it is ended.
   */
  struct Halves
  {
    static constexpr scfa::Rect2i kDoor{64, 120, 65, 122};
    static constexpr int kTurn = 5000;

    Halves(
      World& world,
      const int cap
    )
      : mWorld(world)
    {
      world.SetBudget(kTurn);
      world.SetPathCap(cap);
      world.Set("path_UnreachableTimeoutSearchSteps", cap);
      for (int line = 32; line < kMapCells; line += 32) { // every second cell: many nodes
        for (int at = 1; at < kMapCells; at += 2) {
          world.Wall({at, line, at + 1, line + 1});
          if (line != 64) {
            world.Wall({line, at, line + 1, at + 1});
          }
        }
      }
      world.Wall({64, 0, 65, kDoor.z0});
      world.Wall({64, kDoor.z1, 65, kMapCells});
      world.Wall({0, 0, 32, 32});
      world.Wall({0, 33, 32, 50}); // it comes out of a lane: few cells to step on
      world.Wall({0, 51, 32, 64});
      mWalker = &world.Add(0, {10, 50});
    }

    /**
     * One search on a map without a waiting cluster; `act` between the pass and the turn.
     */
    void Search(
      const std::function<void()>& act = {},
      const moho::SOCellPos goal = {20, 20}
    )
    {
      mWorld.RebuildClusters(1 << 20);
      mWalker->GoToAfresh(goal);
      mWorld.Step(act, {kTurn, kTurn, kTurn});
    }

    /**
     * What a search without a cap pays for the unit's own half.
     */
    [[nodiscard]] static int OwnCells()
    {
      World world;
      Halves halves(world, kTurn);
      world.Wall(kDoor);
      halves.Search();
      for (const std::string& line : world.mLog) {
        if (constexpr std::string_view kArmy = "army 0 has "; line.starts_with(kArmy)) {
          return kTurn - std::stoi(line.substr(kArmy.size()));
        }
      }
      return 0;
    }

    World& mWorld;
    Walker* mWalker;
  };

  /**
   * Plays `play` with searches running to their cap, then with those ended early, in the queues' turns and in passes
   * (with records or without), and in check mode: always the same log. What ended early in the turns and in passes.
   */
  [[nodiscard]] moho::SPathCapCounts ExpectSameCapped(
    const std::function<void(World&)>& play,
    const bool records
  )
  {
    std::vector<std::string> whole;
    moho::SPathCapCounts fewest{~0ull, ~0ull, 0u};
    const auto run = [&](const char* const how, const bool early, const bool check, const bool ahead) {
      SCOPED_TRACE(how);
      moho::sim_PathCapEarly = early;
      moho::sim_PathCapEarlyCheck = check;
      moho::sim_ParallelPath = ahead;
      moho::sim_PathAheadAcrossTicks = ahead;
      moho::sim_PathReplay = early && records;
      const moho::SPathCapCounts before = moho::PATH_CapCounts();
      std::vector<std::string> log;
      {
        World world;
        play(world);
        log = world.mLog;
      }
      const moho::SPathCapCounts after = moho::PATH_CapCounts();
      EXPECT_EQ(after.mMismatches, before.mMismatches);
      if (!early) {
        EXPECT_EQ(after.mSearches, before.mSearches);
        whole = std::move(log);
        return;
      }
      fewest.mSearches = std::min(fewest.mSearches, after.mSearches - before.mSearches);
      fewest.mExpansions = std::min(fewest.mExpansions, after.mExpansions - before.mExpansions);
      EXPECT_EQ(log.size(), whole.size());
      for (std::size_t i = 0; i < log.size() && i < whole.size(); ++i) {
        if (log[i] != whole[i]) {
          ADD_FAILURE() << "line " << i << " to the cap: " << whole[i] << "\n  ended early: " << log[i];
          break;
        }
      }
    };
    run("to the cap", false, false, false);
    run("on the turn", true, false, false);
    run("in a pass", true, false, true);
    run("check mode", true, true, false);
    run("check mode in a pass", true, true, true);
    return fewest;
  }
} // namespace

// Nothing disturbs the passes: they are taken, also searches that go on over several steps.
TEST_P(
  PathQueuePass,
  TheSamePathsOnTheSameTurn
)
{
  const moho::SPathPassCounts counts = ExpectSame([](World& world) {
    Crowd crowd(world, 7u);
    crowd.mGoals = Records() ? 6 : 0;
    for (int step = 0; step < 150; ++step) {
      world.Step([&] {
        crowd.Orders();
      });
    }
  });
  EXPECT_GT(counts.mTaken, 50u); // or it tested nothing
  EXPECT_GT(counts.mContinued, 20u);
  EXPECT_GT(counts.mBuilt, 50u);
}

/**
 * Another unit's state, written by the engine with no script call and no unit moved: a search that went around the unit
 * must not be handed over once the unit no longer counts, nor one that went through it once it does.
 */
TEST_P(
  PathQueuePass,
  ANeighboursStateChangesBeforeTheTurn
)
{
  constexpr std::uint64_t kAttached = 1ull << moho::UNITSTATE_Attached;
  for (const bool attached : {false, true}) {
    SCOPED_TRACE(attached ? "attached until the turn" : "attached at the turn");
    std::vector<std::string> logs[2];
    for (const bool changes : {false, true}) {
      const moho::SPathPassCounts counts = ExpectSame([&](World& world) {
        Walker& walker = world.Add(0, {40, 40});
        Walker& other = world.Add(1, {44, 40});
        world.Wall({44, 30, 45, 38});
        world.Wall({44, 43, 45, 50});
        const std::uint64_t states = attached ? kAttached : 0u;
        other.mUnit->mUnitVarDat.mUnitStates = states;
        walker.GoTo({50, 40});
        for (int step = 0; step < 20; ++step) {
          world.Step(); // the clusters are built
        }
        walker.GoTo({50, 40});
        world.Step([&] {
          if (changes) {
            other.mUnit->mUnitVarDat.mUnitStates = states ^ kAttached;
          }
        });
        logs[changes ? 1 : 0] = world.mLog;
      });
      if (!Records()) { // a record of the first search is asked before the pass
        EXPECT_EQ(counts.mAnswers, changes ? 1u : 0u);
      }
    }
    EXPECT_NE(logs[0], logs[1]) << "the state has to matter for the path";
  }
}

/**
 * The same in a crowd, where searches also stop in the middle.
 */
TEST_P(
  PathQueuePass,
  TheStatesInACrowdChangeBeforeTheTurns
)
{
  const moho::SPathPassCounts counts = ExpectSame([](World& world) {
    Crowd crowd(world, 91u);
    crowd.mGoals = Records() ? 6 : 0;
    for (int step = 0; step < 200; ++step) {
      world.Step([&] {
        for (int i = 0; i < 3; ++i) {
          ToggleAttached(*crowd.Any().mUnit);
        }
        crowd.Orders();
      });
    }
  });
  EXPECT_GT(counts.mAnswers, 3u);
  EXPECT_GT(counts.mTaken, 50u);
}

/**
 * Ground that is built on, or freed, while the passes run or after them.
 */
TEST_P(
  PathQueuePass,
  BuildingsGoUpWhileAPassRuns
)
{
  for (const bool passesEndFirst : {false, true}) {
    SCOPED_TRACE(passesEndFirst ? "after the passes" : "while they run");
    const moho::SPathPassCounts counts = ExpectSame([&](World& world) {
      Crowd crowd(world, 21u);
      crowd.mGoals = Records() ? 6 : 0;
      for (int step = 0; step < 150; ++step) {
        world.Step([&] {
          for (int i = 0; i < 2; ++i) {
            const int x = crowd.Pick(4, kMapCells - 10);
            const int z = crowd.Pick(4, kMapCells - 10);
            world.Wall({x, z, x + 3, z + 3}, crowd.Pick(0, 2) != 0);
          }
          crowd.Orders();
        }, {kBudget, kBudget, kBudget}, passesEndFirst ? EPasses::EndFirst : EPasses::RunOn);
      }
    });
    if (passesEndFirst) {
      EXPECT_GT(counts.mClusters, 5u);
      EXPECT_GT(counts.mTaken, 50u);
    }
  }
}

/**
 * A finder that is destroyed, sent elsewhere, or sent there again, between its search and the turn.
 */
TEST_P(
  PathQueuePass,
  AFinderIsDestroyedOrQueuedAgainBeforeTheTurn
)
{
  for (const bool passesEndFirst : {false, true}) {
    SCOPED_TRACE(passesEndFirst ? "after the passes" : "while they run");
    const moho::SPathPassCounts counts = ExpectSame([&](World& world) {
      Crowd crowd(world, 33u);
      crowd.mGoals = Records() ? 6 : 0;
      for (int step = 0; step < 200; ++step) {
        world.Step([&] {
          Walker& gone = crowd.Any();
          if (gone.mFinder->mIsQueuedOnPathQueue != 0u) {
            gone.NewFinder();
          }
          Walker& again = crowd.Any();
          const moho::SOCellPos goal = crowd.Cell();
          if (again.mFinder->mIsQueuedOnPathQueue != 0u) {
            again.GoTo(goal);
            if (crowd.Pick(0, 2) != 0) {
              gone.GoTo(goal); // the new finder may stand where the old one stood
            }
          }
          Walker& same = crowd.Any();
          if (same.mFinder->mIsQueuedOnPathQueue != 0u) {
            const moho::SNavGoal& to = same.mFinder->mGoal;
            same.GoTo({static_cast<std::int16_t>(to.minX), static_cast<std::int16_t>(to.minZ)});
          }
          crowd.Orders();
        }, {kBudget, kBudget, kBudget}, passesEndFirst ? EPasses::EndFirst : EPasses::RunOn);
      }
    });
    if (passesEndFirst) {
      EXPECT_GT(counts.mFinderWritten, 5u);
      EXPECT_GT(counts.mPutBack, 5u);
      EXPECT_GT(counts.mTaken, 50u);
    }
  }
}

/**
 * The searches run ahead as they are queued: each write of a finder ends that finder's search and no other's.
 */
TEST_P(
  PathQueuePass,
  AFinderKnowsItsOwnSearchRunAhead
)
{
  if (std::get<1>(GetParam())) {
    GTEST_SKIP() << "a queued search runs in a pass of its own";
  }
  for (const bool links : {false, true}) {
    SCOPED_TRACE(links ? "by its number" : "looked for among all");
    moho::sim_ParallelPathJobLinks = links;
    moho::sim_ParallelPathCheck = true;
    moho::sim_PathReplay = false;
    World world;
    std::vector<Walker*> walkers;
    for (std::int16_t i = 0; i < 6; ++i) {
      walkers.push_back(&world.Add(i % kArmies, {static_cast<std::int16_t>(20 + 3 * i), 20}));
    }
    const std::int16_t goal = NewGoal();
    const auto written = [&](const std::function<void()>& act) {
      const moho::SPathPassCounts before = moho::PATH_PassCounts();
      act();
      const moho::SPathPassCounts counts = moho::PATH_PassCounts() - before;
      EXPECT_EQ(counts.mJobMismatches, 0u);
      EXPECT_EQ(counts.mJobsFound > 0, links);
      return std::pair(counts.mJobs, counts.mJobsWritten);
    };
    using Counts = std::pair<std::uint64_t, std::uint64_t>;
    for (int phase = 0; phase < 3; ++phase) {
      world.Step([&] {
        EXPECT_EQ(
          written([&] { // in another order in each phase: the numbers of the one before are of others now
          for (std::size_t i = 0; i < walkers.size(); ++i) {
            walkers[(i + static_cast<std::size_t>(phase)) % walkers.size()]->GoTo({goal, 60});
          }
        }),
          Counts(6u, 0u)
        );
        EXPECT_EQ(
          written([&] {
          moho::PATH_AheadFinderWrite(*walkers[2]->mFinder);
          moho::PATH_AheadFinderWrite(*walkers[2]->mFinder);
        }),
          Counts(0u, 1u)
        );
        EXPECT_EQ(
          written([&] {
          walkers[4]->GoTo({goal, 61});
          walkers[2]->GoTo({goal, 61});
          walkers[4]->GoTo({goal, 62});
        }),
          Counts(3u, 2u)
        );
        EXPECT_EQ(
          written([&] { // a new finder, in the memory of the old one
          walkers[0]->NewFinder();
        }),
          Counts(0u, 1u)
        );
        EXPECT_EQ(
          written([&] {
          walkers[0]->GoTo({goal, 63});
          moho::PATH_AheadFinderWrite(*walkers[0]->mFinder);
        }),
          Counts(1u, 1u)
        );
      }, {-1, -1, -1});
      for (int step = 0; step < 40; ++step) {
        world.Step(); // the queues are served, so that the next phase starts without passes
      }
    }
  }
}

/**
 * Orders in a crowd with the finders' own searches compared at every write, then taken.
 */
TEST_P(
  PathQueuePass,
  FindersKnowTheirSearchesInACrowd
)
{
  if (std::get<1>(GetParam())) {
    GTEST_SKIP() << "a queued search runs in a pass of its own";
  }
  for (const bool check : {true, false}) {
    SCOPED_TRACE(check ? "compared" : "taken");
    moho::sim_ParallelPathCheck = check;
    const moho::SPathPassCounts counts = ExpectSame([](World& world) {
      Crowd crowd(world, 71u);
      crowd.mGoals = Records() ? 6 : 0;
      for (int step = 0; step < 150; ++step) {
        world.Step([&] {
          crowd.Orders();
          crowd.Any().NewFinder();
          Walker& again = crowd.Any();
          const moho::SOCellPos goal = crowd.Cell();
          if (again.mFinder->mIsQueuedOnPathQueue != 0u) {
            again.GoTo(goal);
          }
          moho::CSimJobStream::Get().FinishAll(); // or their turn comes before they end
        });
      }
    });
    EXPECT_GT(counts.mJobs, 50u);
    EXPECT_GT(counts.mJobsWritten, 5u);
    EXPECT_EQ(counts.mJobMismatches, 0u);
    if (check) {
      EXPECT_GT(counts.mJobsFound, 100u);
    } else {
      EXPECT_GT(counts.mJobsTaken, 10u);
    }
  }
}

/**
 * An army that doesn't come to its queue leaves it as it was, also in the middle of a search.
 */
TEST_P(
  PathQueuePass,
  AnArmyThatDoesNotComeFindsItsQueueAsItWas
)
{
  const moho::SPathPassCounts counts = ExpectSame([](World& world) {
    Crowd crowd(world, 45u);
    crowd.mGoals = Records() ? 6 : 0;
    for (int step = 0; step < 200; ++step) {
      std::vector<int> budgets(kArmies, kBudget);
      budgets[static_cast<std::size_t>(crowd.Pick(0, kArmies))] = -1;
      world.Step([&] {
        crowd.Orders();
      }, budgets);
    }
  });
  EXPECT_GT(counts.mPutBack, 10u);
  EXPECT_GT(counts.mTaken, 50u);
}

/**
 * A turn with less to spend than the pass had, or with more.
 */
TEST_P(
  PathQueuePass,
  ATurnWithAnotherBudgetThanThePass
)
{
  const moho::SPathPassCounts counts = ExpectSame([](World& world) {
    Crowd crowd(world, 57u);
    crowd.mGoals = Records() ? 6 : 0;
    for (int step = 0; step < 200; ++step) {
      std::vector<int> budgets(kArmies, kBudget);
      budgets[static_cast<std::size_t>(crowd.Pick(0, kArmies))] = crowd.Pick(1, 2 * kBudget);
      world.Step([&] {
        crowd.Orders();
      }, budgets);
    }
  });
  EXPECT_GT(counts.mBudget, 5u);
  EXPECT_GT(counts.mTaken, 50u);
}

/**
 * Two units cross the same ground to rebuild in one pass: the first search rebuilds the cluster for both, and the
 * record of each has to know it. With a wall in it later, neither old path may be handed over.
 */
TEST_P(
  PathQueuePass,
  TwoSearchesOfAPassReadTheSameNewCluster
)
{
  const std::int16_t goal = NewGoal();
  const std::uint64_t before = moho::PATH_PassCounts().mRecorded;
  std::uint64_t recorded = 0;
  std::vector<std::string> paths;
  const moho::SPathPassCounts counts = ExpectSame([&](World& world) {
    world.Wall({68, 4, 69, 42}); // a wall with a gap in the cluster at (64, 40), farther than cells are asked
    world.Wall({68, 46, 69, 100});
    Walker& first = world.Add(0, {34, 43});
    Walker& second = world.Add(0, {34, 44});
    const auto ask = [&](const bool both) {
      // Queued on a turn the army doesn't take, so that the next step's pass has them all.
      world.Step([&] {
        if (both) {
          first.GoToAfresh({goal, 43});
        }
        second.GoToAfresh({goal, 44});
      }, {-1, kBudget, kBudget});
      for (int step = 0; step < 12; ++step) {
        world.Step();
      }
    };
    ask(true); // seen once: the next ones are recorded
    world.Wall({70, 41, 71, 42});
    ask(true); // the cluster is rebuilt ahead; both are recorded
    recorded = moho::PATH_PassCounts().mRecorded - before;
    world.Wall({68, 42, 69, 46});
    paths.clear();
    const std::size_t from = world.mLog.size();
    ask(false);
    for (std::size_t i = from; i < world.mLog.size(); ++i) {
      if (world.mLog[i].starts_with("unit ")) {
        paths.push_back(world.mLog[i]);
      }
    }
    world.Wall({68, 42, 69, 46}, false);
    ask(true);
  });
  EXPECT_GE(counts.mTaken, 4u);
  EXPECT_GE(counts.mBuilt, 1u);
  EXPECT_EQ(recorded, Records() ? 2u : 0u);
  ASSERT_EQ(paths.size(), 1u);
  EXPECT_GT(paths[0].size(), 100u) << "the closed gap has to matter: " << paths[0];
}

/**
 * Units of two armies ask for the same path. The ground changes after the passes; the first army's search runs again on
 * its turn and is recorded, and that record serves the second army. The next search of that army's pass read the old
 * ground out of what the first one had rebuilt, and must not be handed over.
 */
TEST_P(
  PathQueuePass,
  ARecordServesTheFirstSearchOfAPass
)
{
  const std::int16_t goal = NewGoal();
  const moho::SPathPassCounts counts = ExpectSame([&](World& world) {
    world.Wall({68, 4, 69, 42}); // a wall with two gaps, in the clusters at (64, 40) and (64, 56)
    world.Wall({68, 46, 69, 58});
    world.Wall({68, 62, 69, 124});
    Walker& twin = world.Add(0, {34, 43});
    Walker& first = world.Add(1, {34, 43});
    Walker& second = world.Add(1, {34, 44});
    for (const std::unique_ptr<Walker>& walker : world.mWalkers) { // they stand in no one's way
      walker->mUnit->mUnitVarDat.mUnitStates = 1ull << moho::UNITSTATE_Attached;
    }
    const std::vector<int> enough(kArmies, 10 * kBudget);
    const auto ask = [&](const bool all, const std::function<void()>& afterThePasses) {
      world.Step([&] { // queued on a turn no army takes, so that the next step's passes have them all
        twin.GoToAfresh({goal, 43});
        if (all) {
          first.GoToAfresh({goal, 43});
          second.GoToAfresh({goal, 44});
        }
      }, {-1, -1, -1});
      world.Step(afterThePasses, enough);
      world.Step({}, enough);
    };
    ask(false, {}); // seen once: the twin's next search is recorded
    world.Wall({70, 41, 71, 42});
    ask(true, [&] {
      world.Wall({68, 42, 69, 46});
    });
    ask(true, {});
  });
  EXPECT_GE(counts.mTaken, 1u);
  EXPECT_GE(counts.mBuilt, 1u);
  EXPECT_GE(counts.mClusters, 1u);
}

/**
 * Records are kept and replaced on one army's turn while the passes of the others still run, on ground
 * that changes all the time. Every record is also compared with the search it stands for.
 */
TEST_P(
  PathQueuePass,
  RecordsAreReplacedWhilePassesRun
)
{
  for (const bool compared : {false, true}) {
    SCOPED_TRACE(compared ? "each record compared" : "records handed over");
    moho::sim_PathReplayCheck = compared;
    const moho::SPathPassCounts counts = ExpectSame([&](World& world) {
      Crowd crowd(world, 63u);
      crowd.mGoals = 3;
      for (int step = 0; step < 300; ++step) {
        world.Step([&] {
          crowd.Orders();
        }, {kBudget, kBudget, kBudget}, step % 2 == 0 ? EPasses::EndFirst : EPasses::RunOn);
        for (int i = 0; i < 2; ++i) { // between the steps: the passes begin on ground to rebuild
          const int x = crowd.Pick(4, kMapCells - 10);
          const int z = crowd.Pick(4, kMapCells - 10);
          world.Wall({x, z, x + 2, z + 2}, crowd.Pick(0, 2) != 0);
        }
      }
    });
    EXPECT_GT(counts.mTaken, 50u);
    EXPECT_GT(counts.mBuilt, 50u);
    if (Records()) {
      EXPECT_GT(counts.mRecorded, 10u);
      EXPECT_GT(compared ? counts.mRecordsChecked : counts.mRecordsTaken, 0u);
    }
  }
}

/**
 * sim_PathAheadExpected: the navigators ask for what their copies asked for, and get the same paths on the same turn.
 */
TEST_P(
  PathQueuePass,
  NavigatorsAskAsExpected
)
{
  moho::sim_PathAheadExpected = true;
  for (const bool compared : {false, true}) {
    SCOPED_TRACE(compared ? "each search compared" : "searches handed over");
    moho::sim_PathAheadAcrossTicksCheck = compared;
    const moho::SPathPassCounts counts = ExpectSame([](World& world) {
      Yards yards(world, 5u);
      yards.mInFormations = true;
      for (int tick = 0; tick < 800; ++tick) {
        yards.Orders();
        world.Tick();
      }
    });
    EXPECT_GT(counts.mExpected, 50u);
    EXPECT_GT(counts.mExpectedTaken, 50u);
    EXPECT_GT(counts.mExpectedKept, 50u);
    EXPECT_EQ(counts.mMismatches, 0u);
  }
}

/**
 * Between a navigator's expected search and its turn: other units' states change with no call, ground is built on,
 * navigators get another goal or go away. Each has to matter, or it tested nothing.
 */
TEST_P(
  PathQueuePass,
  WhatAnExpectedSearchReadChangesBeforeTheTurn
)
{
  moho::sim_PathAheadExpected = true;
  moho::sim_PathAheadQueued = true; // most of the reads that change belong to searches begun in their queue
  for (const bool passesEndFirst : {false, true}) {
    SCOPED_TRACE(passesEndFirst ? "after the passes" : "while they run");
    const moho::SPathPassCounts counts = ExpectSame([&](World& world) {
      Yards yards(world, 17u);
      yards.mInFormations = true;
      for (int tick = 0; tick < 1000; ++tick) {
        yards.Orders();
        const auto disturb = [&] {
          for (int i = 0; i < 2; ++i) {
            ToggleAttached(*yards.Any().mUnit);
          }
          if (yards.Pick(0, 3) == 0) {
            const moho::SOCellPos cell = yards.Any().mNavigator->mCurrentPos;
            world.Wall({cell.x + 2, cell.z - 1, cell.x + 3, cell.z + 2}, yards.Pick(0, 2) != 0);
          }
          if (yards.Pick(0, 4) == 0) {
            yards.Any().GoTo(yards.Cell());
          }
          if (yards.Pick(0, 4) == 0) {
            Strider& gone = yards.Any();
            gone.NewNavigator();
            gone.GoTo(yards.Cell());
          }
        };
        // While they run: in every other tick the turns meet running searches too.
        world.Tick(
          disturb,
          passesEndFirst    ? EPasses::EndFirst
            : tick % 2 == 0 ? EPasses::EndBeforeTheTurns
                            : EPasses::RunOn
        );
        if (tick % 2 == 0) {
          disturb();
        }
      }
    });
    EXPECT_GT(counts.mExpectedTaken, 20u);
    if (passesEndFirst) {
      EXPECT_GT(counts.mAnswers, 3u);
      EXPECT_GT(counts.mClusters, 3u);
    }
  }
}

/**
 * The answer a navigator was expected to ask for is there, and then it asks for something else in the same step, or
 * what it asked for becomes something else before its army's turn: that answer must not be handed to it. Each change
 * has to matter, or it tested nothing.
 */
TEST_P(
  PathQueuePass,
  ANavigatorAsksForSomethingElseThanExpected
)
{
  moho::sim_PathAheadExpected = true;
  moho::sim_PathAheadQueued = false; // or what it asks for instead is run ahead too, and counted as the expected one
  static moho::SNamedFootprint wide; // as the unit's own, three cells wide
  struct SChange
  {
    const char* mWhat;
    std::function<void(World&, Strider&, std::int16_t)> mChange;
    bool mGapIsFree = false;
    bool mAfterItAsked = false;
  };
  const SChange changes[] = {
    {"another goal",
     [](World&, Strider& strider, const std::int16_t goal) {
    strider.GoTo({goal, 36});
  }},
    {"from another place",
     [](World&, Strider& strider, std::int16_t) {
    strider.StandAt({40, 34});
  }},
    {"another kind of search, for which the units standing in the way count",
     [](World&, Strider& strider, std::int16_t) {
    strider.mNavigator->mPathRequestMode = 3;
  }},
    {"another kind of search, which goes by single cells around the unit",
     [](World&, Strider& strider, std::int16_t) {
    strider.mNavigator->mPathRequestMode = 3;
  },
     true},
    {"another footprint",
     [](World&, Strider& strider, std::int16_t) {
    moho::CAiPathFinder& finder = *strider.mNavigator->mPathFinder;
    moho::PATH_AheadFinderWrite(finder);
    wide = static_cast<const moho::SNamedFootprint&>(*finder.mFootprint);
    wide.mSizeX = wide.mSizeZ = 3u;
    finder.mFootprint = &wide;
  }},
    {"another cap on its cells",
     [](World& world, Strider&, std::int16_t) {
    world.SetPathCap(2);
  }},
    {"another cap after it asked",
     [](World& world, Strider&, std::int16_t) {
    world.SetPathCap(2);
  },
     false,
     true},
    {"another playable area after it asked", [](World& world, Strider&, std::int16_t) {
    world.SetPlayableArea({2, 2, 44, 120});
  }, false, true},
  };
  for (const SChange& change : changes) {
    SCOPED_TRACE(change.mWhat);
    const auto goal = static_cast<std::int16_t>(NewGoal() - 40);
    std::vector<std::string> logs[2];
    for (const bool changed : {false, true}) {
      const moho::SPathPassCounts counts = ExpectSame([&](World& world) {
        Strider& strider = world.AddStrider(0, {40, 40});
        // In the gap of a wall, one cell wide, or beside it.
        world.AddStrider(1, {44, static_cast<std::int16_t>(change.mGapIsFree ? 60 : 40)});
        world.Wall({44, 30, 45, 40});
        world.Wall({44, 41, 45, 50});
        strider.GoTo({goal, 40});
        world.Step([&] {
          if (changed && !change.mAfterItAsked) {
            change.mChange(world, strider, goal);
          }
          strider.Think();
          if (changed && change.mAfterItAsked) {
            change.mChange(world, strider, goal);
          }
        });
        for (int step = 0; step < 3; ++step) {
          world.Step([&] {
            strider.Think();
          });
        }
        logs[changed ? 1 : 0] = world.mLog;
      });
      EXPECT_EQ(counts.mExpected, 1u);
      EXPECT_EQ(counts.mExpectedTaken, changed ? 0u : 1u);
      EXPECT_EQ(counts.mExpectedOther, changed && !change.mAfterItAsked ? 1u : 0u);
    }
    EXPECT_NE(logs[0], logs[1]);
  }
}

/**
 * sim_PathWorkLater: a queue whose search still runs is served after later armies' steps, with the same paths and the
 * same checksum.
 */
TEST_P(
  PathQueueLater,
  AQueueWaitsForItsSearch
)
{
  for (const bool compared : {false, true}) {
    SCOPED_TRACE(compared ? "answers compared" : "as in a game");
    moho::sim_PathWorkLaterCheck = compared;
    const moho::SPathPassCounts counts = ExpectSame([](World& world) {
      Yards yards(world, 29u);
      for (int tick = 0; tick < 400; ++tick) {
        yards.Orders();
        world.TickArmyByArmy({}, tick % 4 == 0 ? EWorkers::BeginAfterTheFirstTurn : EWorkers::Free);
      }
    });
    EXPECT_GT(counts.mLater, compared ? 50u : 0u); // as in a game, a queue waits only for a search that still runs
    EXPECT_EQ(counts.mLaterMismatches, 0u);
  }
}

/**
 * While queues wait, the armies after them change what the searches read, give their units other goals and remove some:
 * the queues are served before that.
 */
TEST_P(
  PathQueueLater,
  WhatAWaitingQueueReadsIsAboutToChange
)
{
  for (const bool compared : {false, true}) {
    SCOPED_TRACE(compared ? "answers compared" : "as in a game");
    moho::sim_PathWorkLaterCheck = compared;
    const moho::SPathPassCounts counts = ExpectSame([](World& world) {
      Yards yards(world, 31u);
      for (int tick = 0; tick < 600; ++tick) {
        yards.Orders();
        world.TickArmyByArmy([&](const int army) {
          if (army == 0) {
            return;
          }
          switch (yards.Pick(0, 12)) {
          case 0:
          case 1: {
            std::uint64_t& states = yards.Any().mUnit->mUnitVarDat.mUnitStates;
            moho::SIM_SharedWrite(states, states ^ (1ull << moho::UNITSTATE_Attached));
            break;
          }
          case 2: {
            const moho::SOCellPos cell = yards.Any().mNavigator->mCurrentPos;
            world.Wall({cell.x + 2, cell.z - 1, cell.x + 3, cell.z + 2}, yards.Pick(0, 2) != 0);
            break;
          }
          case 3:
            yards.Any().GoTo(yards.Cell());
            break;
          case 4: {
            Strider& gone = yards.Any();
            gone.NewNavigator();
            gone.GoTo(yards.Cell());
            break;
          }
          default:
            break;
          }
        }, tick % 4 == 0 ? EWorkers::BeginAfterTheFirstTurn : EWorkers::Free);
      }
    });
    EXPECT_GT(counts.mLater, compared ? 50u : 0u);
    EXPECT_EQ(counts.mLaterMismatches, 0u);
  }
}

namespace
{
  /**
   * What a queue writes about a unit, read as it lies in memory.
   */
  [[nodiscard]] std::string PathResults(
    const Strider& strider
  )
  {
    const moho::CAiPathNavigator& navigator = *strider.mNavigator;
    std::string line = "state " + std::to_string(navigator.mState) + " states " +
      std::to_string(strider.mUnit->mUnitVarDat.mUnitStates) + " target " + std::to_string(navigator.mTargetPos.x) +
      ',' + std::to_string(navigator.mTargetPos.z) + " finder " +
      std::to_string(navigator.mPathFinder->mIsQueuedOnPathQueue) + " path";
    for (const moho::SOCellPos* cell = navigator.mPath.start; cell != navigator.mPath.finish; ++cell) {
      line += ' ' + std::to_string(cell->x) + ',' + std::to_string(cell->z);
    }
    return line;
  }

  /**
   * The world the script function below looks at.
   */
  World* sScriptWorld = nullptr;

  /**
   * An engine function for scripts: it reads the units and serves no queue itself.
   */
  int ScriptReadsTheUnits(
    lua_State* const state
  )
  {
    std::string all;
    for (const std::unique_ptr<Strider>& strider : sScriptWorld->mStriders) {
      all += PathResults(*strider) + '\n';
    }
    lua_pushstring(state, all.c_str());
    return 1;
  }

  /**
   * The game's navigator around the path navigator of a unit, for its getters.
   */
  class NavigatorOf
  {
  public:
    explicit NavigatorOf(
      const Strider& strider
    )
    {
      mNavigator.mUnit = strider.mUnit.get();
      mNavigator.mPathNavigator = strider.mNavigator.get();
    }

    ~NavigatorOf()
    {
      mNavigator.mPathNavigator = nullptr;
      mNavigator.mUnit = nullptr;
    }

    [[nodiscard]] const moho::IAiNavigator& Get() const
    {
      return mNavigator;
    }

  private:
    moho::CAiNavigatorLand mNavigator;
  };

  /**
   * A way a later army's tick reaches what a waiting queue still has to write.
   */
  struct SReader
  {
    const char* mName;
    std::function<void(World&, Yards&)> mRead;
  };

  /**
   * The first search of a new thread, which asks for the memory that the thread's later ones use again. The program has
   * none, and gets back a block at a time. In the simulation (`ends`) the game ends at that request; on a worker that
   * works ahead the search is left out, and one with enough memory finds its way.
   */
  [[noreturn, maybe_unused]] void SearchOnANewThreadWithoutMemory(
    const bool ends
  )
  {
    World world;
    Walker& walker = world.Add(0, {8, 8});
    const auto search = [&walker] {
      int budget = 2000;
      walker.mFinder->mAnchorCell = {8u, 8u};
      walker.mFinder->mSearchType = moho::AIPATHSEARCH_Leader;
      walker.mFinder->SetGoal(moho::SNavGoal(moho::SOCellPos{100, 100}));
      walker.mUnit->ArmyRef->PathFinder->WorkImmediate(budget, *walker.mFinder);
    };
    search(); // the map's clusters, and all that is made once in a program
    const std::string path = world.mLog.back();
    (void)scfa::SetDieHandler([](const char* const message) {
      std::fprintf(stderr, "ended: %s\n", message);
      std::fflush(stderr);
      std::_Exit(9);
    });

    std::thread([&] {
      // Of all that such a search asks for, only what it keeps for the thread's next ones is as large.
      constexpr std::size_t kKept = 4096 * 12;
      bool refused = false;
      NoMemoryLeft none(32768); // what is smaller the heap may still have: Android's has more blocks than fit its list
      if (!none.Holds()) {
        std::_Exit(3);
      }
      for (bool found = false; !found;) {
        try {
          const scfa::MayBeRefused ahead(scfa::RefusableRequest::WorkAhead);
          search();
          found = true;
        } catch (const scfa::MemoryRefused& refusal) {
          refused = refused || refusal.Bytes() >= kKept;
          std::fprintf(stderr, "REFUSED %zu\n", refusal.Bytes());
        }
        if (refused && ends) {
          const scfa::RefusalEndsGame simulation;
          search();
        }
        if (!found && !none.GiveBackOne()) {
          std::_Exit(4);
        }
      }
      if (!refused) {
        std::_Exit(5); // it tested nothing
      }
    }).join();
    std::_Exit(world.mLog.back() == path ? 0 : 6);
  }
} // namespace

// While queues wait, scripts and tasks of the armies after them read what the queues write: the queues are served
// before that. With the check every queue waits as long as nothing serves it, however fast its searches are.
TEST_P(
  PathQueueLater,
  WhatAWaitingQueueWritesIsRead
)
{
  LuaPlus::LuaState lua{LuaPlus::LuaState::LIB_BASE};
  lua_State* const L = lua.GetCState();
  lua_register(L, "ReadTheUnits", &ScriptReadsTheUnits);
  const SReader readers[] = {
    {"a script's engine function",
     [&](World& world, Yards&) {
    sScriptWorld = &world;
    constexpr std::string_view kScript = "return ReadTheUnits()";
    ASSERT_EQ(luaL_loadbuffer(L, kScript.data(), kScript.size(), "=test"), 0);
    ASSERT_EQ(LuaCallProtected(L, 0, 1), 0);
    world.mLog.emplace_back(lua_tostring(L, -1));
    lua_pop(L, 1);
  }},
    {"the unit states",
     [](World& world, Yards&) {
    std::string line = "states";
    for (const std::unique_ptr<Strider>& strider : world.mStriders) {
      for (const moho::EUnitState state :
           {moho::UNITSTATE_PathFinding, moho::UNITSTATE_ProblemGettingToGoal, moho::UNITSTATE_NeedToTerminateTask}) {
        line += strider->mUnit->IsUnitState(state) ? " 1" : " 0";
      }
    }
    world.mLog.push_back(line);
  }},
    {"whether a navigator has a path",
     [](World& world, Yards&) {
    std::string line = "paths";
    for (const std::unique_ptr<Strider>& strider : world.mStriders) {
      line += NavigatorOf(*strider).Get().HasGoodPath() ? " 1" : " 0";
    }
    world.mLog.push_back(line);
  }},
    {"a navigator's target",
     [](World& world, Yards&) {
    std::string line = "targets";
    for (const std::unique_ptr<Strider>& strider : world.mStriders) {
      const Vector3f target = NavigatorOf(*strider).Get().GetCurrentTargetPos();
      line += ' ' + std::to_string(target.x) + ',' + std::to_string(target.z);
    }
    world.mLog.push_back(line);
  }},
    {"a navigator's path",
     [](World& world, Yards&) {
    std::string line = "cells";
    for (const std::unique_ptr<Strider>& strider : world.mStriders) {
      line += ' ' + std::to_string(NavigatorOf(*strider).Get().GetNavPath()->CountInt());
    }
    world.mLog.push_back(line);
  }},
    {"a search that runs at once", [](World& world, Yards& yards) {
    // Each navigator is made for one question, as in the game. Whoever comes first pays for a cluster both need, and
    // these searches have little to spend.
    world.Set("path_MaxInstantWorkUnits", 60);
    for (int i = 0; i < 8; ++i) {
      const Strider& strider = yards.Any();
      const moho::SOCellPos goal = yards.Cell();
      moho::CAiPathNavigator navigator(strider.mUnit.get());
      navigator.SetCurrentPosition(strider.mUnit->GetPosition());
      Vector3f target = Vector3f::Zero();
      const bool can = navigator.CanPathTo(moho::SAiNavigatorGoal(goal), &target);
      world.mLog.push_back(
        std::string(can ? "can" : "can't") + ' ' + std::to_string(target.x) + ',' + std::to_string(target.z)
      );
    }
  }},
  };
  moho::sim_PathWorkLaterCheck = true;
  for (const SReader& reader : readers) {
    SCOPED_TRACE(reader.mName);
    const moho::SPathPassCounts counts = ExpectSame([&](World& world) {
      Yards yards(world, 37u);
      for (int tick = 0; tick < 200; ++tick) {
        yards.Orders();
        const moho::SOCellPos cell = yards.Cell();
        world.Wall({cell.x, cell.z, cell.x + 1, cell.z + 3}, yards.Pick(0, 2) != 0); // clusters to rebuild
        world.TickArmyByArmy([&](const int army) {
          if (army != 0 && yards.Pick(0, 3) == 0) {
            reader.mRead(world, yards);
          }
        });
      }
    });
    EXPECT_GT(counts.mLater, 50u);
    EXPECT_EQ(counts.mLaterMismatches, 0u);
  }
}

/**
 * A script whose engine functions only read goes on beside the passes. Any other engine function, and with the switch
 * off these as well, waits until they have ended. In every other tick the first army's script meets passes that no
 * worker has begun yet, and they end before its turn.
 */
TEST_P(
  PathQueuePass,
  AScriptThatOnlyReadsEndsNoPass
)
{
  LuaPlus::LuaState lua{LuaPlus::LuaState::LIB_BASE};
  lua_State* const L = lua.GetCState();
  lua_register(L, "ReadTheUnits", &ScriptReadsTheUnits);
  lua_setgcthreshold(L, 1 << 20); // a collection ends the passes as well, and none comes below 1 GB
  lua_register(L, "HasTarget", &moho::cfunc_UnitWeaponHasTarget);
  lua_register(L, "GetBrain", &moho::cfunc_CPlatoonGetBrain);
  lua_register(L, "GetFuelRatio", &moho::cfunc_UnitGetFuelRatio);
  lua_register(L, "IsDestroyed", &moho::cfunc_IsDestroyed);
  lua_register(L, "BeenDestroyed", &moho::cfunc_EntityBeenDestroyed);
  struct SCall
  {
    const char* mFunction;
    bool mSwitch;
    bool mEndsPasses;
    bool mSucceeds = true;
  };
  for (const SCall& call : {
         SCall{"HasTarget", true, false, false},
         SCall{"GetBrain", true, false, false},
         SCall{"GetFuelRatio", true, false, false},
         SCall{"IsDestroyed", true, false},
         SCall{"BeenDestroyed", true, false, false},
         SCall{"ReadTheUnits", true, true},
         SCall{"HasTarget", false, true},
       }) {
    SCOPED_TRACE(std::string(call.mFunction) + (call.mSwitch ? "" : " with the switch off"));
    moho::sim_PathAheadReadingCalls = call.mSwitch;
    const moho::SPathPassCounts counts = ExpectSame([&](World& world) {
      sScriptWorld = &world;
      Yards yards(world, 41u);
      world.SetBudget(200); // searches go on over several ticks, so there are passes
      for (int tick = 0; tick < 600; ++tick) {
        yards.Orders();
        world.TickArmyByArmy([&](const int army) {
          // Nothing is given to the functions that want an object: they say so, which the script takes.
          const std::string script = std::string("return tostring(pcall(") + call.mFunction + ", nil))";
          ASSERT_EQ(luaL_loadbuffer(L, script.data(), script.size(), "=test"), 0);
          ASSERT_EQ(LuaCallProtected(L, 0, 1), 0);
          if (army == 0) {
            world.mLog.emplace_back(lua_tostring(L, -1));
          }
          lua_pop(L, 1);
        }, tick % 2 == 0 ? EWorkers::EndAfterTheFirstCall : EWorkers::Free);
      }
    });
    EXPECT_GT(counts.mTaken, 50u);
    if (call.mEndsPasses) {
      EXPECT_EQ(counts.mReadingCalls, 0u);
      EXPECT_GT(counts.mSettles, 20u);
    } else {
      EXPECT_GT(counts.mReadingCalls, 20u);
      if (call.mSucceeds) { // the handler of an error is an engine function that isn't let through
        EXPECT_LT(counts.mSettles, 20u);
      }
    }
  }
}

/**
 * The search of a unit that favours water may end with another footprint for it, which the steering of later armies'
 * units reads: its queue is served on its turn.
 */
TEST_P(
  PathQueueLater,
  AUnitThatFavoursWaterIsNotLeftWaiting
)
{
  moho::sim_PathWorkLaterCheck = true;
  for (const bool water : {false, true}) {
    SCOPED_TRACE(water ? "units that favour water" : "other units");
    const moho::SPathPassCounts counts = ExpectSame([&](World& world) {
      Yards yards(world, 29u);
      if (water) {
        world.FavourWater();
      }
      for (int tick = 0; tick < 200; ++tick) {
        yards.Orders();
        world.TickArmyByArmy();
      }
    });
    if (water) {
      EXPECT_EQ(counts.mLater, 0u);
    } else {
      EXPECT_GT(counts.mLater, 50u);
    }
  }
}

// Searches that can only run to their cap end there at once: same paths, same budget, whatever is built and whoever
// stands in the way meanwhile, and whether the clusters were all rebuilt.
TEST_P(
  PathQueuePass,
  ASearchThatCanOnlyRunToItsCapEndsThere
)
{
  for (const bool quiet : {true, false}) {
    SCOPED_TRACE(quiet ? "a quiet map" : "a busy map");
    const moho::SPathCapCounts counts = ExpectSameCapped([&](World& world) {
      Shut shut(world, quiet ? 3u : 4u);
      for (int step = 0; step < 160; ++step) {
        shut.Step([&] {
          if (quiet) {
            return;
          }
          if (shut.Pick(0, 3) == 0) {
            ToggleAttached(*shut.mPosts[static_cast<std::size_t>(shut.Pick(0, 4))]->mUnit);
          }
          if (shut.Pick(0, 6) == 0) { // often far from every search
            const int x = shut.Pick(4, kMapCells - 10);
            const int z = shut.Pick(4, kMapCells - 10);
            world.Wall({x, z, x + 2, z + 2}, shut.Pick(0, 2) != 0);
          }
        }, quiet || shut.Pick(0, 4) != 0 ? 1 << 20 : 20);
      }
    }, Records());
    EXPECT_GT(counts.mSearches, quiet ? 40u : 15u);
    EXPECT_GT(counts.mExpansions, quiet ? 8000u : 3000u);
  }
}

/**
 * A turn that pays for the whole search, for all but its end, or for one step more or less.
 */
TEST_P(
  PathQueuePass,
  ABudgetThatJustCoversTheCap
)
{
  for (int budget = 399; budget <= 403; ++budget) {
    SCOPED_TRACE(budget);
    const auto play = [budget](World& world) {
      Shut shut(world, 3u);
      world.SetBudget(budget);
      for (int round = 0; round < 6; ++round) {
        world.RebuildClusters(1 << 20);
        world.mWalkers.front()->GoToAfresh(shut.mGoals[static_cast<std::size_t>(round % 3)]);
        for (int step = 0; step < 3; ++step) {
          world.Step({}, {budget, budget, budget});
        }
      }
    };
    const moho::SPathCapCounts counts = ExpectSameCapped(play, Records());
    EXPECT_EQ(counts.mSearches != 0u, budget > 401);
  }
}

/**
 * A search ended early rests on every cluster being rebuilt: one dirtied far away before its turn refuses the pass and
 * the record, as the whole search might have come there and paid for it.
 */
TEST_P(
  PathQueuePass,
  AClusterFarAwayIsDirtiedBeforeTheTurn
)
{
  const auto play = [](World& world) {
    Shut shut(world, 3u);
    Walker& walker = *world.mWalkers.front();
    for (int round = 0; round < 12; ++round) {
      world.RebuildClusters(1 << 20);
      walker.GoToAfresh(shut.mGoals[static_cast<std::size_t>(round % 2)]);
      world.Step([&] {
        const int x = 8 + round * 9;
        world.Wall({x, 104, x + 3, 107}); // the searches come there only near their end, if at all
      }, {900, 900, 900});
      world.Step({}, {900, 900, 900});
    }
  };
  (void)ExpectSameCapped(play, Records());
}

/**
 * Once the door is shut and its clusters are rebuilt, the same search runs out of cells and pays for fewer steps: a
 * record of the one before must not answer.
 */
TEST_P(
  PathQueuePass,
  ADoorTheSearchNeverSawIsShut
)
{
  const int own = Halves::OwnCells();
  const moho::SPathCapCounts counts = ExpectSameCapped([own](World& world) {
    Halves halves(world, own + 80);
    for (int round = 0; round < 10; ++round) {
      if (round == 6) {
        world.Wall(Halves::kDoor);
      }
      halves.Search();
    }
  }, Records());
  EXPECT_GE(counts.mSearches, 1u);
}

/**
 * A search that runs out of cells just before its cap must not be ended as one that gets there.
 */
TEST_P(
  PathQueuePass,
  ACapAroundTheNumberOfCells
)
{
  moho::SPathCapCounts all;
  const int own = Halves::OwnCells();
  for (int cap = own - 40; cap < own + 40; cap += 4) {
    SCOPED_TRACE(cap);
    const moho::SPathCapCounts counts = ExpectSameCapped([cap](World& world) {
      Halves halves(world, cap);
      world.Wall(Halves::kDoor);
      halves.Search();
      halves.Search();
    }, Records());
    all.mSearches += counts.mSearches;
  }
  EXPECT_GE(all.mSearches, 4u);
}

/**
 * The goal is at the end of a corridor behind the wall, and units stand in all of it. They leave after the pass, and a
 * search that had not come to the corridor yet would get there through the door.
 */
TEST_P(
  PathQueuePass,
  UnitsTheSearchNeverMetLeave
)
{
  const int own = Halves::OwnCells();
  int arrives = 0;
  moho::SPathCapCounts all;
  for (int cap = own + 40; cap <= own + 100; cap += 20) {
    SCOPED_TRACE(cap);
    const moho::SPathCapCounts counts = ExpectSameCapped([&](World& world) {
      Halves halves(world, cap);
      world.Wall({65, 88, 81, 100});
      world.Wall({65, 101, 81, 112});
      world.Wall({65, 100, 66, 101});
      std::vector<Walker*> posts;
      for (int x = 66; x < 72; ++x) {
        posts.push_back(&world.Add(1, {static_cast<std::int16_t>(x), 100}));
      }
      const auto toggle = [&posts] {
        for (Walker* const post : posts) {
          ToggleAttached(*post->mUnit);
        }
      };
      const moho::SOCellPos goal{66, 100};
      halves.Search({}, goal);
      halves.Search(toggle, goal);
      halves.Search(toggle, goal);
      for (const std::string& line : world.mLog) {
        arrives += line.starts_with("unit 0 gets") ? 1 : 0;
      }
    }, Records());
    all.mSearches += counts.mSearches;
  }
  EXPECT_GT(arrives, 0);
  EXPECT_GE(all.mSearches, 1u);
}

/**
 * A unit inside a ring of goal cells: between two turns the ring is built over, with some of its cells open in the
 * search already. The search still ends at one of them, if it comes there before its cap.
 */
TEST_P(
  PathQueuePass,
  AnOpenGoalCellIsBuiltOver
)
{
  int arrives = 0;
  for (int budget = 220; budget <= 252; budget += 8) { // a goal cell is open from 228 on
    const int nextTry = (budget / 32 + 1) * 32;
    for (const int left : {36, 64}) {
      SCOPED_TRACE(testing::Message() << "budget " << budget << ", left " << left);
      (void)ExpectSameCapped([&](World& world) {
        constexpr scfa::Rect2i kRing{50, 50, 71, 71};
        world.SetBudget(budget);
        world.SetPathCap(nextTry + left);
        world.Set("path_UnreachableTimeoutSearchSteps", nextTry + left);
        world.RebuildClusters(1 << 20);
        moho::SNavGoal goal(moho::SOCellPos{60, 60});
        goal.mPos1 = kRing;
        goal.mPos2 = {kRing.x0 + 1, kRing.z0 + 1, kRing.x1 - 1, kRing.z1 - 1};
        world.Add(0, {60, 60}).GoTo(goal);
        world.Step({}, {budget, budget, budget});
        const bool going = world.mWalkers.front()->mFinder->mIsQueuedOnPathQueue != 0u;
        world.Wall({kRing.x0, kRing.z0, kRing.x1, kRing.z0 + 1});
        world.Wall({kRing.x0, kRing.z1 - 1, kRing.x1, kRing.z1});
        world.Wall({kRing.x0, kRing.z0 + 1, kRing.x0 + 1, kRing.z1 - 1});
        world.Wall({kRing.x1 - 1, kRing.z0 + 1, kRing.x1, kRing.z1 - 1});
        world.RebuildClusters(1 << 20);
        world.SetBudget(1000);
        world.Step({}, {1000, 1000, 1000});
        for (const std::string& line : world.mLog) {
          arrives += going && line.starts_with("unit 0 gets") ? 1 : 0;
        }
      }, Records());
    }
  }
  EXPECT_GT(arrives, 0);
}

/**
 * A cluster that is marked after the pass, in a place where the whole search would come and pay for the rebuild.
 */
TEST_P(
  PathQueuePass,
  AClusterBeyondTheSearchIsDirtiedBeforeTheTurn
)
{
  const int own = Halves::OwnCells();
  const moho::SPathCapCounts counts = ExpectSameCapped([own](World& world) {
    Halves halves(world, own + 80);
    for (int place = 0; place < 32; ++place) {
      const int x = 6 + place % 8 * 16;
      const int z = 12 + place / 8 * 32;
      halves.Search([&] {
        world.Wall({x, z, x + 1, z + 1});
      });
    }
  }, Records());
  EXPECT_GE(counts.mSearches, 1u);
}

/**
 * A write that says nothing is what sim_PathWorkLaterCheck is for: it has to see one.
 */
TEST_P(
  PathQueueLater,
  AChangeNobodySpokeOfIsSeenByTheCheck
)
{
  moho::sim_PathWorkLaterCheck = true;
  const std::uint64_t before = moho::PATH_PassCounts().mLaterMismatches;
  World world;
  Yards yards(world, 29u);
  for (int tick = 0; tick < 200; ++tick) {
    yards.Orders();
    world.TickArmyByArmy([&](const int army) {
      if (army == 1) {
        for (const std::unique_ptr<Strider>& strider : world.mStriders) {
          ToggleAttached(*strider->mUnit);
        }
      }
    });
  }
  EXPECT_GT(moho::PATH_PassCounts().mLaterMismatches, before);
}

/**
 * A search asks for memory at many places; a new thread's first one asks for more than its later ones.
 */
TEST(
  PathFirstSearchDeathTest,
  WithoutMemoryItEndsAsAnyRequest
)
{
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || SCFA_PLATFORM_MACOS
  GTEST_SKIP() << "cannot work here: a sanitizer needs memory of its own for each block, and macOS keeps to no limit";
#else
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
    SearchOnANewThreadWithoutMemory(true),
    ::testing::ExitedWithCode(9),
    "ended: The system gave no memory: .+ bytes were asked for"
  );
  EXPECT_EXIT(SearchOnANewThreadWithoutMemory(false), ::testing::ExitedWithCode(0), "");
#endif
}

#endif // SCFA_ARCH_64BIT
