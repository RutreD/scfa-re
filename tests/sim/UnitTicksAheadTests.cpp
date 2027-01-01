// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Ticks of ground units, hovering units and aircraft computed on the workers before the units' turns
// (sim_UnitTicksAhead, src/moho/unit/UnitTickAhead.h): a tick written back in its turn leaves what the ordinary one
// leaves, and one that read something changed since is dropped. Each such change is also made with its note left out,
// as if someone forgot it: the check mode has to see it.

#include "scfa/core/reflection/Reflection.h"

#if SCFA_ARCH_64BIT

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "UnitTickWorld.h"
#include "lua/LuaObject.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/ai/CAiNavigatorAir.h"
#include "moho/ai/CAiPathSpline.h"
#include "moho/ai/CAiSteeringImpl.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/animation/PoseJobs.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/script/CScriptObject.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimBlockLane.h"
#include "moho/sim/SimSharedField.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/UnitTickAhead.h"
#include "moho/unit/UnitTickCapture.h"
#include "moho/unit/UnitTickCompute.h"
#include "moho/unit/UnitTickPlace.h"
#include "moho/unit/UnitTickStamps.h"
#include "moho/unit/core/UnitWeapon.h"

namespace moho
{
  extern bool sim_CategoryCallInPlace; // SimLuaFunctions.cpp
} // namespace moho

namespace
{
  using namespace unit_tick_world;

  class StandingNavigator final : public moho::IAiNavigator
  {
  public:
    moho::Unit* GetUnit() override
    {
      return nullptr;
    }
    void SetGoal(
      const moho::SAiNavigatorGoal&
    ) override
    {}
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
    Vector3f GetCurrentTargetPos() const override
    {
      return {};
    }
    Vector3f GetGoalPos() const override
    {
      return {};
    }
    moho::EAiNavigatorStatus GetStatus() const override
    {
      return moho::AINAVSTATUS_Steering;
    }
    bool HasGoodPath() const override
    {
      return true;
    }
    bool FollowingLeader() const override
    {
      return mAircraft != nullptr &&
        moho::CAiNavigatorAir::FollowsLeader(*mAircraft, mAircraft->mInfoCache.mFormationLeadRef.GetObjectPtr());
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
      Vector3f*,
      const moho::SAiNavigatorGoal&
    ) const override
    {
      return true;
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

    const moho::Unit* mAircraft = nullptr; // whose navigator it is, or none for a unit on the ground
  };

  /**
   * The second unit, guarded in formation by the first.
   */
  struct GuardScene
  {
    explicit GuardScene(
      World& world
    )
      : first(*world.first->unit)
      , second(*world.second->unit)
    {
      formation = new (storage.bytes) moho::CAiFormationInstance();
      formation->mCommandType = moho::EUnitCommandType::UNITCOMMAND_Guard;
      formation->mUnits.push_back(moho::WeakPtr<moho::IUnit>(&first));
      moho::SOffsetInfo group;
      group.mSpeed = 4.0f;
      group.mUnitOffsets[first.GetEntityId()].mUnit.Set(&first);
      formation->mOffsetInfo[0].push_back(group);
      first.AiNavigator = &navigator;
      first.GuardedUnitRef.Set(&second);
      second.GuardFormation = formation;
    }
    ~GuardScene()
    {
      second.GuardFormation = nullptr;
      first.GuardedUnitRef.Set(nullptr);
      first.AiNavigator = nullptr;
      formation->CFormationInstance::~CFormationInstance(); // the whole one leaves a formation database, too
    }

    moho::Unit& first;
    moho::Unit& second;
    World::Zeroed<moho::CAiFormationInstance> storage;
    moho::CAiFormationInstance* formation = nullptr;
    StandingNavigator navigator;
  };

  /**
   * Both units guard `guarded` in one formation, which lies where another one was before.
   */
  struct SharedGuardScene
  {
    SharedGuardScene(
      World& world,
      moho::Unit& guardedUnit
    )
      : units{world.first->unit.get(), world.second->unit.get()}
      , guarded(guardedUnit)
      , formation(new (memory) moho::CAiFormationInstance())
    {
      formation->mCommandType = moho::EUnitCommandType::UNITCOMMAND_Guard;
      moho::SOffsetInfo group;
      group.mSpeed = 4.0f;
      for (moho::Unit* const unit : units) {
        formation->mUnits.push_back(moho::WeakPtr<moho::IUnit>(unit));
        group.mUnitOffsets[unit->GetEntityId()].mUnit.Set(unit);
        unit->AiNavigator = &navigator;
        unit->GuardedUnitRef.Set(&guarded);
      }
      formation->mOffsetInfo[0].push_back(group);
      guarded.GuardFormation = formation;
    }
    ~SharedGuardScene()
    {
      guarded.GuardFormation = nullptr;
      for (moho::Unit* const unit : units) {
        unit->GuardedUnitRef.Set(nullptr);
        unit->AiNavigator = nullptr;
      }
      formation->CFormationInstance::~CFormationInstance(); // the whole one leaves a formation database, too
      moho::SimBlockLane::FreeObject(memory);
    }

    std::array<moho::Unit*, 2> units;
    moho::Unit& guarded;
    void* memory = std::memset(
      moho::SimBlockLane::AllocateObject(sizeof(moho::CAiFormationInstance)),
      0,
      sizeof(moho::CAiFormationInstance)
    );
    moho::CAiFormationInstance* formation;
    StandingNavigator navigator;
  };

  /**
   * The first unit, an aircraft, and the second, on the ground, move in one formation, each in a group of its own. With
   * `farGroupFirst` a ground group far from both comes before the second unit's.
   */
  struct MixedFormationScene
  {
    MixedFormationScene(
      World& world,
      const bool overlap,
      const bool farGroupFirst
    )
      : aircraft(*world.first->unit)
      , ground(*world.second->unit)
      , formation(new (memory) moho::CAiFormationInstance())
    {
      moho::SimBlockLane::SetNumber(formation, 1u);
      formation->mCommandType = moho::EUnitCommandType::UNITCOMMAND_FormMove;
      if (farGroupFirst) {
        moho::SOffsetInfo apart;
        apart.mCenter.x = 200.0f;
        formation->mOffsetInfo[formation->GetLayer(&ground)].push_back(apart);
      }
      for (moho::Unit* const unit : {&aircraft, &ground}) {
        formation->mUnits.push_back(moho::WeakPtr<moho::IUnit>(unit));
        moho::SOffsetInfo group;
        group.mSpeed = 4.0f;
        moho::SUnitOffsetInfo& slot = group.mUnitOffsets[unit->GetEntityId()];
        slot.mUnit.Set(unit);
        slot.mLeaderPriority = 1;
        const std::int32_t layer = formation->GetLayer(unit);
        group.mCenter.x = layer == 0 && !overlap ? 100.0f : 0.0f;
        formation->mOffsetInfo[layer].push_back(group);
      }
      aircraft.AiNavigator = &navigator;
      aircraft.GuardedUnitRef.Set(&ground); // the shortest way to a formation without an order
      ground.GuardFormation = formation;
    }
    ~MixedFormationScene()
    {
      ground.GuardFormation = nullptr;
      aircraft.GuardedUnitRef.Set(nullptr);
      aircraft.AiNavigator = nullptr;
      formation->CFormationInstance::~CFormationInstance(); // the whole one leaves a formation database, too
      moho::SimBlockLane::FreeObject(memory);
    }

    moho::Unit& aircraft;
    moho::Unit& ground;
    void* memory = std::memset(
      moho::SimBlockLane::AllocateObject(sizeof(moho::CAiFormationInstance)),
      0,
      sizeof(moho::CAiFormationInstance)
    );
    moho::CAiFormationInstance* formation;
    StandingNavigator navigator;
  };

  /**
   * The first unit with its steering and an order (without one a new goal shows in the unit's own values).
   */
  struct SteeringScene
  {
    explicit SteeringScene(
      World& world
    )
      : unit(*world.first->unit)
      , queue(world.first->queue)
      , steering(&unit, &world.first->motion, moho::LAYER_Land)
    {
      unit.AiSteering = &steering;
      moho::WeakPtr<moho::CUnitCommand> link;
      link.Set(reinterpret_cast<moho::CUnitCommand*>(command->bytes));
      queue.mCommandVec.push_back(link);
      queue.MarkNeedsRefresh();
    }
    ~SteeringScene()
    {
      steering.Stop();
      unit.AiSteering = nullptr;
      queue.mCommandVec.clear();
      queue.MarkNeedsRefresh();
    }

    moho::Unit& unit;
    moho::CUnitCommandQueue& queue;
    std::unique_ptr<World::Zeroed<moho::CUnitCommand>> command = std::make_unique<World::Zeroed<moho::CUnitCommand>>();
    moho::CAiSteeringImpl steering;
  };

  /**
   * The first unit with two weapons its body turns for: one that reaches all around, aimed at `target`, and one that
   * has to face what it is aimed at.
   */
  struct BodyWeapons
  {
    BodyWeapons(
      World& world,
      moho::Entity& target
    )
      : unit(*world.first->unit)
    {
      blueprints[0].SlavedToBodyArcRange = 360.0f;
      blueprints[1].SlavedToBodyArcRange = 30.0f;
      for (moho::RUnitBlueprintWeapon& blueprint : blueprints) {
        blueprint.SlavedToBody = 1u;
        auto* const weapon = new moho::UnitWeapon();
        weapon->mWeaponBlueprint = &blueprint;
        weapon->mUnit = &unit;
        attacker.mWeapons.push_back(weapon); // which deletes it
      }
      moho::CAiTarget& aim = attacker.mWeapons[0]->mTarget;
      aim.targetType = moho::EAiTargetType::AITARGET_Entity;
      aim.targetEntity.ResetFromObject(&target);
      attacker.mUnit = &unit;
      unit.AiAttacker = &attacker;
    }
    ~BodyWeapons()
    {
      unit.AiAttacker = nullptr;
    }

