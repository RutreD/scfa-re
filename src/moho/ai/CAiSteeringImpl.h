// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include <cstddef>
#include <cstdint>

#include "moho/ai/CAiPathSpline.h"
#include "moho/ai/IAiSteering.h"
#include "moho/task/CTask.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CUnitMotion;
  class Unit;
  enum ELayer : std::int32_t;

  class MOHO_EMPTY_BASES CAiSteeringImpl : public IAiSteering, public CTask, public InstanceCounter<CAiSteeringImpl>
  {
  public:
    /**
     * Added in our engine implementation (sim_UnitParts, 64-bit): a unit's own one sits in the
     * block behind the unit (moho/core/PartSlab.h).
     */
    SCFA_PART_SLAB_ALLOCATED

    CAiSteeringImpl();

    CAiSteeringImpl(Unit* unit, CUnitMotion* motion, ELayer layer);

    ~CAiSteeringImpl() override;

    CUnitMotion* SetWaypoints(const moho::math::Vector3f* waypoints, int waypointCount) override;

    int GetWaypoints(moho::math::Vector3f* outWaypoints) const override;

    moho::math::Vector3f GetWaypoint() const override;

    bool IsDone() const override;

    SCollisionInfo* GetColInfo() override;

    void SetCol(ECollisionType type, const moho::math::Vector3f& position) override;

    CAiPathSpline* GetPath() override;

    void CalcAtTopSpeed1(bool enabled) override;

    void CalcAtTopSpeed2(bool enabled) override;

    void UseTopSpeed(bool enabled) override;

    void Stop() override;

    /**
     * Advances waypoint steering logic once per task tick.
     */
    int Execute() override;

    [[nodiscard]]
    int GetVal() const;

    bool ProcessSplineMovement();

    bool DriveToNextWaypoint();

    bool FlyToNextWaypoint();

    void UpdatePath(int pathMode, const moho::math::Vector3f& destination, bool allowContinuation);

    void CheckCollisions();

    /**
     * Loads steering runtime fields from one archive lane in serializer order.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves steering runtime fields to one archive lane in serializer order.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    [[nodiscard]]
    static moho::math::Vector3f TrySnapPosToWaypoint(
      const CAiSteeringImpl& steering,
      int index,
      const moho::math::Vector3f& currentPos,
      float tolerance
    );

  public:
    static scfa::RType* sType;

    Unit* mOwnerUnit;
    moho::math::Vector3f mWaypoints[4];
    std::int32_t mWaypointCount;
    std::int32_t mCurrentWaypointIndex;
    ELayer mMovementLayer;
    CUnitMotion* mUnitMotion;
    SCollisionInfo mCollisionInfo;
    CAiPathSpline* mPath;
    moho::math::Vector3f mCollisionAvoidTarget;
    moho::math::Vector3f mDestination;
    std::uint8_t mNeedsWaypointRefresh;
    std::uint8_t mTopSpeedFromCalc1;
    std::uint8_t mTopSpeedFromCalc2;
    std::uint8_t mForceTopSpeed;
    std::uint8_t mPausedForStateTransition;
    std::uint32_t mAheadSlot = 0;  // added in our engine implementation (sim_SteeringAhead): its turn in the stage
    std::uint32_t mAheadEarly = 0; // and its place in the work given out while the navigators run
  };

  /**
   * Allocates and constructs CAiSteeringImpl.
   */
  IAiSteering* AI_CreateSteering(Unit* unit, CUnitMotion* motion, ELayer layer);

  /**
   * Added in our engine implementation (sim_SteeringSleep): what the unit's steering task reads has changed, so it
   * rejoins its stage's walk. Every write that can end its idle state calls this.
   */
  void AI_WakeSteering(const Unit* unit) noexcept;
} // namespace moho
