// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Two ground units on a small map without a game, for the tests of their ticks. `Flight` puts the first in the air.

#include "scfa/core/reflection/Reflection.h"

#if SCFA_ARCH_64BIT

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <sstream>
#include <vector>

#include "moho/ai/CAiPathSpline.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/entity/EntityDb.h"
#include "moho/path/PathTables.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/CSimConVarInstanceBase.h"
#include "moho/sim/SPhysBody.h"
#include "moho/sim/SPhysConstants.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/containers/ReadArchive.h"

namespace unit_tick_world
{
  using moho::math::Vector3f;
  constexpr auto kCruising = static_cast<moho::EUnitMotionHorzEvent>(0);
  constexpr auto kTopSpeed = static_cast<moho::EUnitMotionHorzEvent>(1);
  constexpr auto kStopping = static_cast<moho::EUnitMotionHorzEvent>(2);
  constexpr auto kStopped = static_cast<moho::EUnitMotionHorzEvent>(3);

  inline void SetUpGroundBlueprint(
    moho::RUnitBlueprint& blueprint
  )
  {
    blueprint.Physics.MotionType = moho::RULEUMT_Land;
    blueprint.Physics.MaxSpeed = 4.0f;
    blueprint.Physics.MaxAcceleration = 4.0f;
    blueprint.Physics.MaxBrake = 4.0f;
    blueprint.Physics.TurnRate = 90.0f;
    blueprint.mAverageDensity = 0.5f;
    blueprint.mSizeX = blueprint.mSizeY = blueprint.mSizeZ = 1.0f;
    blueprint.mCollisionShape = moho::COLSHAPE_Box;
    blueprint.mFootprint.mSizeX = blueprint.mFootprint.mSizeZ = 1u;
    blueprint.mFootprint.mOccupancyCaps = moho::EOccupancyCaps::OC_LAND;
    blueprint.mFootprint.mMaxSlope = 10.0f;
  }