    /**
     * Aims the second weapon at the ground beside the unit, a quarter turn away.
     */
    void AimSecondAside()
    {
      moho::CAiTarget& aim = attacker.mWeapons[1]->mTarget;
      aim.targetType = moho::EAiTargetType::AITARGET_Ground;
      aim.position = unit.GetPosition();
      aim.position.x += 10.0f;
    }

    moho::Unit& unit;
    std::array<moho::RUnitBlueprintWeapon, 2> blueprints;
    moho::CAiAttackerImpl attacker;
  };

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

  class UnitTicksAhead : public ::testing::Test
  {
  protected:
    UnitTicksAhead()
    {
      SetUpGroundBlueprint(mBlueprint);
      moho::sim_Workers = 2;
      moho::sim_UnitTicksAhead = true;
      moho::sim_UnitTicksAheadCheck = true;
      moho::sim_UnitTicksAheadMin = 0;
    }
    ~UnitTicksAhead() override
    {
      moho::sim_UnitTicksAheadCheck = false;
      moho::sim_UnitComputeCheck = false;
      moho::sim_UnitTicksAheadMin = mUsualMin;
      moho::sim_Workers = 0;
    }

    /**
     * Both units as they can be computed ahead: the first drives, the second stands in its way.
     */
    static void Ready(
      World& world,
      const float speed = 0.35f
    )
    {
      world.first->Settle();
      world.first->Drive(speed);
      world.second->Settle();
    }

    /**
     * One stage: both units take their turn, after `before`. True: the first unit's tick was written back.
     */
    bool Stage(
      World& world,
      const std::function<void()>& before = {},
      const bool silent = false
    )
    {
      ++world.sim->mCurTick;
      const std::uint64_t committed = moho::UNIT_TicksAheadCounts().mCommitted;
      bool firstAhead = false;
      {
        const moho::CUnitTicksAhead ahead(*world.sim);
        if (before) {
          // Silent: the notes of the change are left out.
          const auto state = moho::tUnitTicksAhead;
          if (silent) {
            moho::tUnitTicksAhead = moho::EUnitTicksAhead::Noting;
          }
          before();
          moho::tUnitTicksAhead = state;
        }
        if (int result = 0; mOrdinaryTicks) {
          (void)world.first->unit->TaskTick();
        } else {
          (void)moho::UNIT_TickAhead(*world.first->unit, result);
        }
        firstAhead = moho::UNIT_TicksAheadCounts().mCommitted != committed;
        (void)world.second->unit->TaskTick();
        moho::POSE_FinishStage();
      }
      return firstAhead;
    }

    /**
     * What `prepare` sets up lets the first unit's tick be computed ahead; after `change` it is dropped, and with
     * `change` made in silence the check says so.
     */
    void ExpectNoted(
      const std::function<std::shared_ptr<void>(World&)>& prepare,
      const std::function<void(World&)>& change,
      const float speed = 0.35f,
      const float secondX = kTouching
    )
    {
      const auto& counts = moho::UNIT_TicksAheadCounts();
      for (const int run : {0, 1, 2}) {
        SCOPED_TRACE(run == 0 ? "no change" : run == 1 ? "change" : "change without its note");
        World world(mBlueprint, secondX);
        (void)Stage(world);
        Ready(world, speed);
        const std::shared_ptr<void> scene = prepare(world);
        const std::uint64_t stale = counts.mStale;
        const std::uint64_t dropped = counts.mOutOfDate;
        const bool ahead = Stage(world, run == 0 ? std::function<void()>{} : [&] {
          change(world);
        }, run == 2);
        EXPECT_EQ(ahead, run == 0);
        EXPECT_GE(counts.mOutOfDate, dropped + (run == 0 ? 0u : 1u)) << "the tick was computed ahead at all";
        if (run == 2) {
          EXPECT_GT(counts.mStale, stale) << "the check did not see the change";
        } else {
          EXPECT_EQ(counts.mStale, stale);
        }
      }
    }

    static std::shared_ptr<void> Nothing(
      World&
    )
    {
      return nullptr;
    }

    const int mUsualMin = moho::sim_UnitTicksAheadMin;
    moho::RUnitBlueprint mBlueprint{nullptr, moho::RResId{}};
    bool mOrdinaryTicks = true; // off: a tick that is dropped runs no other, for what needs a whole game
  };
} // namespace

TEST_F(
  UnitTicksAhead,
  ATickWrittenBackIsTheOrdinaryOne
)
{
  World whole(mBlueprint);
  World ahead(mBlueprint);
  whole.first->Drive(0.35f);
  ahead.first->Drive(0.35f);
  const std::uint64_t before = moho::UNIT_TicksAheadCounts().mCommitted;
  for (int tick = 0; tick < 6; ++tick) {
    SCOPED_TRACE(tick);
    ++whole.sim->mCurTick;
    (void)whole.first->unit->TaskTick();
    (void)whole.second->unit->TaskTick();
    moho::POSE_FinishStage();
    (void)Stage(ahead);
    for (const auto unit : {&World::first, &World::second}) {
      const moho::Unit& expected = *(whole.*unit)->unit;
      const moho::Unit& got = *(ahead.*unit)->unit;
      const moho::CUnitMotion& a = *expected.UnitMotion;
      const moho::CUnitMotion& b = *got.UnitMotion;
      EXPECT_EQ(BytesOf(a.mVelocity), BytesOf(b.mVelocity));
      EXPECT_EQ(BytesOf(a.mAcceleration), BytesOf(b.mAcceleration));
      EXPECT_EQ(BytesOf(a.mPos), BytesOf(b.mPos));
      EXPECT_EQ(a.mIsBeingPushed, b.mIsBeingPushed);
      EXPECT_EQ(a.mRaisedPlatformCandidates.size(), b.mRaisedPlatformCandidates.size());
      EXPECT_EQ(BytesOf(expected.mPendingTransform), BytesOf(got.mPendingTransform));
      EXPECT_EQ(BytesOf(expected.mVarDat.mHealth), BytesOf(got.mVarDat.mHealth));
      EXPECT_EQ(expected.mLastTickProcessed, got.mLastTickProcessed);
      EXPECT_EQ(BytesOf(whole.random.twister), BytesOf(ahead.random.twister));
    }
  }
  EXPECT_GT(moho::UNIT_TicksAheadCounts().mCommitted, before + 4u) << "too few were written back to mean anything";
}

TEST_F(
  UnitTicksAhead,
  AShooterThatDiesDropsTheTick
)
{
  ExpectNoted([](World& w) -> std::shared_ptr<void> {
    w.first->unit->AddShooter(w.second->unit.get());
    return nullptr;
  }, [](World& w) {
    w.second->unit->Destroy();
  });
}

TEST_F(
  UnitTicksAhead,
  ABodyWeaponsTargetThatDiesIsMissedInTheSameTick
)
{
  struct Left
  {
    bool mTurning;
    std::vector<unsigned char> mNext;
    bool mTurned;
  };
  const auto run = [this](const bool ahead, const bool dies, const bool secondAims) {
    moho::sim_UnitTicksAhead = ahead;
    World world(mBlueprint, kApart);
    World elsewhere(mBlueprint); // the target is none of the units whose turns come, nor near them
    (void)Stage(world);
    world.first->Settle();
    BodyWeapons weapons(world, *elsewhere.first->unit);
    if (secondAims) {
      weapons.AimSecondAside();
    }
    world.first->motion.mTurningToSlavedTarget = true;
    (void)Stage(world, [&] {
      if (dies) {
        elsewhere.first->unit->Entity::Kill(nullptr, "", 0.0f);
      }
    });
    const moho::VTransform& next = world.first->unit->mPendingTransform;
    return Left{world.first->motion.mTurningToSlavedTarget, BytesOf(next), next.orient_.y != 0.0f};
  };
  for (const bool check : {false, true}) {
    for (const bool secondAims : {false, true}) {
      for (const bool dies : {false, true}) {
        SCOPED_TRACE(::testing::Message() << "check " << check << ", second aims " << secondAims << ", dies " << dies);
        moho::sim_UnitTicksAheadCheck = check;
        const Left ordinary = run(false, dies, secondAims);
        const std::uint64_t stale = moho::UNIT_TicksAheadCounts().mStale;
        const Left got = run(true, dies, secondAims);
        EXPECT_EQ(moho::UNIT_TicksAheadCounts().mStale, stale);
        EXPECT_EQ(got.mTurning, ordinary.mTurning);
        EXPECT_EQ(got.mNext, ordinary.mNext);
        EXPECT_EQ(ordinary.mTurning, !dies || secondAims) << "the death makes a difference";
        EXPECT_EQ(ordinary.mTurned, dies && secondAims) << "the body turns for the second weapon";
      }
    }
  }
}

TEST_F(
  UnitTicksAhead,
  AFormationThatLosesAUnitDropsTheTick
)
{
  GuardScene* scene = nullptr;
  ExpectNoted([&](World& w) -> std::shared_ptr<void> {
    const auto made = std::make_shared<GuardScene>(w);
    scene = made.get();
    return made;
  }, [&](World& w) {
    scene->formation->RemoveUnit(w.first->unit.get());
  });
}

TEST_F(
  UnitTicksAhead,
  AContactThatChangesItsFormationDropsTheTick
)
{
  ExpectNoted([](World& w) -> std::shared_ptr<void> {
    // Its own turn clears this, whether it is written back or runs whole; here it runs whole, first.
    w.second->unit->mInfoCache.mFormationLayer = reinterpret_cast<moho::CFormationInstance*>(w.storage->bytes);
    w.second->unit->mInfoCache.mFormationNumber = 1u;
    return nullptr;
  }, [](World& w) {
    w.second->unit->UpdateInfoCache();
  });
}

/**
 * The formation goes and a new one gets its memory: the contact's cache changes in its number only.
 */
TEST_F(
  UnitTicksAhead,
  AContactsNewFormationInThePlaceOfTheOldOneDropsTheTick
)
{
  World elsewhere(mBlueprint);
  ExpectNoted([&](World& w) -> std::shared_ptr<void> {
    const auto made = std::make_shared<SharedGuardScene>(w, *elsewhere.first->unit);
    moho::SimBlockLane::SetNumber(made->formation, 1u);
    w.first->unit->UpdateInfoCache();
    w.second->unit->UpdateInfoCache();
    moho::SimBlockLane::SetNumber(made->formation, 2u);
    EXPECT_EQ(w.second->unit->mInfoCache.FormationKey(), 1u);
    return made;
  }, [](World& w) {
    const moho::CFormationInstance* const before = w.second->unit->mInfoCache.mFormationLayer;
    w.second->unit->UpdateInfoCache();
    EXPECT_NE(before, nullptr);
    EXPECT_EQ(w.second->unit->mInfoCache.mFormationLayer, before);
    EXPECT_EQ(w.second->unit->mInfoCache.FormationKey(), 2u);
  });
}

TEST_F(
  UnitTicksAhead,
  AHintThatWasSetAndIsSetAgainDropsTheTick
)
{
  mOrdinaryTicks = false; // it makes a guard formation
  ExpectNoted([](World& w) -> std::shared_ptr<void> {
    w.first->unit->mGuardedByHint = 1u; // of a guard that left
    return nullptr;
  }, [](World& w) {
    w.second->unit->SetGuardedUnit(w.first->unit.get());
  });
}

TEST_F(
  UnitTicksAhead,
  ChangedGroundDropsTheTick
)
{
  ExpectNoted(&Nothing, [](World& w) {
    const float height = 10.5f;
    w.map.mHeightField->SetElevationRect(scfa::Rect2i{12, 14, 17, 18}, &height);
  });
  ExpectNoted(&Nothing, [](World& w) {
    for (std::uint32_t x = 12u; x < 17u; ++x) {
      w.map.SetTerrainType(x, 15u, 7u);
      w.map.SetTerrainType(x, 16u, 7u);
    }
  });
  // A building goes up where the unit's step ends.
  const auto atTopSpeed = [](World& w) -> std::shared_ptr<void> {
    w.first->motion.mHorzEvent = kTopSpeed;
    return nullptr;
  };
  ExpectNoted(atTopSpeed, [this](World& w) {
    const moho::SOCellPos cell = mBlueprint.mFootprint.ToCellPos(w.first->waypoint.mPosition);
    w.grid->ExecuteOccupy(moho::EOccupancyCaps::OC_LAND, scfa::Rect2i{cell.x, cell.z, cell.x + 1, cell.z + 1});
  }, 1.2f, kApart); // a unit that is pushed does not go to its waypoint
}

TEST_F(
  UnitTicksAhead,
  AnOrderDropsTheTick
)
{
  const auto command = std::make_unique<World::Zeroed<moho::CUnitCommand>>();
  ExpectNoted(&Nothing, [&](World& w) {
    moho::WeakPtr<moho::CUnitCommand> link;
    link.Set(reinterpret_cast<moho::CUnitCommand*>(command->bytes));
    w.first->queue.mCommandVec.push_back(link);
    w.first->queue.MarkNeedsRefresh();
  });
}

TEST_F(
  UnitTicksAhead,
  AWarpDropsTheTicksAroundIt
)
{
  ExpectNoted(&Nothing, [](World& w) {
    moho::Unit& other = *w.second->unit;
    moho::VTransform away = other.GetTransform();
    away.pos_.x += 6.0f;
    other.SetPendingTransform(away, 1.0f);
    other.AdvanceCoords();
  });
}

TEST_F(
  UnitTicksAhead,
  AContactThatStopsMovingOutOfTheWayDropsTheTick
)
{
  ExpectNoted(&Nothing, [](World& w) {
    std::uint64_t& states = w.second->unit->mUnitVarDat.mUnitStates;
    moho::SIM_SharedWrite(states, states | (std::uint64_t{1} << moho::UNITSTATE_Immobile));
  });
}

TEST_F(
  UnitTicksAhead,
  ANewWaypointDropsTheTick
)
{
  // A path made anew in the same place: the pointer stays, what it points to does not.
  SteeringScene* scene = nullptr;
  const moho::CPathPoint* node = nullptr;
  for (const bool stops : {true, false}) {
    SCOPED_TRACE(stops ? "a unit without a goal is stopped again" : "a new path to the same goal");
    const auto steer = [&](World& w) {
      if (stops) {
        (void)scene->steering.SetWaypoints(nullptr, 0);
      } else {
        const Vector3f goal{24.0f, 10.0f, 16.0f};
        (void)scene->steering.SetWaypoints(&goal, 1);
        (void)scene->steering.DriveToNextWaypoint();
      }
      EXPECT_NE(w.first->motion.mNextWaypoint, nullptr);
    };
    ExpectNoted([&](World& w) -> std::shared_ptr<void> {
      const auto made = std::make_shared<SteeringScene>(w);
      scene = made.get();
      made->steering.mPath = new moho::CAiPathSpline();
      const Vector3f velocity = std::exchange(w.first->motion.mVelocity, Vector3f{0.1f, 0.0f, 0.0f});
      steer(w);
      w.first->motion.mVelocity = velocity; // the next path starts faster
      w.first->motion.mHorzEvent = stops ? kStopping : kCruising;
      node = w.first->motion.mNextWaypoint;
      return made;
    }, [&](World& w) {
      const auto before = BytesOf(*node);
      steer(w);
      EXPECT_EQ(w.first->motion.mNextWaypoint, node);
      EXPECT_NE(BytesOf(*node), before);
    });
  }
}

TEST_F(
  UnitTicksAhead,
  APlainValueNeedsNoNote
)
{
  moho::UnitAttributes* kept = nullptr;
  const struct
  {
    const char* mName;
    std::function<void(World&)> mChange;
  } cases[] = {
    {"attributes through a reference kept from before",
     [&](World&) {
    kept->moveSpeedMult = 0.5f;
  }},
    {"zero becomes minus zero",
     [](World& w) {
    w.first->motion.mVelocity.z = -0.0f;
  }},
    {"a NaN takes another NaN's place",
     [](World& w) {
    w.first->motion.mFormationVec.y = std::bit_cast<float>(0x7FC00001u);
  }},
    {"health",
     [](World& w) {
    w.first->unit->mVarDat.mHealth = 99.0f;
  }},
    {"playable area",
     [](World& w) {
    w.map.mPlayableRect.x1 -= 1;
  }},
    {"sea level", [](World& w) {
    w.map.mWaterElevation += 1.0f;
  }},
  };
  for (const auto& plain : cases) {
    for (const bool silent : {false, true}) {
      SCOPED_TRACE(plain.mName);
      World world(mBlueprint);
      (void)Stage(world);
      Ready(world);
      world.first->motion.mFormationVec.y = std::bit_cast<float>(0x7FC00000u);
      kept = &world.first->unit->GetAttributes();
      const std::uint64_t stale = moho::UNIT_TicksAheadCounts().mStale;
      EXPECT_FALSE(Stage(world, [&] {
        plain.mChange(world);
      }, silent));
      EXPECT_EQ(moho::UNIT_TicksAheadCounts().mStale, stale);
    }
  }
}

TEST_F(
  UnitTicksAhead,
  AScriptThatGetsTheUnitDropsTheTick
)
{
  // As a script holds it; every engine function gets a unit through this call.
  LuaPlus::LuaState lua(LuaPlus::LuaState::LIB_BASE);
  World world(mBlueprint);
  moho::CScriptObject* pointer = world.first->unit.get();
  LuaPlus::LuaObject held;
  (void)held.AssignNewUserData(&lua, scfa::RRef{&pointer, moho::CScriptObject::GetPointerType()});
  (void)Stage(world);
  Ready(world);
  EXPECT_FALSE(Stage(world, [&] {
    moho::CScriptObject** const slot = moho::SCR_ScriptObjectSlot(held);
    ASSERT_NE(slot, nullptr);
    EXPECT_EQ(*slot, pointer);
  }));
  Ready(world);
  EXPECT_TRUE(Stage(world)) << "what was noted in one stage says nothing in the next";
}

/**
 * `EntityCategoryContains` with the values on top of the stack: what it returned or the error's text.
 */
std::string CategoryCall(
  LuaPlus::LuaState& lua,
  const std::vector<LuaPlus::LuaObject>& arguments
)
{
  lua_State* const state = lua.m_state;
  const int top = lua_gettop(state);
  lua_pushcclosure(state, &moho::cfunc_EntityCategoryContainsSim, 0);
  for (const LuaPlus::LuaObject& argument : arguments) {
    argument.PushStack(&lua);
  }
  const int failed = LuaCallProtected(state, static_cast<int>(arguments.size()), LUA_MULTRET);
  std::string answer = failed != 0 ? "error" : std::to_string(lua_gettop(state) - top) + " result";
  for (int at = top + 1; at <= lua_gettop(state); ++at) {
    answer += lua_type(state, at) == LUA_TBOOLEAN ? (lua_toboolean(state, at) != 0 ? " true" : " false")
      : lua_type(state, at) == LUA_TSTRING        ? std::string(" ") + lua_tostring(state, at)
                                                  : std::string(" type ") + std::to_string(lua_type(state, at));
  }
  lua_settop(state, top);
  return answer;
}

/**
 * The same call read in place and the whole way; `expected` is compared too unless it is null.
 */
void ExpectSameCategoryCall(
  LuaPlus::LuaState& lua,
  const std::vector<LuaPlus::LuaObject>& arguments,
  const char* const expected
)
{
  const bool was = moho::sim_CategoryCallInPlace;
  moho::sim_CategoryCallInPlace = false;
  const std::string whole = CategoryCall(lua, arguments);
  moho::sim_CategoryCallInPlace = true;
  EXPECT_EQ(CategoryCall(lua, arguments), whole);
  moho::sim_CategoryCallInPlace = was;
  if (expected != nullptr) {
    EXPECT_EQ(whole, expected);
  }
}

TEST_F(
  UnitTicksAhead,
  ACategoryCallInPlaceAnswersAndNotesAsTheWholeOne
)
{
  LuaPlus::LuaState lua(LuaPlus::LuaState::LIB_BASE);
  World world(mBlueprint);
  const auto handle = [&](moho::CScriptObject* pointer) {
    LuaPlus::LuaObject made;
    (void)made.AssignNewUserData(&lua, scfa::RRef{&pointer, moho::CScriptObject::GetPointerType()});
    return made;
  };
  const auto category = [&](const std::vector<unsigned int>& ordinals) {
    moho::EntityCategorySet set{};
    // Never read, unless a category is taken for a script object: then it is a unit, which gets another answer.
    set.mUniverse.mRules =
      reinterpret_cast<moho::RRuleGameRules*>(static_cast<moho::CScriptObject*>(world.first->unit.get()));
    for (const unsigned int ordinal : ordinals) {
      (void)set.mBits.Add(ordinal);
    }
    LuaPlus::LuaObject made;
    (void)moho::func_NewEntityCategory(&lua, &made, &set);
    return made;
  };
  const auto table = [&](const char* const name, const LuaPlus::LuaObject& value) {
    LuaPlus::LuaObject made;
    made.AssignNewTable(&lua, 0, 0);
    made.SetObject("first", value);
    made.SetObject(name, value);
    return made;
  };
  moho::Unit* const unit = world.first->unit.get();
  const int was = mBlueprint.mBlueprintOrdinal;
  const LuaPlus::LuaObject userdata = handle(unit);
  const LuaPlus::LuaObject held = table("_c_object", userdata);
  std::size_t in = 0;
  for (const int ordinal : {0, 31, 32, 63, 200, 3000}) {
    mBlueprint.mBlueprintOrdinal = ordinal;
    for (const unsigned int other : {0u, 31u, 32u, 64u, 200u, 3000u}) {
      const bool contains = other == static_cast<unsigned int>(ordinal);
      in += contains ? 1u : 0u;
      ExpectSameCategoryCall(lua, {category({other, 500u}), held}, contains ? "1 result true" : "1 result false");
    }
    ExpectSameCategoryCall(lua, {category({}), held}, "1 result false");
  }
  EXPECT_EQ(in, 5u);
  mBlueprint.mBlueprintOrdinal = was;

  const LuaPlus::LuaObject set = category({static_cast<unsigned int>(was)});
  ExpectSameCategoryCall(lua, {set, held}, "1 result true");
  ExpectSameCategoryCall(lua, {set, userdata}, "1 result true");                             // without its table
  ExpectSameCategoryCall(lua, {set, table("_c_object", handle(nullptr))}, "1 result false"); // the unit is gone
  for (const char* const name : {"_c_objecu", "`c_object", "_c_objec", "_c_object_"}) {
    ExpectSameCategoryCall(lua, {set, table(name, userdata)}, "1 result false");
  }
  LuaPlus::LuaObject text;
  text.AssignString(&lua, "uel0001");
  LuaPlus::LuaObject number;
  number.AssignNumber(&lua, 3.0f);
  LuaPlus::LuaObject nothing;
  nothing.AssignNil(&lua);
  for (const LuaPlus::LuaObject& odd :
       {text, number, nothing, set, table("_c_object", text), table("_c_object", set)}) {
    ExpectSameCategoryCall(lua, {set, odd}, nullptr);
  }
  for (const LuaPlus::LuaObject& odd : {userdata, held}) {
    ExpectSameCategoryCall(lua, {odd, held}, nullptr);
  }
  ExpectSameCategoryCall(lua, {}, nullptr);
  ExpectSameCategoryCall(lua, {set}, nullptr);
  ExpectSameCategoryCall(lua, {set, held, held}, nullptr);

  // The unit counts as handed to a script, as with every other call.
  const bool inPlace = moho::sim_CategoryCallInPlace;
  for (const bool way : {false, true}) {
    moho::sim_CategoryCallInPlace = way;
    (void)Stage(world);
    Ready(world);
    EXPECT_FALSE(
      Stage(world, [&] {
      EXPECT_EQ(CategoryCall(lua, {set, held}), "1 result true");
    })
    ) << way;
    Ready(world);
    EXPECT_TRUE(Stage(world));
  }
  moho::sim_CategoryCallInPlace = inPlace;
}

TEST_F(
  UnitTicksAhead,
  AStepToNowhereIsNotComputedAhead
)
{
  // The ground turns the step back, so the tick itself is a good one; but no place on the map holds what it looked at.
  World world(mBlueprint, kApart);
  (void)Stage(world);
  Ready(world);
  world.first->waypoint.mPosition.x = std::numeric_limits<float>::quiet_NaN();
  world.grid->ExecuteOccupy(moho::EOccupancyCaps::OC_LAND, scfa::Rect2i{0, 14, 1, 18}); // the cell a NaN makes
  moho::SUnitTickInput input;
  moho::SUnitTickRecord record;
  moho::SUnitTickReads reads;
  ASSERT_EQ(moho::UNIT_CaptureTick(*world.first->unit, true, input, reads), moho::EUnitTickSerial::None);
  EXPECT_STREQ(moho::UNIT_TickSerialName(moho::UNIT_ComputeTick(input, record)), moho::UNIT_TickSerialName({}));
  EXPECT_TRUE(std::isnan(record.mTried.x));
  const auto before = moho::UNIT_TicksAheadCounts();
  (void)Stage(world);
  EXPECT_EQ(moho::UNIT_TicksAheadCounts().mCommitted, before.mCommitted + 1u) << "the second unit's only";
  EXPECT_EQ(moho::UNIT_TicksAheadCounts().mOrdinary, before.mOrdinary + 1u);
}

TEST(
  UnitTickPlace,
  HoldsWhatItGrewBy
)
{
  moho::SMapBox place;
  place.Add(1.0f, 2.0f);
  place.Add(3.0f, 5.0f);
  EXPECT_TRUE(place.Holds(moho::SMapBox{})) << "nothing was looked at";
  moho::SMapBox asked;
  asked.Add(1.0f, 5.0f);
  EXPECT_TRUE(place.Holds(asked));
  asked.Add(3.5f, 5.0f);
  EXPECT_FALSE(place.Holds(asked));
  EXPECT_TRUE(place.mFinite);
  place.Add(std::numeric_limits<float>::quiet_NaN(), 3.0f);
  EXPECT_FALSE(place.mFinite);
}

namespace
{
  /**
   * Whether a stamp on the first box (min x, max x, min z, max z) is seen from the second, and the other way round.
   */
  bool Meet(
    const std::array<float, 4>& a,
    const std::array<float, 4>& b
  )
  {
    const auto sees = [](const std::array<float, 4>& stamped, const std::array<float, 4>& tested) {
      const auto stamps = std::make_unique<moho::CPlaceStamps>();
      stamps->Stamp(moho::CPlaceStamps::CellsOf(stamped[0], stamped[1], stamped[2], stamped[3]));
      return stamps->IsStamped(moho::CPlaceStamps::CellsOf(tested[0], tested[1], tested[2], tested[3]));
    };
    EXPECT_EQ(sees(a, b), sees(b, a));
    return sees(a, b);
  }
} // namespace

TEST(
  UnitTickPlace,
  BoxesThatTouchAlwaysMeet
)
{
  constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
  constexpr float kInfinity = std::numeric_limits<float>::infinity();
  EXPECT_TRUE(Meet({1.0f, 4.5f, 1.0f, 2.0f}, {4.25f, 9.0f, 1.0f, 2.0f})) << "just across the border of a cell";
  EXPECT_TRUE(Meet({1.0f, 4.0f, 1.0f, 2.0f}, {4.0f, 9.0f, 1.0f, 2.0f})) << "on the border";
  EXPECT_TRUE(Meet({1.0f, 4.5f, 1.0f, 8.5f}, {4.25f, 9.0f, 8.25f, 12.0f})) << "across a corner";
  EXPECT_TRUE(Meet({-9.0f, -3.5f, 1.0f, 2.0f}, {-3.75f, 9.0f, 1.0f, 2.0f})) << "off the map, less than zero";
  EXPECT_TRUE(Meet({-0.5f, -0.25f, -0.5f, -0.25f}, {-3.0f, -0.25f, -3.0f, -0.25f}));
  EXPECT_TRUE(Meet({5000.0f, 5004.5f, 1.0f, 2.0f}, {5004.25f, 5009.0f, 1.0f, 2.0f})) << "off the map, beyond its end";
  EXPECT_TRUE(Meet({250.0f, 262.0f, 1.0f, 2.0f}, {261.0f, 290.0f, 1.0f, 2.0f})) << "over two words";
  EXPECT_TRUE(Meet({1020.0f, 1030.0f, 1020.0f, 1030.0f}, {1029.0f, 1031.0f, 1029.0f, 1031.0f})) << "over the end";
  EXPECT_TRUE(Meet({-5000.0f, 5000.0f, -5000.0f, 5000.0f}, {700.0f, 701.0f, 300.0f, 301.0f}))
    << "larger than the table";
  for (const float bad : {kNaN, kInfinity, -kInfinity, 1.0e30f}) {
    EXPECT_TRUE(Meet({bad, 1.0f, 1.0f, 2.0f}, {700.0f, 701.0f, 1.0f, 2.0f}));
    EXPECT_TRUE(Meet({1.0f, bad, 1.0f, bad}, {700.0f, 701.0f, 300.0f, 301.0f}));
  }
  EXPECT_FALSE(Meet({1.0f, 3.0f, 1.0f, 2.0f}, {8.0f, 9.0f, 1.0f, 2.0f}));
  EXPECT_FALSE(Meet({-3.0f, -1.0f, 1.0f, 2.0f}, {1.0f, 3.0f, 1.0f, 2.0f})) << "zero lies between them";

  std::mt19937 random(7u);
  std::uniform_real_distribution<float> at(-60.0f, 60.0f);
  std::uniform_real_distribution<float> size(0.0f, 25.0f);
  std::uint32_t touching = 0u;
  for (std::uint32_t i = 0u; i < 20000u; ++i) {
    std::array<float, 4> a{at(random), 0.0f, at(random), 0.0f};
    std::array<float, 4> b{at(random), 0.0f, at(random), 0.0f};
    for (std::array<float, 4>* const box : {&a, &b}) {
      (*box)[1] = (*box)[0] + size(random);
      (*box)[3] = (*box)[2] + size(random);
    }
    if (a[0] <= b[1] && b[0] <= a[1] && a[2] <= b[3] && b[2] <= a[3]) {
      ++touching;
      ASSERT_TRUE(Meet(a, b)) << a[0] << " " << a[1] << " " << a[2] << " " << a[3] << " and " << b[0] << " " << b[1]
                              << " " << b[2] << " " << b[3];
    }
  }
  EXPECT_GT(touching, 500u);
}

TEST_F(
  UnitTicksAhead,
  ChangedGroundDropsTheTicksThere
)
{
  const auto holds = [this](const scfa::Rect2i& cells) {
    World world(mBlueprint);
    (void)Stage(world);
    Ready(world);
    const std::uint64_t dropped = moho::UNIT_TicksAheadCounts().mOutOfDate;
    const bool ahead = Stage(world, [&] {
      moho::UNIT_NoteGround(cells);
    });
    EXPECT_TRUE(ahead || moho::UNIT_TicksAheadCounts().mOutOfDate > dropped) << "the tick was computed ahead at all";
    return ahead;
  };
  EXPECT_TRUE(holds({300, 300, 301, 301}));
  EXPECT_TRUE(holds({14, 300, 15, 301})) << "the same column";
  EXPECT_TRUE(holds({300, 16, 301, 17})) << "the same row";
  EXPECT_FALSE(holds({14, 16, 15, 17}));
  EXPECT_FALSE(holds({-40, -40, 15, 17})) << "a corner off the map";
  EXPECT_FALSE(holds({-300, -300, 300, 300})) << "over more than one word of the table";
  EXPECT_FALSE(holds({0, 0, 4096, 4096})) << "larger than the table";
}

TEST_F(
  UnitTicksAhead,
  ARectangleOfTerrainTypesDropsTheTicksThere
)
{
  const auto holds = [this](const scfa::Rect2i& cells) {
    World world(mBlueprint);
    (void)Stage(world);
    Ready(world);
    const std::uint64_t dropped = moho::UNIT_TicksAheadCounts().mOutOfDate;
    const std::uint64_t stale = moho::UNIT_TicksAheadCounts().mStale;
    const bool ahead = Stage(world, [&] {
      world.map.SetTerrainTypeRect(cells, 7u);
    });
    EXPECT_TRUE(ahead || moho::UNIT_TicksAheadCounts().mOutOfDate > dropped) << "the tick was computed ahead at all";
    EXPECT_EQ(moho::UNIT_TicksAheadCounts().mStale, stale) << "only the check saw the change";
    return ahead;
  };
  EXPECT_TRUE(holds({14, 16, 14, 17})) << "no cell";
  EXPECT_TRUE(holds({-40, -40, 0, 0})) << "off the map";
  EXPECT_FALSE(holds({14, 16, 15, 17}));
  EXPECT_FALSE(holds({-40, -40, 4096, 4096}));
}

TEST_F(
  UnitTicksAhead,
  AShapeWithoutAPlaceDropsEveryTick
)
{
  World world(mBlueprint);
  World elsewhere(mBlueprint);
  (void)Stage(world);
  Ready(world);
  const std::uint64_t dropped = moho::UNIT_TicksAheadCounts().mOutOfDate;
  EXPECT_FALSE(Stage(world, [&] {
    elsewhere.first->unit->mAABox.Min.x = std::numeric_limits<float>::quiet_NaN(); // a unit neither of them read
    moho::UNIT_NoteShape(*elsewhere.first->unit);
  }));
  EXPECT_GT(moho::UNIT_TicksAheadCounts().mOutOfDate, dropped) << "the tick was computed ahead at all";
}

TEST_F(
  UnitTicksAhead,
  OtherThreadsLeaveNoNotes
)
{
  World world(mBlueprint);
  (void)Stage(world);
  Ready(world);
  EXPECT_TRUE(Stage(world, [&] {
    std::thread([&] {
      moho::UNIT_NoteSeenInput(*world.first->unit);
      moho::UNIT_NoteShape(*world.first->unit);
    }).join();
  }));
}

TEST_F(
  UnitTicksAhead,
  AnotherGameOrATickThatDoesNotFollowStartsAnew
)
{
  World world(mBlueprint);
  World other(mBlueprint);
  other.sim->mCurTick = world.sim->mCurTick;
  (void)Stage(world);
  Ready(world);
  EXPECT_FALSE(Stage(other)) << "the first stage of a game has no order to go by";
  EXPECT_FALSE(Stage(world));
  Ready(world);
  EXPECT_TRUE(Stage(world));
  world.sim->mCurTick += 10u; // as after a load
  Ready(world);
  EXPECT_FALSE(Stage(world));
}

TEST_F(
  UnitTicksAhead,
  ItStartsTwoStepsAfterEnoughUnitsMovedAndStopsOneAfterTooFew
)
{
  World world(mBlueprint, kApart); // or the first pushes the second, which then moves too
  moho::sim_UnitTicksAheadMin = 1;
  const struct
  {
    bool mDrives; // the first unit, in this step
    bool mNoted;
    bool mAhead;
  } steps[] = {
    {false, false, false},
    {false, false, false},
    {true, false, false}, // it only counts itself
    {true, true, false},  // now its turn is noted
    {true, true, true},
    {true, true, true},
    {false, true, true}, // as many moved in the step before
    {false, false, false},
    {true, false, false},
    {true, true, false},
    {true, true, true},
  };
  int number = 0;
  for (const auto& step : steps) {
    SCOPED_TRACE(number++);
    world.first->Settle();
    if (step.mDrives) {
      world.first->Drive(1.2f);
      world.first->motion.mHorzEvent = kTopSpeed;
    } else {
      world.first->motion.mProcessSurfaceCollision = false;
    }
    world.second->Settle();
    world.second->motion.mProcessSurfaceCollision = false;
    bool noted = false;
    const bool ahead = Stage(world, [&] {
      noted = moho::tUnitTicksAhead != moho::EUnitTicksAhead::Off;
    });
    EXPECT_EQ(noted, step.mNoted);
    EXPECT_EQ(ahead, step.mAhead);
  }
}

/**
 * A relink puts a unit first in its cells' lists, and a gather finds its units in that order. Every relink between the
 * computation and the turn ends in UpdateAABox, which stamps the unit's place also when its bounds stay the same.
 */
TEST_F(
  UnitTicksAhead,
  ANeighbourLinkedAgainWithTheSameBoundsDropsTheTick
)
{
  World world(mBlueprint);
  (void)Stage(world);
  Ready(world);
  EXPECT_TRUE(Stage(world));
  Ready(world);
  EXPECT_FALSE(Stage(world, [&] {
    world.second->unit->UpdateCollision();
  }));
}

/**
 * sim_PoseQueueKept: the worker that plans the pose update only reads what the actor keeps; the unit's turn keeps the
 * answer, unless something woke the actor in between.
 */
TEST_F(
  UnitTicksAhead,
  APoseWokenBeforeItsTurnDropsThePlanAndItsAnswer
)
{
  World world(mBlueprint);
  (void)Stage(world);
  moho::CAniActor& actor = world.first->actor;
  Ready(world);
  actor.mPoseQueueKept = 0u;
  EXPECT_TRUE(Stage(world, [&] {
    EXPECT_EQ(actor.mPoseQueueKept, 0u) << "a worker wrote to the actor";
  }));
  EXPECT_EQ(actor.mPoseQueueKept, moho::CAniActor::kPoseQueueYes) << "the unit's turn did not keep the answer";

  Ready(world);
  std::unique_ptr<CForeignManipulator> foreign;
  EXPECT_FALSE(Stage(world, [&] {
    foreign = std::make_unique<CForeignManipulator>(&actor);
  }));
  EXPECT_EQ(actor.mPoseQueueKept, 0u) << "the answer from before the manipulator came";
  Ready(world);
  EXPECT_TRUE(Stage(world)) << "the tick is written back, its pose update runs in the turn";
  EXPECT_EQ(actor.mPoseQueueKept, 0u);
  foreign.reset();
  Ready(world);
  EXPECT_TRUE(Stage(world));
  EXPECT_EQ(actor.mPoseQueueKept, moho::CAniActor::kPoseQueueYes);
}

TEST_F(
  UnitTicksAhead,
  AFlightWrittenBackIsTheOrdinaryOne
)
{
  const auto& counts = moho::UNIT_TicksAheadCounts();
  for (const bool winged : {true, false}) {
    for (const bool check : {false, true}) {
      SCOPED_TRACE(::testing::Message() << "winged " << winged << ", check " << check);
      moho::sim_UnitTicksAheadCheck = check;
      World whole(mBlueprint, kApart);
      World ahead(mBlueprint, kApart);
      Flight expected(whole, winged);
      Flight got(ahead, winged);
      const std::uint64_t flights = counts.mFlights;
      const std::uint64_t stale = counts.mStale;
      for (int tick = 0; tick < 6; ++tick) {
        SCOPED_TRACE(tick);
        ++whole.sim->mCurTick;
        (void)expected.unit.TaskTick();
        moho::POSE_FinishStage();
        ++ahead.sim->mCurTick;
        {
          const moho::CUnitTicksAhead stage(*ahead.sim);
          if (int result = 0; !moho::UNIT_TickAhead(got.unit, result)) {
            (void)got.unit.Unit::MotionTick();
          }
          moho::POSE_FinishStage();
        }
        EXPECT_EQ(BytesOf(expected.unit.mPendingTransform), BytesOf(got.unit.mPendingTransform));
        EXPECT_EQ(BytesOf(expected.unit.mUnitVarDat.mFuelRatio), BytesOf(got.unit.mUnitVarDat.mFuelRatio));
        EXPECT_EQ(expected.unit.mUnitVarDat.mUnitStates, got.unit.mUnitVarDat.mUnitStates);
        EXPECT_EQ(BytesOf(expected.body.mVelocity), BytesOf(got.body.mVelocity));
        EXPECT_EQ(BytesOf(expected.body.mWorldImpulse), BytesOf(got.body.mWorldImpulse));
        EXPECT_EQ(BytesOf(expected.body.mOrientation), BytesOf(got.body.mOrientation));
        EXPECT_EQ(BytesOf(expected.motion.mForce), BytesOf(got.motion.mForce));
        EXPECT_EQ(BytesOf(expected.motion.mTorque), BytesOf(got.motion.mTorque));
        EXPECT_EQ(BytesOf(expected.motion.mPreviousVelocity), BytesOf(got.motion.mPreviousVelocity));
        EXPECT_EQ(BytesOf(expected.motion.mTargetElevation), BytesOf(got.motion.mTargetElevation));
        EXPECT_EQ(BytesOf(expected.motion.mCurElevation), BytesOf(got.motion.mCurElevation));
        EXPECT_EQ(BytesOf(expected.motion.mNewElevation), BytesOf(got.motion.mNewElevation));
        expected.Advance();
        got.Advance();
      }
      EXPECT_GE(counts.mFlights, flights + 4u) << "too few were written back to mean anything";
      EXPECT_EQ(counts.mStale, stale);
    }
  }
}

/**
 * Over a ground group of its formation an aircraft follows that group's leader, else its own group's.
 */
TEST_F(
  UnitTicksAhead,
  AnAircraftFollowsTheLeaderOfTheGroundGroupBelow
)
{
  const auto& counts = moho::UNIT_TicksAheadCounts();
  for (const bool overlap : {true, false}) {
    for (const bool farGroupFirst : {false, true}) {
      SCOPED_TRACE(::testing::Message() << "overlap " << overlap << ", far group first " << farGroupFirst);
      World world(mBlueprint, kApart);
      const Flight flight(world);
      const MixedFormationScene scene(world, overlap, farGroupFirst);
      const moho::Unit* const leader = overlap ? &scene.ground : &scene.aircraft;
      moho::SOffsetInfo& own = *scene.formation->GetOffsetInfo(&scene.aircraft);
      moho::SOffsetInfo& below = *scene.formation->GetOffsetInfo(&scene.ground);
      const std::uint64_t stale = counts.mStale;
      EXPECT_FALSE(
        Stage(world, [&] {
        EXPECT_FALSE(own.mLeader.HasValue()) << "a worker elected the group's leader";
        EXPECT_FALSE(below.mLeader.HasValue()) << "a worker elected the ground group's leader";
      })
      ) << "the unit's own turn elects them";
      EXPECT_TRUE(own.mLeader.HasValue());
      EXPECT_EQ(below.mLeader.HasValue(), overlap);
      EXPECT_EQ(flight.unit.mInfoCache.mFormationLeadRef.GetObjectPtr(), leader);
      for (int tick = 0; tick < 3; ++tick) {
        SCOPED_TRACE(tick);
        const bool ahead = Stage(world);
        EXPECT_EQ(ahead, !overlap) << "one that follows a ground unit ticks as before";
        EXPECT_EQ(flight.unit.mInfoCache.mFormationLeadRef.GetObjectPtr(), leader);
      }
      EXPECT_EQ(counts.mStale, stale);
    }
  }
}

TEST_F(
  UnitTicksAhead,
  AFlightThatReadSomethingChangedSinceIsDropped
)
{
  mOrdinaryTicks = false; // one that has a target needs a whole game
  moho::CAiAttackerImpl attacker;
  const struct
  {
    const char* mName;
    bool mHidden; // changed behind the back of what is compared, as if someone forgot to say so
    std::function<void(Flight&)> mChange;
    std::uint64_t mDropped = 1u;
  } cases[] = {
    {"nothing", false, {}},
    {"a speed from outside",
     false,
     [](Flight& f) {
    f.body.mVelocity.x += 0.5f;
  }},
    {"fuel",
     false,
     [](Flight& f) {
    f.unit.mUnitVarDat.mFuelRatio = 0.25f;
  }},
    {"a goal",
     false,
     [](Flight& f) {
    f.motion.mTargetPosition.z += 4.0f;
  }},
    {"a state",
     false,
     [](Flight& f) {
    f.unit.mUnitVarDat.mUnitStates |= std::uint64_t{1} << moho::UNITSTATE_Guarding;
  }},
    {"the height it flies at",
     false,
     [](Flight& f) {
    f.unit.mUnitVarDat.mAttributes.spawnElevationOffset = 9.0f;
  }},
    {"a target",
     false,
     [&](Flight& f) {
    attacker.mDesiredTarget.targetType = moho::EAiTargetType::AITARGET_Ground;
    f.unit.AiAttacker = &attacker;
  }},
    {"the place of what it works on",
     false,
     [](Flight& f) {
    f.world.second->unit->mVarDat.mCurTransform.pos_.z += 1.0f;
  },
     2u}, // the tick of the other unit, too
    {"what it works on",
     false,
     [](Flight& f) {
    f.unit.FocusEntityRef.Set(nullptr);
  }},
    {"how it circles",
     false,
     [](Flight& f) {
    f.motion.mCirclingRadiusRatio = 0.7f;
  }},
    {"ground far ahead",
     false,
     [](Flight& f) {
    const std::array<std::uint16_t, 4> hill{4000u, 4000u, 4000u, 4000u};
    f.world.map.mHeightField->SetElevationRectRaw(scfa::Rect2i{24, 15, 25, 16}, hill.data(), 2);
  }},
    {"ground, and nothing says so", true, [](Flight& f) {
    std::fill_n(
      f.world.map.mHeightField->data, f.world.map.mHeightField->width * f.world.map.mHeightField->height, 1000u
    );
  }},
  };
  const auto& counts = moho::UNIT_TicksAheadCounts();
  for (const auto& change : cases) {
    SCOPED_TRACE(change.mName);
    World world(mBlueprint, kApart);
    Flight flight(world, false);
    flight.Circle();
    (void)Stage(world);
    const std::uint64_t dropped = counts.mOutOfDate;
    const std::uint64_t stale = counts.mStale;
    const bool ahead = Stage(world, [&] {
      if (change.mChange) {
        change.mChange(flight);
      }
    });
    EXPECT_EQ(ahead, !change.mChange);
    EXPECT_EQ(counts.mOutOfDate, dropped + (change.mChange ? change.mDropped : 0u))
      << "the tick was computed ahead at all";
    EXPECT_EQ(counts.mStale, stale + (change.mHidden ? 1u : 0u)) << "what the check says";
    flight.unit.AiAttacker = nullptr;
  }
}

TEST_F(
  UnitTicksAhead,
  AHoveringUnitsTickWrittenBackIsTheOrdinaryOne
)
{
  const auto& counts = moho::UNIT_TicksAheadCounts();
  SetUpHoverBlueprint(mBlueprint);
  for (const int mode : {0, 1, 2, 3, 4, 5, 6, 7}) {
    {
      const bool check = (mode & 1) != 0;
      const bool drives = (mode & 2) != 0;
      const bool wobbles = (mode & 4) != 0;
      SCOPED_TRACE(::testing::Message() << "check " << check << ", drives " << drives << ", wobbles " << wobbles);
      moho::sim_UnitTicksAheadCheck = check;
      moho::sim_UnitTicksAheadWobble = wobbles;
      World whole(mBlueprint);
      World ahead(mBlueprint);
      for (World* const world : {&whole, &ahead}) {
        Sway(*world->first);
        if (drives) {
          world->first->Drive(0.35f);
        }
      }
      const std::uint64_t hovers = counts.mHovers;
      const std::uint64_t stale = counts.mStale;
      for (int tick = 0; tick < 12; ++tick) {
        SCOPED_TRACE(tick);
        ++whole.sim->mCurTick;
        (void)whole.first->unit->TaskTick();
        (void)whole.second->unit->TaskTick();
        moho::POSE_FinishStage();
        const std::uint64_t before = counts.mHovers;
        (void)Stage(ahead);
        if (ahead.sim->mCurTick % 5u == 0u && tick != 0) {
          EXPECT_EQ(counts.mHovers > before, wobbles) << "a tick that draws random numbers";
        }
        const moho::CUnitMotion& a = whole.first->motion;
        const moho::CUnitMotion& b = ahead.first->motion;
        EXPECT_EQ(BytesOf(a.mBodyTiltOffset), BytesOf(b.mBodyTiltOffset));
        EXPECT_EQ(BytesOf(a.mWobbleOffset), BytesOf(b.mWobbleOffset));
        EXPECT_EQ(BytesOf(a.mWobbleVelocity), BytesOf(b.mWobbleVelocity));
        EXPECT_EQ(BytesOf(a.mWobbleTarget), BytesOf(b.mWobbleTarget));
        EXPECT_EQ(BytesOf(a.mVelocity), BytesOf(b.mVelocity));
        EXPECT_EQ(BytesOf(whole.first->unit->mPendingTransform), BytesOf(ahead.first->unit->mPendingTransform));
        EXPECT_EQ(BytesOf(whole.random.twister), BytesOf(ahead.random.twister));
      }
      EXPECT_GE(counts.mHovers, hovers + 6u) << "too few were written back to mean anything";
      EXPECT_EQ(counts.mStale, stale);
    }
  }
  moho::sim_UnitTicksAheadWobble = true;
}

TEST_F(
  UnitTicksAhead,
  AHoveringUnitWhoseSwayChangedSinceTicksAsBefore
)
{
  const std::function<void(GroundUnit&)> changes[] = {
    {},
    [](GroundUnit& g) {
    g.motion.mBodyTiltOffset.x += 0.01f; // a weapon's recoil
  },
    [](GroundUnit& g) {
    g.motion.mWobbleOffset.x += 0.01f;
  },
    [](GroundUnit& g) {
    g.motion.mWobbleVelocity.z += 0.01f;
  },
    [](GroundUnit& g) {
    g.motion.mWobbleTarget.z += 0.01f;
  },
    [](GroundUnit& g) {
    g.unit->mUnitVarDat.mAttributes.spawnElevationOffset = 1.0f;
  },
  };
  const auto& counts = moho::UNIT_TicksAheadCounts();
  SetUpHoverBlueprint(mBlueprint);
  for (const auto& change : changes) {
    World world(mBlueprint, kApart);
    Sway(*world.first);
    (void)Stage(world);
    const std::uint64_t dropped = counts.mOutOfDate;
    const std::uint64_t stale = counts.mStale;
    const bool ahead = Stage(world, [&] {
      if (change) {
        change(*world.first);
      }
    });
    EXPECT_EQ(ahead, !change);
    EXPECT_EQ(counts.mOutOfDate, dropped + (change ? 1u : 0u)) << "the tick was computed ahead at all";
    EXPECT_EQ(counts.mStale, stale);
  }
}

TEST_F(
  UnitTicksAhead,
  ThePoseOfAHoveringUnitThatDrawsItsWobbleIsAtItsFinalPlace
)
{
  moho::sim_UnitTicksAheadCheck = false; // with the check on the ordinary tick runs as well and poses the unit
  SetUpHoverBlueprint(mBlueprint);
  enum
  {
    Stands,
    Drives,
    HeldUntilItDraws // its pose sleeps by then, at the place it has before it sways on
  };
  for (const int does : {Stands, Drives, HeldUntilItDraws}) {
    SCOPED_TRACE(does);
    World whole(mBlueprint, kApart);
    World ahead(mBlueprint, kApart);
    for (World* const world : {&whole, &ahead}) {
      Sway(*world->first);
      if (does == Drives) {
        world->first->Drive(0.35f);
      } else if (does == HeldUntilItDraws) { // so that its height does not depend on how it stands
        moho::CHeightField& field = *world->map.mHeightField;
        std::fill_n(field.data, field.width * field.height, std::uint16_t{1280});
      }
    }
    std::uint64_t drawn = 0u;
    for (int tick = 0; tick < 21; ++tick) {
      SCOPED_TRACE(tick);
      if (does == HeldUntilItDraws) {
        const bool held = tick >= 2 && whole.sim->mCurTick + 1u < 20u;
        EXPECT_EQ(ahead.first->actor.mPoseAsleep, tick >= 4 && tick <= 8);
        for (World* const world : {&whole, &ahead}) {
          world->first->unit->mUnitVarDat.mUnitStates =
            held ? std::uint64_t{1} << moho::UNITSTATE_Immobile : std::uint64_t{0};
        }
      }
      ++whole.sim->mCurTick;
      (void)whole.first->unit->TaskTick();
      (void)whole.second->unit->TaskTick(); // it draws, too
      moho::POSE_FinishStage();
      const bool computed = Stage(ahead);
      drawn += computed && ahead.sim->mCurTick % 5u == 0u ? 1u : 0u;
      if (does == HeldUntilItDraws && ahead.sim->mCurTick == 20u) {
        EXPECT_TRUE(computed) << "the first tick it is let go in";
      }
      const moho::VTransform& place = ahead.first->actor.mPose->mLocalTransform;
      EXPECT_EQ(BytesOf(whole.first->actor.mPose->mLocalTransform), BytesOf(place));
      EXPECT_EQ(BytesOf(place), BytesOf(ahead.first->unit->mPendingTransform));
      for (World* const world : {&whole, &ahead}) { // as the sim does after all turns
        moho::SSTIEntityVariableData& data = world->first->unit->mVarDat;
        data.mLastTransform = data.mCurTransform;
        data.mCurTransform = world->first->unit->mPendingTransform;
      }
    }
    EXPECT_GE(drawn, does == Drives ? 1u : 3u) << "too few of the ticks that draw were written back to mean anything";
  }
}

/**
 * What the check compares after a tick that was written back: where its planned pose update was run from.
 */
TEST_F(
  UnitTicksAhead,
  APosePlanKnowsThePlaceItWasRunFrom
)
{
  World world(mBlueprint);
  (void)Stage(world);
  const moho::Unit& unit = *world.first->unit;
  const moho::VTransform before = unit.mPendingTransform;
  moho::VTransform after = before;
  after.pos_.x += 1.0f;
  const moho::SPosePlanMotion motion{before, unit.GetVelocity(), {}, 0.0f, false, false};
  alignas(std::max_align_t) std::byte memory[moho::kPosePlanBytes];
  for (const bool asleep : {false, true}) {
    SCOPED_TRACE(asleep);
    if (asleep) { // the update changes nothing there, and the pose sleeps on
      moho::CAniActor& actor = world.first->actor;
      for (int i = 0; i < 4; ++i) {
        ASSERT_EQ(moho::POSE_PlanUpdate(unit, motion, memory), moho::EPosePlan::Job);
        moho::POSE_RunPlanFrom(memory, after);
        moho::POSE_FinishStage();
      }
      EXPECT_TRUE(actor.mPoseAsleep);
    }
    ASSERT_EQ(moho::POSE_PlanUpdate(unit, motion, memory), moho::EPosePlan::Job);
    EXPECT_TRUE(moho::POSE_RanFrom(memory, before));
    moho::POSE_RunPlanFrom(memory, after);
    moho::POSE_FinishStage();
    EXPECT_TRUE(moho::POSE_RanFrom(memory, after));
    EXPECT_FALSE(moho::POSE_RanFrom(memory, before));
  }
}

/**
 * The height under a hovering unit and under a ship changes after their ticks were computed.
 */
TEST_F(
  UnitTicksAhead,
  ChangedGroundDropsTheTicksOfAHoveringUnitAndOfAShip
)
{
  const auto& counts = moho::UNIT_TicksAheadCounts();
  for (const bool ship : {false, true}) {
    for (const int run : {0, 1, 2}) {
      SCOPED_TRACE(::testing::Message() << (ship ? "ship" : "hovering unit") << ", run " << run);
      if (ship) {
        SetUpShipBlueprint(mBlueprint, moho::RULEUMT_Water);
      } else {
        SetUpHoverBlueprint(mBlueprint);
      }
      World world(mBlueprint, kApart);
      if (ship) {
        Float(world);
      } else {
        Sway(*world.first);
      }
      (void)Stage(world);
      const std::uint64_t dropped = counts.mOutOfDate;
      const std::uint64_t stale = counts.mStale;
      const bool ahead = Stage(world, [&] {
        if (run != 0) {
          const float height = ship ? 15.5f : 12.0f; // over the water, or higher than it was
          world.map.mHeightField->SetElevationRect(scfa::Rect2i{12, 14, 17, 18}, &height);
        }
      }, run == 2);
      EXPECT_EQ(ahead, run == 0);
      EXPECT_EQ(counts.mOutOfDate > dropped, run != 0) << "the tick was computed ahead at all";
      EXPECT_EQ(counts.mStale, stale + (run == 2 ? 1u : 0u)) << "only a change without its note is a fault";
    }
  }
}

TEST_F(
  UnitTicksAhead,
  TheTickOfAUnitInTheWaterWrittenBackIsTheOrdinaryOne
)
{
  const auto& counts = moho::UNIT_TicksAheadCounts();
  for (const auto type : {moho::RULEUMT_Water, moho::RULEUMT_AmphibiousFloating, moho::RULEUMT_SurfacingSub}) {
    SetUpShipBlueprint(mBlueprint, type);
    for (const int mode : {0, 1, 2, 3, 4, 5, 6, 7}) {
      const bool check = (mode & 1) != 0;
      const bool drives = (mode & 2) != 0;
      const bool naval = (mode & 4) != 0;
      SCOPED_TRACE(
        ::testing::Message() << "type " << type << ", check " << check << ", drives " << drives << ", on " << naval
      );
      moho::sim_UnitTicksAheadCheck = check;
      moho::sim_UnitTicksAheadNaval = naval;
      World whole(mBlueprint);
      World ahead(mBlueprint);
      for (World* const world : {&whole, &ahead}) {
        Float(*world, type == moho::RULEUMT_SurfacingSub ? -2.0f : 0.0f);
        if (drives) {
          world->first->Drive(0.35f);
        }
      }
      const std::uint64_t floats = counts.mFloats;
      const std::uint64_t stale = counts.mStale;
      for (int tick = 0; tick < 8; ++tick) {
        SCOPED_TRACE(tick);
        const bool dove = type == moho::RULEUMT_SurfacingSub && tick == 4;
        for (World* const world : {&whole, &ahead}) {
          if (dove) { // deeper than the ground lets it, and still with the speed of its dive
            world->first->motion.mSubElevation = -9.0f;
            world->first->motion.mDivingSpeed = 0.1f;
          }
        }
        ++whole.sim->mCurTick;
        (void)whole.first->unit->TaskTick();
        (void)whole.second->unit->TaskTick();
        moho::POSE_FinishStage();
        const bool computed = Stage(ahead);
        if (dove) {
          EXPECT_EQ(computed, naval);
          EXPECT_GT(whole.first->motion.mSubElevation, -5.0f) << "the ground keeps it up";
          EXPECT_EQ(whole.first->motion.mDivingSpeed, 0.0f);
        }
        const moho::CUnitMotion& a = whole.first->motion;
        const moho::CUnitMotion& b = ahead.first->motion;
        EXPECT_EQ(BytesOf(a.mBodyTiltOffset), BytesOf(b.mBodyTiltOffset));
        EXPECT_EQ(BytesOf(a.mRecoilImpulse), BytesOf(b.mRecoilImpulse));
        EXPECT_EQ(BytesOf(a.mDiveRoll), BytesOf(b.mDiveRoll));
        EXPECT_EQ(a.mSubElevation, b.mSubElevation);
        EXPECT_EQ(a.mDivingSpeed, b.mDivingSpeed);
        EXPECT_EQ(BytesOf(a.mVelocity), BytesOf(b.mVelocity));
        EXPECT_EQ(BytesOf(whole.first->unit->mPendingTransform), BytesOf(ahead.first->unit->mPendingTransform));
      }
      if (naval) {
        EXPECT_GE(counts.mFloats, floats + 3u) << "too few were written back to mean anything";
      } else {
        EXPECT_EQ(counts.mFloats, floats) << "with the switch off they tick as before";
      }
      EXPECT_EQ(counts.mStale, stale);
    }
  }
}

TEST_F(
  UnitTicksAhead,
  AShipWhoseRollChangedSinceTicksAsBefore
)
{
  const std::function<void(GroundUnit&)> changes[] = {
    {},
    [](GroundUnit& g) {
    g.motion.mRecoilImpulse.x += 0.01f; // its guns fired
  },
    [](GroundUnit& g) {
    g.motion.mBodyTiltOffset.z += 0.01f;
  },
    [](GroundUnit& g) {
    g.motion.mDiveRoll.x += 0.01f;
  },
    [](GroundUnit& g) {
    g.motion.mSubElevation -= 0.5f;
  },
    [](GroundUnit& g) {
    g.motion.mDivingSpeed = 0.5f;
  },
    [](GroundUnit& g) {
    g.unit->mUnitVarDat.mAttributes.spawnElevationOffset = -1.0f;
  },
    [](GroundUnit& g) {
    g.unit->mUnitVarDat.mUnitStates |= std::uint64_t{1} << moho::UNITSTATE_MovingUp;
  },
  };
  const auto& counts = moho::UNIT_TicksAheadCounts();
  SetUpShipBlueprint(mBlueprint, moho::RULEUMT_SurfacingSub);
  for (std::size_t i = 0u; i < std::size(changes); ++i) {
    SCOPED_TRACE(i);
    const auto& change = changes[i];
    World world(mBlueprint, kApart);
    Float(world, -2.0f);
    (void)Stage(world);
    const std::uint64_t dropped = counts.mOutOfDate;
    const std::uint64_t stale = counts.mStale;
    const bool ahead = Stage(world, [&] {
      if (change) {
        change(*world.first);
      }
    });
    EXPECT_EQ(ahead, !change);
    EXPECT_EQ(counts.mOutOfDate, dropped + (change ? 1u : 0u)) << "the tick was computed ahead at all";
    EXPECT_EQ(counts.mStale, stale);
  }
}

/**
 * In the tick that changes an aircraft's leader its speed and heading are those of the new leader's group, computed
 * ahead or not: its navigator still answers for the leader of the tick before.
 */
TEST_F(
  UnitTicksAhead,
  AnAircraftFollowsItsNewLeaderInTheTickThatChangesIt
)
{
  enum class Leader
  {
    Nobody,
    Itself,
    Another,
  };
  const auto& counts = moho::UNIT_TicksAheadCounts();
  for (const Leader before : {Leader::Nobody, Leader::Itself, Leader::Another}) {
    for (const Leader now : {Leader::Itself, Leader::Another}) {
      std::vector<unsigned char> heading;
      for (const bool ordinary : {true, false}) { // the ordinary tick comes first
        SCOPED_TRACE(
          ::testing::Message() << "before " << static_cast<int>(before) << ", now " << static_cast<int>(now)
                               << ", ordinary " << ordinary
        );
        World world(mBlueprint, kApart);
        World elsewhere(mBlueprint, kApart);
        moho::Unit& another = *elsewhere.first->unit;
        another.mIsAir = true; // one on the ground keeps the aircraft's tick from being computed ahead
        const Flight flight(world);
        (void)Stage(world);
        MixedFormationScene scene(world, false, false);
        const auto unitOf = [&](const Leader leader) -> moho::Unit* {
          return leader == Leader::Nobody ? nullptr : leader == Leader::Itself ? &scene.aircraft : &another;
        };
        scene.navigator.mAircraft = &scene.aircraft;
        scene.aircraft.mInfoCache.mFormationLeadRef.Set(unitOf(before));
        moho::SOffsetInfo& group = *scene.formation->GetOffsetInfo(&scene.aircraft);
        group.mLeader.Set(unitOf(now));
        group.mAvgDistToTarget = 2.0f;
        moho::SUnitOffsetInfo& slot = group.mUnitOffsets[scene.aircraft.GetEntityId()];
        slot.mTargetPos = {3.0f, 0.0f, 5.0f};
        slot.mDistToTarget = 2.0f;

        const std::uint64_t stale = counts.mStale;
        moho::sim_UnitTicksAhead = !ordinary;
        EXPECT_EQ(Stage(world), !ordinary);
        moho::sim_UnitTicksAhead = true;
        EXPECT_EQ(counts.mStale, stale);
        const auto& cache = scene.aircraft.mInfoCache;
        EXPECT_EQ(cache.mFormationLeadRef.GetObjectPtr(), unitOf(now));
        EXPECT_EQ(cache.mFormationTopSpeed, 4.0f) << "at the average distance the group's whole speed";
        if (ordinary) {
          heading = BytesOf(cache.mFormationHeadingHint);
        }
        EXPECT_EQ(BytesOf(cache.mFormationHeadingHint), heading);
      }
    }
  }
}

TEST_F(
  UnitTicksAhead,
  WithTheirSwitchOffAircraftTickAsBefore
)
{
  World world(mBlueprint, kApart);
  const Flight flight(world);
  moho::sim_UnitTicksAheadAir = false;
  (void)Stage(world);
  EXPECT_FALSE(Stage(world));
  moho::sim_UnitTicksAheadAir = true;
  (void)Stage(world);
  EXPECT_TRUE(Stage(world));
}

TEST_F(
  UnitTicksAhead,
  WithTheirSwitchOffHoveringUnitsTickAsBefore
)
{
  const auto& counts = moho::UNIT_TicksAheadCounts();
  SetUpHoverBlueprint(mBlueprint);
  for (const bool on : {true, false}) {
    moho::sim_UnitTicksAheadHover = on;
    World world(mBlueprint, kApart);
    Sway(*world.first);
    (void)Stage(world);
    const std::uint64_t hovers = counts.mHovers;
    (void)Stage(world);
    EXPECT_EQ(counts.mHovers > hovers, on);
  }
  moho::sim_UnitTicksAheadHover = true;
}

TEST_F(
  UnitTicksAhead,
  WithFewerThanTwoWorkersOrWithoutTheSwitchTheOrdinaryTickRuns
)
{
  World world(mBlueprint);
  (void)Stage(world);
  for (const int workers : {0, 1}) {
    SCOPED_TRACE(workers);
    Ready(world);
    moho::sim_Workers = workers;
    EXPECT_FALSE(Stage(world, [] {
      EXPECT_EQ(moho::tUnitTicksAhead, moho::EUnitTicksAhead::Off) << "nothing to note";
    }));
    moho::sim_Workers = 2;
    Ready(world);
    EXPECT_FALSE(Stage(world)) << "no order from the stage before";
    Ready(world);
    EXPECT_TRUE(Stage(world));
  }
  Ready(world);
  moho::sim_UnitTicksAhead = false;
  EXPECT_FALSE(Stage(world));
  EXPECT_EQ(moho::tUnitTicksAhead, moho::EUnitTicksAhead::Off);
}

TEST_F(
  UnitTicksAhead,
  TheComputeCheckComparesInEveryStageAndLeavesNothingAhead
)
{
  World world(mBlueprint);
  (void)Stage(world);
  moho::sim_UnitComputeCheck = true;
  for (const int workers : {2, 0}) {
    SCOPED_TRACE(workers);
    moho::sim_Workers = workers;
    Ready(world);
    EXPECT_FALSE(Stage(world, [] {
      EXPECT_EQ(moho::tUnitTicksAhead, moho::EUnitTicksAhead::Compared);
    }));
    EXPECT_EQ(moho::tUnitTicksAhead, moho::EUnitTicksAhead::Off);
  }
}

#endif