  /**
   * A unit in no game, constructed as a load does it.
   */
  inline std::unique_ptr<moho::Unit> LoneUnit()
  {
    const auto noSim = std::make_shared<std::istringstream>("0"); // the null pointer's marker
    const std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateTextReadArchive(noSim));
    scfa::SerConstructResult result;
    moho::Unit::MemberConstruct(*archive, 0, scfa::RRef{}, result);
    return std::unique_ptr<moho::Unit>(static_cast<moho::Unit*>(result.mInfo.object));
  }

  inline std::shared_ptr<moho::CAniPose> RestPose()
  {
    return std::make_shared<moho::CAniPose>(moho::CAniSkel::GetDefaultSkeleton(), 1.0f);
  }

  /**
   * A land unit with everything its tick reads.
   */
  struct GroundUnit
  {
    GroundUnit(
      moho::Sim& sim,
      moho::RUnitBlueprint& blueprint,
      const int id,
      const Vector3f& position
    )
      : unit(LoneUnit())
      , queue(unit.get())
    {
      unit->SimulationRef = &sim;
      unit->BluePrint = &blueprint;
      unit->id_ = id;
      unit->mVarDat.mLayerMask = moho::LAYER_Land;
      unit->mVarDat.mHealth = 100.0f;
      unit->mVarDat.mMaxHealth = 100.0f;
      unit->mVarDat.mCurTransform.pos_ = position;
      unit->mVarDat.mLastTransform.pos_ = position;
      unit->mUnitVarDat.mAttributes.moveSpeedMult = 1.0f;
      unit->mUnitVarDat.mAttributes.accelerationMult = 1.0f;
      unit->mUnitVarDat.mAttributes.turnMult = 1.0f;
      unit->CurrentTerrainType = 1u;
      unit->mInfoCache.mFormationTopSpeed = blueprint.Physics.MaxSpeed;
      unit->CommandQueue = &queue;
      unit->AniActor = &actor;
      motion.mUnit = unit.get();
      motion.mPos = position;
      motion.mTargetPosition = position;
      unit->UnitMotion = &motion;
      unit->mSpatialGrid = &sim.mOGrid->mEntityOccupationManager;
      unit->mBucketFlags = moho::ENTITYTYPE_Unit;
      unit->RevertCollisionShape();
    }

    ~GroundUnit()
    {
      unit->SetCollisionShapeNone();
      unit->UnitMotion = nullptr;
      unit->AniActor = nullptr;
      unit->CommandQueue = nullptr;
      unit->SimulationRef = nullptr;
    }

    /**
     * Drives along x at `speed` from its place on.
     */
    void Drive(
      const float speed
    )
    {
      waypoint.mPosition = unit->GetPosition();
      waypoint.mPosition.x += speed;
      waypoint.mDirection = Vector3f{1.0f, 0.0f, 0.0f};
      motion.mNextWaypoint = &waypoint;
      motion.mVelocity = Vector3f{speed, 0.0f, 0.0f};
      motion.mTargetPosition.x += 10.0f;
      motion.mHorzEvent = kCruising; // the push it gets keeps it below its top speed
    }

    /**
     * Stands where it is, as if it had never moved.
     */
    void Settle()
    {
      motion.mNextWaypoint = motion.mFollowingWaypoint = nullptr;
      motion.mVelocity = motion.mAcceleration = Vector3f{};
      motion.mPos = unit->GetPosition();
      motion.mIsBeingPushed = motion.mInStateTransition = false;
      motion.mProcessSurfaceCollision = true;
      motion.mHorzEvent = kStopped;
    }

    std::unique_ptr<moho::Unit> unit;
    moho::CUnitCommandQueue queue;
    moho::CAniActor actor{RestPose(), RestPose()};
    moho::CUnitMotion motion;
    moho::CPathPoint waypoint{};
  };

  constexpr float kTouching = 14.75f;
  constexpr float kApart = 20.0f;

  /**
   * A sloped map with a unit at x = 14 and one at `secondX`. A real Sim needs a map, rules and scripts to construct;
   * this one is zeroed storage with the fields set that a tick reads.
   */
  struct World
  {
    explicit World(
      moho::RUnitBlueprint& blueprint,
      const float secondX = kTouching
    )
    {
      moho::CHeightField& field = *map.mHeightField;
      for (int z = 0; z < field.height; ++z) {
        for (int x = 0; x < field.width; ++x) {
          field.data[z * field.width + x] = static_cast<std::uint16_t>(1280 + 11 * x + 7 * z);
        }
      }
      map.mTerrainTypes.ttvec.resize(0x100u); // as a loaded map has: one script object for each terrain type
      new (&sim->mCoordEntities) decltype(sim->mCoordEntities)();
      new (&sim->mSimVars) decltype(sim->mSimVars)();
      new (&sim->mBeatAccumulated) decltype(sim->mBeatAccumulated)();
      sim->mMapData = &map;
      sim->mRngState = &random;
      sim->mCurTick = 11u;
      grid = std::make_unique<moho::COGrid>(sim);
      sim->mOGrid = grid.get();
      new (&sim->mDeletionQueue) decltype(sim->mDeletionQueue)();
      sim->mPathTables = reinterpret_cast<moho::PathTables*>(pathTables->bytes); // of no map size
      sim->mEntityDB = &entities;
      first = std::make_unique<GroundUnit>(*sim, blueprint, 1, Vector3f{14.0f, 10.0f, 16.0f});
      second = std::make_unique<GroundUnit>(*sim, blueprint, 2, Vector3f{secondX, 10.0f, 16.25f});
      entities.mFlatUnits.Insert(1u, first->unit.get());
      entities.mFlatUnits.Insert(2u, second->unit.get());
    }

    ~World()
    {
      second->unit->SetGuardedUnit(nullptr);
      second.reset();
      first.reset();
      for (moho::CSimConVarInstanceBase* const simVar : sim->mSimVars) {
        delete simVar;
      }
      using SimVars = decltype(sim->mSimVars);
      sim->mSimVars.~SimVars();
      using Accumulated = decltype(sim->mBeatAccumulated);
      sim->mBeatAccumulated.~Accumulated();
      using Deletions = decltype(sim->mDeletionQueue);
      sim->mDeletionQueue.~Deletions();
    }

    template <class T>
    struct Zeroed
    {
      alignas(T) std::byte bytes[sizeof(T)]{};
    };
    std::unique_ptr<Zeroed<moho::Sim>> storage = std::make_unique<Zeroed<moho::Sim>>();
    std::unique_ptr<Zeroed<moho::PathTables>> pathTables = std::make_unique<Zeroed<moho::PathTables>>();
    moho::Sim* sim = reinterpret_cast<moho::Sim*>(storage->bytes);
    moho::STIMap map{33u, 33u};
    moho::CRandomStream random{1u};
    moho::EntityDB entities;
    std::unique_ptr<moho::COGrid> grid;
    std::unique_ptr<GroundUnit> first;
    std::unique_ptr<GroundUnit> second;
  };

  /**
   * An aircraft's blueprint. Not winged, it hovers.
   */
  inline void SetUpAirBlueprint(
    moho::RUnitBlueprint& blueprint,
    const bool winged
  )
  {
    SetUpGroundBlueprint(blueprint);
    blueprint.Physics.MotionType = moho::RULEUMT_Air;
    blueprint.Physics.Elevation = 6.0f;
    blueprint.mFootprint.mOccupancyCaps = moho::EOccupancyCaps::OC_AIR;
    moho::RUnitBlueprintAir& air = blueprint.Air;
    air.CanFly = 1u;
    air.Winged = winged ? 1u : 0u;
    air.MaxAirspeed = 12.0f;
    air.TurnSpeed = 1.5f;
    air.StartTurnDistance = 5.0f;
    air.LiftFactor = 7.0f;
    air.BankFactor = 2.0f;
    air.KMove = 1.0f;
    air.KMoveDamping = 1.0f;
    air.KLift = 3.0f;
    air.KLiftDamping = 2.5f;
    air.KTurn = 2.0f;
    air.KTurnDamping = 2.5f;
    air.KRoll = 5.0f;
    air.KRollDamping = 2.5f;
    air.AutoLandTime = 1.0f;
    air.MinAirspeed = 3.0f;
    air.CirclingTurnMult = 1.5f;
  }

  /**
   * The first unit of `world` in the air on its way to `goal` along x, with what an aircraft's step reads. It is
   * 6 above the ground, and its fuel lasts for 100 seconds.
   */
  struct Flight
  {
    explicit Flight(
      World& flownWorld,
      const bool winged = true,
      const float distance = 12.0f
    )
      : world(flownWorld)
      , unit(*world.first->unit)
      , motion(world.first->motion)
      , ground(unit.BluePrint)
    {
      SetUpAirBlueprint(blueprint, winged);
      unit.BluePrint = &blueprint;
      world.sim->mPhysConstants = &constants;
      body.mConstants = &constants;
      body.mMass = 1.0f;
      body.mInvInertiaTensor = Vector3f{2.0f, 1.5f, 3.0f};
      body.mOrientation = unit.GetTransform().orient_;
      body.mVelocity = Vector3f{0.2f, 0.0f, 1.0f};
      unit.mPhysBody = &body;
      unit.ArmyRef = &army;
      unit.mIsAir = true;
      unit.mVarDat.mLayerMask = moho::LAYER_Air;
      unit.mVarDat.mCurTransform.pos_.y = 16.0f;
      unit.mVarDat.mLastTransform.pos_ = unit.mVarDat.mCurTransform.pos_;
      unit.mVarDat.mLastTransform.pos_.x -= 0.25f; // so it cruises
      unit.mUnitVarDat.mAttributes.spawnElevationOffset = 6.0f;
      unit.mUnitVarDat.mFuelRatio = 0.5f;
      unit.mInfoCache.mFormationTopSpeed = 12.0f;
      motion.mPos = unit.GetPosition();
      motion.mTargetPosition = unit.GetPosition();
      motion.mTargetPosition.x += distance;
      motion.mTargetElevation = 10.0f;
      motion.mFuelUseTime = 100.0f;
      motion.mLayer = moho::LAYER_None;
      motion.mHorzEvent = distance > 5.0f ? kCruising : kStopping;
      motion.mVertEvent = moho::UMVE_Top;
    }
    ~Flight()
    {
      unit.FocusEntityRef.Set(nullptr);
      unit.BluePrint = ground;
      unit.mPhysBody = nullptr;
      unit.ArmyRef = nullptr;
      world.sim->mPhysConstants = nullptr;
    }

    /**
     * It circles the second unit, which it works on, as it did when it last drew at random.
     */
    void Circle(
      const moho::EUnitState work = moho::UNITSTATE_Building
    )
    {
      unit.mUnitVarDat.mUnitStates |= std::uint64_t{1} << work;
      unit.FocusEntityRef.Set(world.second->unit.get());
      motion.mCirclingElevationOffset = 0.75f;
      motion.mCirclingRadiusRatio = 0.6f;
      motion.mCombatStateTimeoutTick = 1000u;
    }

    /**
     * Takes over the transform its tick handed over, as the sim does after all turns.
     */
    void Advance()
    {
      unit.mVarDat.mLastTransform = unit.mVarDat.mCurTransform;
      unit.mVarDat.mCurTransform = unit.mPendingTransform;
    }

    World& world;
    moho::Unit& unit;
    moho::CUnitMotion& motion;
    decltype(moho::Unit::BluePrint) ground;
    moho::RUnitBlueprint blueprint{nullptr, moho::RResId{}};
    moho::SPhysConstants constants;
    moho::SPhysBody body;
    moho::CArmyImpl army;
  };

  /**
   * The blueprint of a unit that hovers.
   */
  inline void SetUpHoverBlueprint(
    moho::RUnitBlueprint& blueprint
  )
  {
    SetUpGroundBlueprint(blueprint);
    blueprint.Physics.MotionType = moho::RULEUMT_Hover;
    blueprint.Physics.TurnFacingRate = 60.0f;
    blueprint.Physics.BankingSlope = 1.0f;
    blueprint.Physics.WobbleFactor = 0.02f;
    blueprint.Physics.WobbleSpeed = 0.01f;
  }

  /**
   * Has `ground` sway, half a unit above the surface.
   */
  inline void Sway(
    GroundUnit& ground
  )
  {
    ground.unit->mUnitVarDat.mAttributes.spawnElevationOffset = 0.5f;
    ground.motion.mBodyTiltOffset = Vector3f{0.05f, 0.0f, -0.02f};
    ground.motion.mWobbleOffset = Vector3f{0.01f, 0.0f, 0.005f};
    ground.motion.mWobbleVelocity = Vector3f{-0.001f, 0.0f, 0.002f};
    ground.motion.mWobbleTarget = Vector3f{0.015f, 0.0f, -0.01f};
  }

  /**
   * The blueprint of a ship, of a submarine that comes up, or of a ground unit that floats.
   */
  inline void SetUpShipBlueprint(
    moho::RUnitBlueprint& blueprint,
    const moho::ERuleBPUnitMovementType type
  )
  {
    SetUpGroundBlueprint(blueprint);
    blueprint.Physics.MotionType = type;
    blueprint.Physics.RollDamping = 0.1f;
    blueprint.Physics.RollStability = 0.2f;
    blueprint.mFootprint.mMinWaterDepth = 1.0f;
    blueprint.mFootprint.mOccupancyCaps = type == moho::RULEUMT_SurfacingSub
      ? static_cast<moho::EOccupancyCaps>(
          std::to_underlying(moho::EOccupancyCaps::OC_SUB) | std::to_underlying(moho::EOccupancyCaps::OC_WATER)
        )
      : type == moho::RULEUMT_Water
      ? moho::EOccupancyCaps::OC_WATER
      : static_cast<moho::EOccupancyCaps>(
          std::to_underlying(moho::EOccupancyCaps::OC_LAND) | std::to_underlying(moho::EOccupancyCaps::OC_WATER)
        );
  }

  /**
   * Puts the first unit of `world` on water 4 deep or `depth` under its surface, rolling from a shot of its guns.
   */
  inline void Float(
    World& world,
    const float depth = 0.0f
  )
  {
    GroundUnit& ground = *world.first;
    world.map.mWaterEnabled = 1u;
    world.map.mWaterElevation = 15.0f;
    ground.unit->mVarDat.mLayerMask = depth < 0.0f ? moho::LAYER_Sub : moho::LAYER_Water;
    ground.unit->mVarDat.mCurTransform.pos_.y = 15.0f + depth;
    ground.unit->mVarDat.mLastTransform.pos_.y = 15.0f + depth;
    ground.unit->RevertCollisionShape();
    ground.motion.mPos = ground.unit->GetPosition();
    ground.motion.mSubElevation = depth;
    ground.motion.mBodyTiltOffset = Vector3f{0.05f, 0.0f, -0.02f};
    ground.motion.mRecoilImpulse = Vector3f{0.01f, 0.0f, 0.005f};
    ground.motion.mDiveRoll = Vector3f{0.03f, 0.0f, 0.01f}; // it came up or dived a moment ago
    if (ground.unit->GetBlueprint()->Physics.MotionType == moho::RULEUMT_SurfacingSub) {
      ground.unit->mUnitVarDat.mAttributes.spawnElevationOffset = -2.0f;
      ground.motion.mDivingSpeed = 0.1f;
    }
  }

  /**
   * `object`'s bytes, to see that nothing wrote into it.
   */
  template <class T>
  [[nodiscard]] std::vector<unsigned char> BytesOf(
    const T& object
  )
  {
    const auto* const bytes = reinterpret_cast<const unsigned char*>(&object);
    return {bytes, bytes + sizeof(T)};
  }
} // namespace unit_tick_world

#endif
