// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiSteeringImpl.h"
#include "moho/sim/SimConVarAccess.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/utils/Logging.h"
#include "moho/ai/CAiBrain.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/SteeringAhead.h"
#include "moho/console/CConCommand.h"
#include "moho/console/CVarAccess.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector2f.h"
#include "moho/math/Vector3f.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CSimConVarBase.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SimSharedField.h"
#include "platform/NanSign.h"
#include "moho/sim/Sim.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/sim/SimDebugCommandRegistrations.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/math/Box2.h"
#include "moho/math/GeomQueries.h"

using namespace moho;

namespace moho
{
  /**
   * Footprint placement check; defined in CUnitCallTeleport.cpp, declared
   * here with the same shape as CAiBrain.cpp's declaration.
   */
  [[nodiscard]] bool TryBuildStructureAt(
    SCoordsVec2* const tryPos,
    const RUnitBlueprint* const blueprint,
    Sim* const sim,
    const int border,
    const bool wholeMap,
    const bool doCoerce,
    const bool useSkirt
  );
} // namespace moho

namespace
{

  [[nodiscard]] bool IsUnitState(
    const Unit* unit,
    const EUnitState state
  ) noexcept
  {
    if (!unit) {
      return false;
    }
    return unit->IsUnitState(state);
  }

  [[nodiscard]] bool HasFootprintFlag(
    const EFootprintFlags value,
    const EFootprintFlags flag
  ) noexcept
  {
    return (static_cast<std::uint8_t>(value) & static_cast<std::uint8_t>(flag)) != 0u;
  }

  /**
   * `moho::NormalizeVectorInto` by value.
   */
  [[nodiscard]] moho::math::Vector3f NormalizedOrZero(
    const moho::math::Vector3f& source
  ) noexcept
  {
    moho::math::Vector3f out{};
    (void)moho::NormalizeVectorInto(&out, source);
    return out;
  }

  /**
   * The con-var instance's value, read raw.
   */
  [[nodiscard]] float ReadSteeringAirTolerance(
    Sim* const sim
  )
  {
    return moho::ReadSimConVar(sim, moho::gSimConVar_ai_SteeringAirTolerance);
  }

  void UpdateMotionPathPointers(
    CAiSteeringImpl& steering
  )
  {
    // Without a path the inlined block is skipped outright, so whatever spline
    // lanes the motion already holds are left in place rather than cleared.
    if (!steering.mUnitMotion || !steering.mPath) {
      return;
    }

    CPathPoint* current = nullptr;
    CPathPoint* next = nullptr;

    if (steering.mPath && steering.mPath->mCurrentNodeIndex < steering.mPath->mNodeCount) {
      current = steering.mPath->TryGetNode(steering.mPath->mCurrentNodeIndex);
      next = steering.mPath->TryGetNode(steering.mPath->mCurrentNodeIndex + 1U);
    }

    steering.mUnitMotion->mNextWaypoint = current;
    steering.mUnitMotion->mFollowingWaypoint = next;

    if (current && steering.mPath) {
      ++steering.mPath->mCurrentNodeIndex;
    }
  }

  void MotionSetTarget(
    CUnitMotion* const motion,
    const moho::math::Vector3f& target
  )
  {
    if (!motion) {
      return;
    }
    motion->SetTarget(target);
  }

  void MotionSetTarget(
    CUnitMotion* const motion,
    const moho::math::Vector3f& target,
    const moho::math::Vector3f& vec,
    const ELayer layer
  )
  {
    if (!motion) {
      return;
    }
    motion->SetTarget(target, vec, layer);
  }

  void MotionStop(
    CUnitMotion* const motion
  )
  {
    if (!motion) {
      return;
    }
    motion->Stop(nullptr);
  }

  void ApplyTopSpeedPolicy(
    CAiSteeringImpl& steering
  )
  {
    if (!steering.mUnitMotion) {
      return;
    }

    const bool calc1 = steering.mTopSpeedFromCalc1 != 0;
    const bool calc2 = steering.mTopSpeedFromCalc2 != 0;
    const bool useCalc1Selector = steering.mForceTopSpeed != 0;
    steering.mUnitMotion->mAlwaysUseTopSpeed = static_cast<std::uint8_t>(useCalc1Selector ? calc1 : calc2);
  }

  void NotifyNavigatorPathRefresh(
    Unit* unit
  )
  {
    if (!unit || !unit->AiNavigator) {
      return;
    }
    unit->AiNavigator->Func1();
  }

  [[nodiscard]] float ComputeBrakingLeadDistance(
    const moho::math::Vector3f& velocity,
    const RUnitBlueprintPhysics& physics,
    const bool ignoreBraking
  ) noexcept
  {
    if (ignoreBraking) {
      return 0.0f;
    }

    const float speed = velocity.Length() * 10.0f;
    if (physics.MaxAcceleration <= 0.0f) {
      return 0.0f;
    }

    return (speed * speed) / (physics.MaxAcceleration * 2.0f);
  }

  /**
   * Box half of `func_UnitsWillCollide`. Builds the unit's XZ footprint box pushed forward by its braking lead: axis 0
   * is the orientation's right column and axis 1 its forward column.
   */
  [[nodiscard]] moho::math::Box2f BuildCollisionBox2(
    const Unit& unit,
    const moho::math::Vector3f& position,
    const float leadDistance,
    const float inflatedLength
  ) noexcept
  {
    const RUnitBlueprint* const blueprint = unit.GetBlueprint();
    const moho::math::Quaternionf& q = unit.mVarDat.mCurTransform.orient_;

    const moho::math::Vector2f forward{
      ((q.w * q.y) + (q.z * q.x)) * 2.0f,
      1.0f - (((q.y * q.y) + (q.x * q.x)) * 2.0f),
    };
    const moho::math::Vector2f right{
      1.0f - (((q.z * q.z) + (q.y * q.y)) * 2.0f),
      ((q.z * q.x) - (q.w * q.y)) * 2.0f,
    };
    const moho::math::Vector2f center{
      position.x + (forward.x * leadDistance),
      (forward.y * leadDistance) + position.z,
    };
    return moho::math::Box2f(
      center, right, forward, (blueprint->mSizeX + blueprint->mSizeZ) * 0.25f, inflatedLength * 0.5f
    );
  }

  [[nodiscard]] bool UnitsWillCollide(
    const moho::math::Vector3f& primaryVelocity,
    const Unit& secondaryUnit,
    const Unit& primaryUnit,
    const moho::math::Vector3f& primaryPos,
    const moho::math::Vector3f& secondaryPos,
    const moho::math::Vector3f& secondaryVelocity,
    const bool ignoreBraking
  ) noexcept
  {
    const RUnitBlueprint* const primaryBlueprint = primaryUnit.GetBlueprint();
    const RUnitBlueprint* const secondaryBlueprint = secondaryUnit.GetBlueprint();
    if (!primaryBlueprint || !secondaryBlueprint) {
      return false;
    }

    const float primaryLead = ComputeBrakingLeadDistance(primaryVelocity, primaryBlueprint->Physics, ignoreBraking);
    const float secondaryLead =
      ComputeBrakingLeadDistance(secondaryVelocity, secondaryBlueprint->Physics, ignoreBraking);
    const float primaryInflatedLength = primaryBlueprint->mSizeZ + primaryLead;
    const float secondaryInflatedLength = secondaryBlueprint->mSizeZ + secondaryLead;

    const float precheckRadius = primaryInflatedLength + secondaryInflatedLength;
    if (moho::math::Vector3f::DistanceSq3D(primaryPos, secondaryPos) > (precheckRadius * precheckRadius)) {
      return false;
    }

    // The separating-axis test on the two boxes (`moho::math::TestBox2Box2`).
    const moho::math::Box2f primaryBox =
      BuildCollisionBox2(primaryUnit, primaryPos, primaryLead, primaryInflatedLength);
    const moho::math::Box2f secondaryBox =
      BuildCollisionBox2(secondaryUnit, secondaryPos, secondaryLead, secondaryInflatedLength);
    return moho::math::TestBox2Box2(primaryBox, secondaryBox);
  }

  // moho::func_IsSourceUnit is defined at namespace-moho file scope below so
  // COGrid::UnitIsBlocked can invoke it cross-TU by name.

  [[nodiscard]] bool ShouldIgnoreBrakingForCollisionPair(
    const Unit& first,
    const Unit& second
  ) noexcept
  {
    if (first.IsUnitState(UNITSTATE_Attacking) || second.IsUnitState(UNITSTATE_Attacking)) {
      return false;
    }

    if (!first.mInfoCache.HasFormation()) {
      return false;
    }

    return first.mInfoCache.FormationKey() == second.mInfoCache.FormationKey();
  }

  [[nodiscard]] moho::math::Vector3f ResolvePathProbePosition(
    IAiSteering* const steering,
    const moho::math::Vector3f& fallbackPosition
  ) noexcept
  {
    if (!steering) {
      return fallbackPosition;
    }

    const CAiPathSpline* const path = steering->GetPath();
    if (!path) {
      return fallbackPosition;
    }

    const CPathPoint* const node = path->TryGetNode(path->mCurrentNodeIndex);
    return node ? node->mPosition : fallbackPosition;
  }

  [[nodiscard]] float ComputeCollisionSeparationDistance(
    const Unit& first,
    const Unit& second
  ) noexcept
  {
    const RUnitBlueprint* const firstBlueprint = first.GetBlueprint();
    const RUnitBlueprint* const secondBlueprint = second.GetBlueprint();

    const float firstExtent = firstBlueprint ? std::max(firstBlueprint->mSizeX, firstBlueprint->mSizeZ) : 0.0f;
    const float secondExtent = secondBlueprint ? std::max(secondBlueprint->mSizeX, secondBlueprint->mSizeZ) : 0.0f;
    return firstExtent + secondExtent + 0.5f;
  }

  /**
   * Evaluates whether two units are on an immediate collision course and moving
   * toward one another.
   */
  [[nodiscard]] bool IsCollisionApproachThreat(
    const Unit& owner,
    const Unit& collisionUnit,
    const moho::math::Vector3f& ownerPosition,
    const moho::math::Vector3f& collisionPosition,
    const moho::math::Vector3f& ownerVelocity,
    const moho::math::Vector3f& collisionVelocity
  ) noexcept
  {
    const bool ignoreBraking = ShouldIgnoreBrakingForCollisionPair(owner, collisionUnit);
    if (!UnitsWillCollide(
          ownerVelocity, collisionUnit, owner, ownerPosition, collisionPosition, collisionVelocity, ignoreBraking
        )) {
      return false;
    }

    // Closing velocity and live offset, both summed z, x, y.
    const moho::math::Vector3f velocityDelta = collisionVelocity - ownerVelocity;
    const float deltaLengthSq =
      ((velocityDelta.z * velocityDelta.z) + (velocityDelta.x * velocityDelta.x)) + (velocityDelta.y * velocityDelta.y);
    if (!(deltaLengthSq > 1.0e-6f)) {
      return false;
    }

    const moho::math::Vector3f relativePosition = collisionUnit.GetPosition() - owner.GetPosition();
    const float approach = ((relativePosition.z * velocityDelta.z) + (relativePosition.x * velocityDelta.x)) +
      (relativePosition.y * velocityDelta.y);
    return approach < 0.0f;
  }

  void MarkSecondarySteeringForRepath(
    const Unit& owner,
    Unit& collisionUnit,
    const bool sameFormation
  )
  {
    IAiSteering* const collisionSteering = collisionUnit.AiSteering;
    if (!collisionSteering || sameFormation) {
      return;
    }

    if (collisionUnit.mIsNaval) {
      if (!owner.mIsNaval) {
        return;
      }
      collisionSteering->SetCol(COLLISIONTYPE_5, collisionUnit.GetPosition());
      return;
    }

    const bool ownerIgnoresStructures =
      HasFootprintFlag(owner.GetFootprint().mFlags, EFootprintFlags::FPFLAG_IgnoreStructures);
    const bool collisionIgnoresStructures =
      HasFootprintFlag(collisionUnit.GetFootprint().mFlags, EFootprintFlags::FPFLAG_IgnoreStructures);
    if (!collisionIgnoresStructures || ownerIgnoresStructures) {
      collisionSteering->SetCol(COLLISIONTYPE_5, collisionUnit.GetPosition());
    }
  }

  /**
   * Compares the ways of `holder` and `other` and writes what they meet with into the record of `holder`.
   */
  void PredictContact(
    Unit& holder,
    Unit& other
  )
  {
    CAiSteeringImpl& steering = *static_cast<CAiSteeringImpl*>(holder.AiSteering);
    const CAiPathSpline* const holderPath = steering.mPath;
    const CAiPathSpline* const otherPath = other.AiSteering->GetPath();
    if (!holderPath && !otherPath) {
      return;
    }

    SCollisionInfo& info = steering.mCollisionInfo;
    if (info.mUnit.GetObjectPtr() == &other) {
      STEER_NoteRecord(holder);
      ResetCollisionInfo(info);
    }

    const std::int32_t tick = holder.SimulationRef ? static_cast<std::int32_t>(holder.SimulationRef->mCurTick) : 0;
    SContactRecord record{info.mUnit.GetObjectPtr(), info.mPos, info.mCollisionType, info.mTickGate};
    if (
      STEER_FindContact(
        {&holder, holderPath, holderPath ? holderPath->mCurrentNodeIndex : 0u},
        {&other, otherPath, otherPath ? otherPath->mCurrentNodeIndex : 0u},
        tick,
        record
      )
    ) {
      STEER_NoteRecord(holder);
      info.mCollisionType = record.mType;
      info.mPos = record.mPos;
      info.mUnit.Set(&other);
      info.mTickGate = record.mTickGate;
      AI_WakeSteering(&holder); // the record is its steering's
    }
  }

  /**
   * Candidate gather of `CAiSteeringImpl::CheckCollisions` (ahead of this). Sphere-queries the occupation grid around
   * the owner, in grid order.
   */
  void CollectUnitsNearPath(
    const CAiSteeringImpl& steering,
    scfa::core::FastVectorN<Unit*, 20>& units
  )
  {
    Unit* const owner = steering.mOwnerUnit;
    if (!owner->SimulationRef || !owner->SimulationRef->mOGrid) {
      return;
    }

    const moho::math::Sphere3f querySphere{owner->GetPosition(), STEER_LookRadius(*owner, steering.mPath)};
    scfa::core::FastVectorN<CollisionResult, 20> collisions{};
    owner->SimulationRef->mOGrid->ForAllEntitiesIterator(collisions, ENTITYTYPE_Unit, querySphere);
    for (const CollisionResult& hit : collisions) {
      Entity* const entity = hit.sourceEntity;
      Unit* const candidate = entity ? entity->IsUnit() : nullptr;
      if (candidate && !func_IsSourceUnit(2, *owner, candidate) && candidate->AiSteering) {
        units.PushBack(candidate);
      }
    }
  }

  /**
   * Resolves a predicted collision window (`COLLISIONTYPE_1`) into a concrete
   * steering action (`None`, `2`, or `4`) and optional peer repath signal.
   */
  void ResolvePossibleCollisionState(
    CAiSteeringImpl& steering
  )
  {
    Unit* const owner = steering.mOwnerUnit;
    Unit* const collisionUnit = steering.mCollisionInfo.mUnit.GetObjectPtr();
    if (!owner || !collisionUnit || !owner->AiSteering) {
      return;
    }

    // Live positions and the owner's motion flag.
    moho::math::Vector3f ownerPosition = owner->GetPosition();
    moho::math::Vector3f collisionPosition = collisionUnit->GetPosition();
    const bool ownerMoving = moho::math::Vector3f::LengthSq(owner->GetVelocity()) > 0.0f;

    // A flying collider is told to hold position when it is a real threat; the
    // owner's own collision state clears.
    const RUnitBlueprint* const collisionBlueprint = collisionUnit->GetBlueprint();
    if (collisionBlueprint->Air.CanFly && collisionUnit->UnitMotion) {
      if (
        !collisionUnit->AiTransport &&
        IsCollisionApproachThreat(
          *owner, *collisionUnit, ownerPosition, collisionPosition, owner->GetVelocity(), collisionUnit->GetVelocity()
        )
      ) {
        MotionSetTarget(
          collisionUnit->UnitMotion, collisionUnit->GetPosition(), moho::math::Vector3f::Zero(), LAYER_Air
        );
      }

      steering.SetCol(COLLISIONTYPE_None, owner->GetPosition());
      return;
    }

    // Each side is judged at its current path node.
    ownerPosition = ResolvePathProbePosition(owner->AiSteering, ownerPosition);
    collisionPosition = ResolvePathProbePosition(collisionUnit->AiSteering, collisionPosition);

    Sim* const sim = owner->SimulationRef;
    sim->Logf(
      "  ResolvePossibleCollision(0x%08x @ <%.2f,%.2f,%2.f>, 0x%08x @ <%.2f,%.2f,%2.f>)\n",
      static_cast<std::uint32_t>(owner->GetEntityId()),
      ownerPosition.x,
      ownerPosition.y,
      ownerPosition.z,
      static_cast<std::uint32_t>(collisionUnit->GetEntityId()),
      collisionPosition.x,
      collisionPosition.y,
      collisionPosition.z
    );

    if (
      !(std::sqrt(moho::math::Vector3f::LengthSq(collisionUnit->GetVelocity())) > 0.0f) ||
      !IsCollisionApproachThreat(
        *owner, *collisionUnit, ownerPosition, collisionPosition, owner->GetVelocity(), collisionUnit->GetVelocity()
      )
    ) {
      steering.SetCol(COLLISIONTYPE_None, owner->GetPosition());
      return;
    }

    sim->Logf("    collide.\n");

    const float separationDistance = ComputeCollisionSeparationDistance(*owner, *collisionUnit);
    const bool sameFormation = owner->IsSameFormationLayerWith(collisionUnit);

    // The owner's forward axis, scalar-first.
    const moho::math::Quaternionf& ownerOrient = owner->GetTransform().orient_;
    const moho::math::Vector3f ownerForward{
      ((ownerOrient.w * ownerOrient.y) + (ownerOrient.z * ownerOrient.x)) * 2.0f,
      ((ownerOrient.z * ownerOrient.y) - (ownerOrient.w * ownerOrient.x)) * 2.0f,
      1.0f - (((ownerOrient.y * ownerOrient.y) + (ownerOrient.x * ownerOrient.x)) * 2.0f),
    };

    // Unit direction from the collider to the owner (live positions) and the
    // collider's heading.
    const moho::math::Vector3f collisionToOwner = owner->GetPosition() - collisionUnit->GetPosition();
    const moho::math::Vector3f awayFromCollider = NormalizedOrZero(collisionToOwner);
    const moho::math::Vector3f collisionHeading = NormalizedOrZero(collisionUnit->GetVelocity());

    // Dot products in this function sum y, z, then x.
    const auto dotYZX = [](const moho::math::Vector3f& lhs, const moho::math::Vector3f& rhs) noexcept {
      return ((lhs.y * rhs.y) + (lhs.z * rhs.z)) + (lhs.x * rhs.x);
    };

    constexpr float kConeCos = 0.70700002f;
    if (!(dotYZX(awayFromCollider, collisionHeading) > kConeCos)) {
      sim->Logf("    not within cone.\n");
      steering.SetCol(COLLISIONTYPE_4, owner->GetPosition());
      return;
    }

    sim->Logf("    within cone.\n");
    MarkSecondarySteeringForRepath(*owner, *collisionUnit, sameFormation);

    moho::math::Vector3f basePosition = ownerPosition;
    moho::math::Vector3f avoidDirection{};
    const bool ownerFacesCollider = dotYZX(awayFromCollider, ownerForward) < 0.0f;
    if (ownerMoving && ownerFacesCollider) {
      // Steer by the collider's right axis, picked to point at the owner's
      // side.
      const moho::math::Vector3f ownerHeading = NormalizedOrZero(owner->GetVelocity());
      const moho::math::Quaternionf& colliderOrient = collisionUnit->GetTransform().orient_;
      moho::math::Vector3f side{
        1.0f - (((colliderOrient.z * colliderOrient.z) + (colliderOrient.y * colliderOrient.y)) * 2.0f),
        ((colliderOrient.w * colliderOrient.z) + (colliderOrient.y * colliderOrient.x)) * 2.0f,
        ((colliderOrient.z * colliderOrient.x) - (colliderOrient.w * colliderOrient.y)) * 2.0f,
      };
      const float headingAlignment = dotYZX(ownerHeading, collisionHeading);
      const float sideFacing =
        ((side.y * awayFromCollider.y) + (side.z * awayFromCollider.z)) + (side.x * awayFromCollider.x);
      if (!(sideFacing > 0.0f)) {
        side = {platform::Minus(side.x), platform::Minus(side.y), platform::Minus(side.z)};
      }

      if (headingAlignment > kConeCos) {
        avoidDirection = NormalizedOrZero(awayFromCollider + side);
      } else if (-kConeCos > headingAlignment) {
        // Head-on: sidestep from the collider's live position (the collider,
        // not the owner).
        avoidDirection = side;
        basePosition = collisionUnit->GetPosition();
      } else {
        avoidDirection = NormalizedOrZero(ownerHeading + awayFromCollider);
      }
    } else {
      // Turn the collider's heading by a fixed yaw, toward the owner's side;
      // formation mates turn half as far.
      const float crossY = (collisionToOwner.z * collisionHeading.x) - (collisionHeading.z * collisionToOwner.x);
      const moho::math::Quaternionf* turn = nullptr;
      if (crossY > 0.0f) {
        turn = sameFormation ? &kQuatYawNeg45 : &kQuatYawNeg90;
      } else {
        turn = sameFormation ? &kQuatYawPos45 : &kQuatYawPos90;
      }
      (void)MultQuadVec(&avoidDirection, &collisionHeading, turn);
    }

    // The avoid point is accepted only where the owner's footprint fits.
    const moho::math::Vector3f avoidTarget{
      (avoidDirection.x * separationDistance) + basePosition.x,
      (avoidDirection.y * separationDistance) + basePosition.y,
      (avoidDirection.z * separationDistance) + basePosition.z,
    };
    SCoordsVec2 placement{avoidTarget.x, avoidTarget.z};
    if (!TryBuildStructureAt(&placement, owner->GetBlueprint(), sim, 1, false, false, false)) {
      return;
    }

    steering.SetCol(COLLISIONTYPE_2, avoidTarget);
  }

  [[nodiscard]] moho::math::Vector3f DebugUpAxis() noexcept
  {
    return {0.0f, 1.0f, 0.0f};
  }

  constexpr std::uint32_t kDebugDepthBlockedNode = 0xFF00FF00u;
  constexpr std::uint32_t kDebugDepthTransitionNode = 0xFFFF0000u;
  constexpr std::uint32_t kDebugDepthPathType2Node = 0xFFFF00FFu;
  constexpr std::uint32_t kDebugDepthDefaultNode = 0xFFC0C000u;
  constexpr std::uint32_t kDebugDepthCurrentNode = 0xFFFFFFFFu;
  constexpr std::uint32_t kDebugDepthCollision = 0xFFFF00FFu;
  constexpr float kDebugPathNodeRadius = 0.1f;
  constexpr float kDebugCurrentNodeRadius = 0.3f;
  constexpr std::uint32_t kDebugPathNodePrecision = 6u;
  constexpr std::uint32_t kDebugCurrentNodePrecision = 8u;

  [[nodiscard]] std::uint32_t ResolvePathNodeDebugDepth(
    const CAiPathSpline& path,
    const CPathPoint& node
  ) noexcept
  {
    if (node.mState == PPS_5 || node.mState == PPS_6 || node.mState == PPS_2) {
      return kDebugDepthBlockedNode;
    }

    if (node.mState == PPS_1 || node.mState == PPS_3 || node.mState == PPS_4 || node.mState == PPS_6) {
      return kDebugDepthTransitionNode;
    }

    if (path.mPathType == PT_2) {
      return kDebugDepthPathType2Node;
    }

    return kDebugDepthDefaultNode;
  }

  void DrawPathDebugOverlay(
    const CAiSteeringImpl& steering,
    CDebugCanvas& debugCanvas
  )
  {
    const CAiPathSpline* const path = steering.mPath;
    if (!path) {
      return;
    }

    const CPathPoint* const nodesBegin = path->nodes.begin();
    const CPathPoint* const nodesEnd = path->nodes.end();
    const std::uint32_t drawNodeCount =
      (nodesBegin && nodesEnd && nodesEnd > nodesBegin) ? static_cast<std::uint32_t>(nodesEnd - nodesBegin) : 0u;

    for (std::uint32_t i = 0; i < drawNodeCount; i += 3u) {
      if (i >= path->mNodeCount || !nodesBegin) {
        continue;
      }

      const CPathPoint& node = nodesBegin[i];
      debugCanvas.AddWireCircle(
        DebugUpAxis(),
        node.mPosition,
        kDebugPathNodeRadius,
        ResolvePathNodeDebugDepth(*path, node),
        kDebugPathNodePrecision
      );
    }

    if (path->mCurrentNodeIndex < path->mNodeCount) {
      if (const CPathPoint* const currentNode = path->TryGetNode(path->mCurrentNodeIndex)) {
        debugCanvas.AddWireCircle(
          DebugUpAxis(),
          currentNode->mPosition,
          kDebugCurrentNodeRadius,
          kDebugDepthCurrentNode,
          kDebugCurrentNodePrecision
        );
      }
    }
  }

  void DrawCollisionDebugOverlay(
    const CAiSteeringImpl& steering,
    CDebugCanvas& debugCanvas
  )
  {
    Unit* const collisionUnit = steering.mCollisionInfo.mUnit.GetObjectPtr();
    if (!collisionUnit || !steering.mOwnerUnit) {
      return;
    }

    const moho::math::Vector3f& ownerPos = steering.mOwnerUnit->GetPosition();
    const moho::math::Vector3f& collisionPos = collisionUnit->GetPosition();

    SDebugLine collisionLine{};
    collisionLine.p0 = collisionPos;
    collisionLine.p1 = ownerPos;
    collisionLine.depth0 = static_cast<std::int32_t>(kDebugDepthCollision);
    collisionLine.depth1 = static_cast<std::int32_t>(kDebugDepthCollision);
    debugCanvas.DebugDrawLine(collisionLine);

    float collisionRadius = 0.0f;
    if (const RUnitBlueprint* const collisionBlueprint = collisionUnit->GetBlueprint()) {
      collisionRadius = std::max(collisionBlueprint->mSizeX, collisionBlueprint->mSizeZ);
    }

    debugCanvas.AddWireCircle(
      DebugUpAxis(), collisionPos, collisionRadius, kDebugDepthCollision, kDebugCurrentNodePrecision
    );
  }
} // namespace

/**
 * Decides whether `candidate` should be treated as a "source" (i.e. ignored) relative to `owner` when scanning for
 * blockers/collisions. Returns true to skip the candidate.
 */
bool moho::func_IsSourceUnit(
  const int mode,
  const Unit& owner,
  Unit* candidate
) noexcept
{
  if (
    !candidate || candidate->IsDead() || candidate->DestroyQueued() || candidate == &owner || !candidate->IsMobile() ||
    (mode == 1 && candidate->mVarDat.mCurTransform.pos_ != candidate->mVarDat.mLastTransform.pos_)
  ) {
    return true;
  }

  if (candidate->IsUnitState(UNITSTATE_Attached)) {
    return true;
  }

  if (owner.mVarDat.mLayerMask != candidate->mVarDat.mLayerMask || (owner.mIsNaval && !candidate->mIsNaval)) {
    return true;
  }

  if (candidate->mIsAir && (candidate->mVarDat.mLayerMask == LAYER_Air || candidate->AiTransport != nullptr)) {
    return true;
  }

  if (
    (static_cast<std::uint8_t>(owner.GetFootprint().mFlags) &
     static_cast<std::uint8_t>(EFootprintFlags::FPFLAG_IgnoreStructures)) != 0u &&
    candidate->GetFootprint().mFlags == EFootprintFlags::FPFLAG_None
  ) {
    return true;
  }

  if (owner.IsUnitState(UNITSTATE_WaitingForTransport) && candidate->IsUnitState(UNITSTATE_WaitingForTransport)) {
    if (owner.FocusEntityRef.GetObjectPtr() == candidate->FocusEntityRef.GetObjectPtr()) {
      return true;
    }
  }

  if (owner.IsUnitState(UNITSTATE_Upgrading) && candidate->CreatorRef.GetObjectPtr() == &owner) {
    return true;
  }

  if (mode == 2) {
    return false;
  }

  // mode 1 tail: keep same-army air units, drop candidates waiting for
  // transport when the owner is not, else fall back to build-priority order.
  if (candidate->mIsAir && owner.ArmyRef == candidate->ArmyRef) {
    return true;
  }

  if (!owner.IsUnitState(UNITSTATE_WaitingForTransport) && candidate->IsUnitState(UNITSTATE_WaitingForTransport)) {
    return false;
  }

  // FAF divergence (see moho::kBumpThroughSpamEnabled): an obstacle the owner
  // can simply shove aside is not something to plan around. Placed here, in the
  // mode 1 tail, so it applies to the path planner and the navigator's own
  // blocked tests but leaves mode 2 - steering avoidance, leader searches, and
  // `Sim::DoCollisionsFor`'s own scan - untouched. Units therefore still slide
  // around each other frame to frame, and the contact still resolves through
  // the mass-weighted impulse split; only the decision to *route around* goes.
  //
  // Without this, `IsHigherPriorityThan` below decides the question on
  // footprint size, and a commander loses that comparison to nothing while
  // winning every contact it actually makes. The case it fails on is narrow and
  // exactly the one that hurts: a unit holding UNITSTATE_Moving while
  // physically stalled - a bunched, mutually-wedged spam blob - clears both the
  // "moved this frame" skip at the top of this function and the
  // stationary-yields-to-mover rule in `IsHigherPriorityThan`, then blocks
  // outright. The denser the blob, the more of it is stalled on any given tick.
  if (UnitCanShoveAside(owner, *candidate)) {
    return true;
  }

  // Unit::IsHigherPriorityThan -- the candidate is ignored
  // when the OWNER outranks it. The operands were swapped, so a mover ignored
  // exactly the units that outrank it and planned around the ones it should
  // push past (replay 26935800 beat 659: an engineer in the swept lane was
  // skipped and the navigator advanced 4 cells too far).
  return owner.IsHigherPriorityThan(candidate);
}

float moho::STEER_LookRadius(
  const Unit& owner,
  const CAiPathSpline* const path
) noexcept
{
  const RUnitBlueprint* const blueprint = owner.GetBlueprint();
  if (!blueprint) {
    return 0.0f;
  }

  const float unitRadius = std::max(blueprint->mSizeX, blueprint->mSizeZ);
  const std::size_t pathNodeCount = path ? path->nodes.size() : 0u;
  const float pathTravelDistance = static_cast<float>(pathNodeCount) * blueprint->Physics.MaxSpeed * 0.1f;
  const float brakingDistance = (blueprint->Physics.MaxAcceleration > 0.0f)
    ? (blueprint->Physics.MaxSpeed * blueprint->Physics.MaxSpeed) / (blueprint->Physics.MaxAcceleration * 2.0f)
    : 0.0f;
  return pathTravelDistance + brakingDistance + unitRadius;
}

ELookRole moho::STEER_LookRole(
  const Unit& owner,
  const Unit& candidate,
  const CAiPathSpline* const path
) noexcept
{
  if (path && path->mPathType == PT_2) {
    return ELookRole::None;
  }

  // Same army (Entity::ArmyRef) and the candidate does not outrank the owner, so the candidate yields. The call is
  // candidate->IsHigherPriorityThan(owner).
  if (candidate.ArmyRef == owner.ArmyRef && !candidate.IsHigherPriorityThan(&owner)) {
    return ELookRole::Yields;
  }

  // The owner only yields to a unit on a path or one that can fly.
  if (!path) {
    const RUnitBlueprint* const blueprint = candidate.GetBlueprint();
    if (!blueprint || !blueprint->Air.CanFly) {
      return ELookRole::None;
    }
  }
  return ELookRole::Yielded;
}

bool moho::STEER_FindContact(
  const SContactSide& holder,
  const SContactSide& other,
  const std::int32_t tick,
  SContactRecord& record
) noexcept
{
  const Unit& holderUnit = *holder.mUnit;
  const Unit& otherUnit = *other.mUnit;
  const bool ignoreBraking = ShouldIgnoreBrakingForCollisionPair(holderUnit, otherUnit);

  // Each walk starts from its own unit's live position, which is what a unit without a path keeps for the whole scan.
  moho::math::Vector3f holderPos = holderUnit.GetPosition();
  moho::math::Vector3f otherPos = otherUnit.GetPosition();
  moho::math::Vector3f prevHolderPos = holderPos;
  moho::math::Vector3f prevOtherPos = otherPos;
  moho::math::Vector3f holderVelocity = moho::math::Vector3f::Zero();
  moho::math::Vector3f otherVelocity = moho::math::Vector3f::Zero();

  const auto distanceSq = [](const moho::math::Vector3f& lhs, const moho::math::Vector3f& rhs) noexcept {
    const float dx = lhs.x - rhs.x;
    const float dy = lhs.y - rhs.y;
    const float dz = lhs.z - rhs.z;
    return ((dz * dz) + (dy * dy)) + (dx * dx);
  };

  for (std::int32_t pathStep = 0;; pathStep += 3) {
    if (record.mType == COLLISIONTYPE_1 && record.mTickGate < (pathStep + tick)) {
      return false;
    }

    if (holder.mPath) {
      const CPathPoint* const node = holder.mPath->TryGetNode(holder.mNode + static_cast<std::uint32_t>(pathStep));
      if (!node) {
        return false;
      }
      holderPos = node->mPosition;
      holderVelocity = (pathStep == 0) ? holderUnit.GetVelocity() : (holderPos - prevHolderPos);
      prevHolderPos = holderPos;
    }

    if (other.mPath) {
      const CPathPoint* const node = other.mPath->TryGetNode(other.mNode + static_cast<std::uint32_t>(pathStep));
      if (!node) {
        return false;
      }
      otherPos = node->mPosition;
      otherVelocity = (pathStep == 0) ? otherUnit.GetVelocity() : (otherPos - prevOtherPos);
      prevOtherPos = otherPos;
    }

    if (UnitsWillCollide(holderVelocity, otherUnit, holderUnit, holderPos, otherPos, otherVelocity, ignoreBraking)) {
      const float knownDistanceSq = record.mUnit != nullptr ? distanceSq(holderPos, record.mPos) : 9999.0f;
      if (knownDistanceSq > distanceSq(holderPos, otherPos)) {
        record = {&otherUnit, otherPos, COLLISIONTYPE_1, pathStep + tick};
        return true;
      }
    }
  }
}

void moho::STEER_LookAmong(
  CAiSteeringImpl& steering,
  Unit* const* const units,
  const std::size_t count
)
{
  Unit& owner = *steering.mOwnerUnit;
  scfa::core::FastVectorN<Unit*, 10> preferred;
  scfa::core::FastVectorN<Unit*, 10> deferred;
  for (std::size_t i = 0; i < count; ++i) {
    Unit* const candidate = units[i];
    switch (STEER_LookRole(owner, *candidate, candidate->AiSteering->GetPath())) {
    case ELookRole::Yielded:
      preferred.PushBack(candidate);
      break;
    case ELookRole::Yields:
      deferred.PushBack(candidate);
      break;
    default:
      break;
    }
  }

  for (Unit* const candidate : preferred) {
    PredictContact(owner, *candidate);
  }
  for (Unit* const candidate : deferred) {
    PredictContact(*candidate, owner);
  }
}

scfa::RType* CAiSteeringImpl::sType = nullptr;

namespace
{
} // namespace

CAiSteeringImpl::CAiSteeringImpl()
  : CTask(nullptr, false)
  , mOwnerUnit(nullptr)
  , mWaypoints{}
  , mWaypointCount(0)
  , mCurrentWaypointIndex(0)
  , mMovementLayer(LAYER_None)
  , mUnitMotion(nullptr)
  , mCollisionInfo{}
  , mPath(nullptr)
  , mCollisionAvoidTarget(moho::math::Vector3f::Zero())
  , mDestination(moho::math::Vector3f::Zero())
  , mNeedsWaypointRefresh(0)
  , mTopSpeedFromCalc1(0)
  , mTopSpeedFromCalc2(0)
  , mForceTopSpeed(0)
  , mPausedForStateTransition(0)
{
  ResetCollisionInfo(mCollisionInfo);
}

CAiSteeringImpl::CAiSteeringImpl(
  Unit* const unit,
  CUnitMotion* const motion,
  const ELayer layer
)
  : CAiSteeringImpl()
{
  mOwnerUnit = unit;
  mMovementLayer = layer;
  mUnitMotion = motion;
  mDestination = moho::math::Vector3f::NaN();
  mCollisionAvoidTarget = moho::math::Vector3f::Zero();

  CAiBrain* brain = nullptr;
  if (mOwnerUnit && mOwnerUnit->ArmyRef) {
    brain = mOwnerUnit->ArmyRef->GetArmyBrain();
  }

  if (brain && brain->mAttackerThreadStage) {
    CTask::CreateTaskThread(static_cast<CTask*>(this), brain->mAttackerThreadStage, false);
  }
}

CAiSteeringImpl::~CAiSteeringImpl()
{
  STEER_BeforeOther(); // sim_SteeringAhead
  Stop();
  if (mPath) {
    delete mPath;
    mPath = nullptr;
  }
  ResetCollisionInfo(mCollisionInfo);
}

/**
 * Loads steering runtime fields from one archive lane in serializer order.
 */
void CAiSteeringImpl::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};

  scfa::RType* const taskType = scfa::CachedLookup<CTask>(CTask::sType);
  SCFA_ASSERT(taskType != nullptr);
  if (!taskType) {
    return;
  }
  archive->Read(taskType, static_cast<CTask*>(this), ownerRef);

  CAiPathSpline* loadedPath = nullptr;
  archive->ReadPointerOwned(&loadedPath, &ownerRef);
  CAiPathSpline* const previousPath = mPath;
  mPath = loadedPath;
  if (previousPath) {
    previousPath->~CAiPathSpline();
  }

  archive->ReadPointer(&mOwnerUnit, &ownerRef);
  {
    unsigned int value{};
    archive->ReadUInt(&value);
    mWaypointCount = static_cast<decltype(mWaypointCount)>(value);
  }

  scfa::RType* const vector3Type = scfa::RTypeOf<moho::math::Vector3f>();
  SCFA_ASSERT(vector3Type != nullptr);
  if (!vector3Type) {
    return;
  }

  moho::math::Vector3f overflowWaypointSink = moho::math::Vector3f::Zero();
  const std::uint32_t waypointCount = static_cast<std::uint32_t>(mWaypointCount);
  for (std::uint32_t index = 0; index < waypointCount; ++index) {
    void* const waypointTarget =
      (index < 4u) ? static_cast<void*>(&mWaypoints[index]) : static_cast<void*>(&overflowWaypointSink);
    archive->Read(vector3Type, waypointTarget, ownerRef);
  }

  {
    unsigned int value{};
    archive->ReadUInt(&value);
    mCurrentWaypointIndex = static_cast<decltype(mCurrentWaypointIndex)>(value);
  }

  scfa::RType* const layerType = scfa::RTypeOf<ELayer>();
  SCFA_ASSERT(layerType != nullptr);
  if (!layerType) {
    return;
  }
  archive->Read(layerType, &mMovementLayer, ownerRef);

  archive->ReadPointer(&mUnitMotion, &ownerRef);

  scfa::RType* const collisionInfoType = scfa::RTypeOf<SCollisionInfo>();
  SCFA_ASSERT(collisionInfoType != nullptr);
  if (!collisionInfoType) {
    return;
  }
  archive->Read(collisionInfoType, &mCollisionInfo, ownerRef);

  archive->Read(vector3Type, &mCollisionAvoidTarget, ownerRef);
  archive->Read(vector3Type, &mDestination, ownerRef);

  bool flag = false;
  archive->ReadBool(&flag);
  mNeedsWaypointRefresh = static_cast<std::uint8_t>(flag ? 1u : 0u);
  archive->ReadBool(&flag);
  mTopSpeedFromCalc1 = static_cast<std::uint8_t>(flag ? 1u : 0u);
  archive->ReadBool(&flag);
  mTopSpeedFromCalc2 = static_cast<std::uint8_t>(flag ? 1u : 0u);
  archive->ReadBool(&flag);
  mForceTopSpeed = static_cast<std::uint8_t>(flag ? 1u : 0u);
  archive->ReadBool(&flag);
  mPausedForStateTransition = static_cast<std::uint8_t>(flag ? 1u : 0u);
}

/**
 * Writes steering runtime fields into one write-archive lane in the same order
 * as `MemberDeserialize`.
 */
void CAiSteeringImpl::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};

  scfa::RType* const taskType = scfa::CachedLookup<CTask>(CTask::sType);
  SCFA_ASSERT(taskType != nullptr);
  if (!taskType) {
    return;
  }
  archive->Write(taskType, static_cast<const CTask*>(this), ownerRef);

  archive->WritePointer<moho::CAiPathSpline>(mPath, scfa::TrackedPointerState::Owned, ownerRef);

  archive->WritePointer<moho::Unit>(mOwnerUnit, scfa::TrackedPointerState::Unowned, ownerRef);

  archive->WriteUInt(static_cast<unsigned int>(mWaypointCount));

  scfa::RType* const vector3Type = scfa::RTypeOf<moho::math::Vector3f>();
  SCFA_ASSERT(vector3Type != nullptr);
  if (!vector3Type) {
    return;
  }

  const std::uint32_t waypointCount = static_cast<std::uint32_t>(mWaypointCount);
  for (std::uint32_t index = 0; index < waypointCount; ++index) {
    archive->Write(vector3Type, &mWaypoints[index], ownerRef);
  }

  archive->WriteUInt(static_cast<unsigned int>(mCurrentWaypointIndex));

  scfa::RType* const layerType = scfa::RTypeOf<ELayer>();
  SCFA_ASSERT(layerType != nullptr);
  if (!layerType) {
    return;
  }
  archive->Write(layerType, &mMovementLayer, ownerRef);

  archive->WritePointer<moho::CUnitMotion>(mUnitMotion, scfa::TrackedPointerState::Unowned, ownerRef);

  scfa::RType* const collisionInfoType = scfa::RTypeOf<SCollisionInfo>();
  SCFA_ASSERT(collisionInfoType != nullptr);
  if (!collisionInfoType) {
    return;
  }
  archive->Write(collisionInfoType, &mCollisionInfo, ownerRef);
  archive->Write(vector3Type, &mCollisionAvoidTarget, ownerRef);
  archive->Write(vector3Type, &mDestination, ownerRef);

  archive->WriteBool(mNeedsWaypointRefresh != 0u);
  archive->WriteBool(mTopSpeedFromCalc1 != 0u);
  archive->WriteBool(mTopSpeedFromCalc2 != 0u);
  archive->WriteBool(mForceTopSpeed != 0u);
  archive->WriteBool(mPausedForStateTransition != 0u);
}

CUnitMotion* CAiSteeringImpl::SetWaypoints(
  const moho::math::Vector3f* const waypoints,
  const int waypointCount
)
{
  AI_WakeSteering(mOwnerUnit);
  const int clampedCount = (waypoints != nullptr) ? std::clamp(waypointCount, 0, 4) : 0;
  if (clampedCount > 0) {
    STEER_NoteWaypoint(*this); // sim_SteeringAhead
  } else {
    STEER_BeforeChange(*this);
  }
  SIM_SharedWrite(mWaypointCount, clampedCount); // SimSharedField.h

  // Sim-log trace of the waypoint list.
  Sim* const sim = (mOwnerUnit != nullptr) ? mOwnerUnit->SimulationRef : nullptr;
  if (sim != nullptr) {
    sim->Logf("  0x%08x->SetWaypoints(%d", static_cast<std::uint32_t>(mOwnerUnit->GetEntityId()), waypointCount);
  }
  for (int i = 0; i < clampedCount; ++i) {
    mWaypoints[i] = waypoints[i];
    if (sim != nullptr) {
      sim->Logf(", <%f,%f>", static_cast<double>(waypoints[i].x), static_cast<double>(waypoints[i].z));
    }
  }
  SIM_SharedWrite(mCurrentWaypointIndex, 0);
  if (sim != nullptr) {
    sim->Logf(")\n");
  }

  if (clampedCount > 0) {
    SIM_SharedWrite(mNeedsWaypointRefresh, 1u);
    STEER_WaypointsSet(*this);
    return mUnitMotion;
  }

  mDestination = moho::math::Vector3f::NaN();

  if (mPath) {
    ResetCollisionInfo(mCollisionInfo);

    if (mOwnerUnit && !mOwnerUnit->IsDead() && !mOwnerUnit->IsBeingBuilt() && !mOwnerUnit->DestroyQueued()) {
      mPath->Update(mOwnerUnit, 3);
    }

    CheckCollisions();
    UpdateMotionPathPointers(*this);
  }

  SIM_SharedWrite(mNeedsWaypointRefresh, 0u);
  return mUnitMotion;
}

int CAiSteeringImpl::GetWaypoints(
  moho::math::Vector3f* const outWaypoints
) const
{
  if (!outWaypoints) {
    return mWaypointCount;
  }

  for (int i = 0; i < 4; ++i) {
    outWaypoints[i] = mWaypoints[i];
  }

  return mWaypointCount;
}

moho::math::Vector3f CAiSteeringImpl::GetWaypoint() const
{
  if (mWaypointCount <= 0) {
    return moho::math::Vector3f::Zero();
  }

  return mWaypoints[mWaypointCount - 1];
}

bool CAiSteeringImpl::IsDone() const
{
  return mCurrentWaypointIndex >= mWaypointCount;
}

SCollisionInfo* CAiSteeringImpl::GetColInfo()
{
  return &mCollisionInfo;
}

/**
 * Stores the collision response type and its target point; the
 * predicted contact point in `mCollisionInfo.mPos` is left untouched.
 */
void CAiSteeringImpl::SetCol(
  const ECollisionType type,
  const moho::math::Vector3f& position
)
{
  STEER_BeforeChange(*this);
  if (mOwnerUnit) {
    STEER_NoteRecord(*mOwnerUnit);
  }
  mCollisionInfo.mCollisionType = type;
  mCollisionAvoidTarget = position;
  AI_WakeSteering(mOwnerUnit);
}

CAiPathSpline* CAiSteeringImpl::GetPath()
{
  return mPath;
}

void CAiSteeringImpl::CalcAtTopSpeed1(
  const bool enabled
)
{
  STEER_NoteWaypoint(*this); // sim_SteeringAhead
  SIM_SharedWrite(mTopSpeedFromCalc1, static_cast<std::uint8_t>(enabled));
  ApplyTopSpeedPolicy(*this);
}

void CAiSteeringImpl::CalcAtTopSpeed2(
  const bool enabled
)
{
  STEER_NoteWaypoint(*this); // sim_SteeringAhead
  SIM_SharedWrite(mTopSpeedFromCalc2, static_cast<std::uint8_t>(enabled));
  ApplyTopSpeedPolicy(*this);
}

void CAiSteeringImpl::UseTopSpeed(
  const bool enabled
)
{
  STEER_NoteWaypoint(*this); // sim_SteeringAhead
  SIM_SharedWrite(mForceTopSpeed, static_cast<std::uint8_t>(enabled));
}

int CAiSteeringImpl::GetVal() const
{
  if (SIM_SharedRead(mForceTopSpeed) != 0) { // SimSharedField.h
    return SIM_SharedRead(mTopSpeedFromCalc1) != 0;
  }
  return SIM_SharedRead(mTopSpeedFromCalc2) != 0;
}

moho::math::Vector3f CAiSteeringImpl::TrySnapPosToWaypoint(
  const CAiSteeringImpl& steering,
  const int index,
  const moho::math::Vector3f& currentPos,
  const float tolerance
)
{
  if (index < 0 || index >= steering.mWaypointCount) {
    return moho::math::Vector3f::Zero();
  }

  const moho::math::Vector3f waypoint = steering.mWaypoints[index];
  if (!moho::math::Vector3f::IsntNaN(&waypoint)) {
    scfa::Logf(
      "INVALID POINT!!!! index=%d, pathSize=%d, x=%f, y=%f, z=%f",
      index,
      steering.mWaypointCount,
      waypoint.x,
      waypoint.y,
      waypoint.z
    );
  }

  const bool hasNext = (index + 1) < steering.mWaypointCount;
  const float dist = std::sqrt(moho::math::Vector3f::DistanceSqXZ(currentPos, waypoint));
  if (!hasNext || dist >= tolerance) {
    return waypoint;
  }

  moho::math::Vector3f delta = steering.mWaypoints[index + 1] - waypoint;
  (void)moho::VecLimitLengthTo(&delta, tolerance - dist);
  return waypoint + delta;
}

void CAiSteeringImpl::Stop()
{
  if (mPath) {
    STEER_BeforeChange(*this);
    const bool hadRemaining = mPath->mCurrentNodeIndex < mPath->nodes.size();
    delete mPath;
    mPath = nullptr;

    mCollisionAvoidTarget = moho::math::Vector3f::Zero();
    if (mOwnerUnit) {
      STEER_NoteRecord(*mOwnerUnit);
    }
    ResetCollisionInfo(mCollisionInfo);

    if (hadRemaining) {
      CheckCollisions();
    }
  }

  CUnitMotion* const motion = mUnitMotion;
  if (motion) {
    motion->mNextWaypoint = nullptr;
    motion->mFollowingWaypoint = nullptr;
  }

  MotionStop(mUnitMotion);
}

void CAiSteeringImpl::UpdatePath(
  const int pathMode,
  const moho::math::Vector3f& destination,
  const bool allowContinuation
)
{
  STEER_BeforeChange(*this);
  if (mOwnerUnit) {
    STEER_NoteRecord(*mOwnerUnit);
  }
  ResetCollisionInfo(mCollisionInfo);

  if (!mPath) {
    mPath = new CAiPathSpline();
  }

#if SCFA_ARCH_64BIT
  if (
    steering_ahead::gPhase == steering_ahead::EPhase::Walk &&
    steering_ahead::TakePath(*this, pathMode, destination, allowContinuation)
  ) {
    return; // added in our engine implementation (sim_SteeringAhead)
  }
#endif

  if (!mOwnerUnit || mOwnerUnit->IsDead() || mOwnerUnit->IsBeingBuilt() || mOwnerUnit->DestroyQueued()) {
    return;
  }

  if (pathMode == 4 || pathMode == 3) {
    mPath->Update(mOwnerUnit, pathMode);
    return;
  }

  if (!moho::math::Vector3f::IsInvalid(destination)) {
    mPath->Generate(mOwnerUnit, destination, pathMode, allowContinuation);
  }
}

/**
 * Skips dead, being-built, destroy-queued and submerged owners, clears the collision state.
 */
void CAiSteeringImpl::CheckCollisions()
{
  if (!mOwnerUnit) {
    return;
  }

  if (
    mOwnerUnit->IsDead() || mOwnerUnit->IsBeingBuilt() || mOwnerUnit->DestroyQueued() ||
    mOwnerUnit->mVarDat.mLayerMask == LAYER_Sub
  ) {
    return;
  }

#if SCFA_ARCH_64BIT
  ++steering_ahead::gLooks;
  if (steering_ahead::gPhase == steering_ahead::EPhase::Walk && steering_ahead::TakeLook(*this)) {
    return; // added in our engine implementation (sim_SteeringAhead)
  }
#endif
  STEER_BeforeChange(*this);
  STEER_NoteRecord(*mOwnerUnit);
  ResetCollisionInfo(mCollisionInfo);
  scfa::core::FastVectorN<Unit*, 20> units;
  CollectUnitsNearPath(*this, units);
  STEER_LookAmong(*this, units.begin(), units.size());
}

bool CAiSteeringImpl::ProcessSplineMovement()
{
  if (!mOwnerUnit) {
    return false;
  }

  Sim* const sim = mOwnerUnit->SimulationRef;
  CUnitMotion* const motion = mUnitMotion;
  bool doPathRefresh = false;
  bool allowContinuation = false;

  if (sim) {
    sim->Logf("  0x%08x->ProcessSplineMovement()\n", static_cast<std::uint32_t>(mOwnerUnit->GetEntityId()));
  }

  if (motion && motion->mIsBeingPushed != 0) {
    if (sim) {
      sim->Logf("    pushed!\n");
    }
    if (mPath) {
      Stop();
    }

    const RUnitBlueprint* const blueprint = mOwnerUnit->GetBlueprint();
    const float maxSpeed = blueprint ? blueprint->Physics.MaxSpeed : 0.0f;
    const float velocityLen = mOwnerUnit->GetVelocity().Length();

    if ((maxSpeed * 0.01f) > velocityLen) {
      motion->mIsBeingPushed = 0;
      // The path refresh toward the stored destination belongs to clearing a
      // state-transition pause; a plain push that settles leaves the steering
      // without a path (the motion then holds position).
      if (motion->mInStateTransition != 0) {
        motion->mInStateTransition = 0;
        NotifyNavigatorPathRefresh(mOwnerUnit);

        if (!moho::math::Vector3f::IsInvalid(mDestination)) {
          doPathRefresh = true;
          allowContinuation = true;
        }
      }
    }
  } else {
    if (mPath && (mPath->mCurrentNodeIndex + 1U) >= mPath->mNodeCount) {
      if (moho::math::Vector3f::IsInvalid(mDestination) || mOwnerUnit->IsAtPosition(mDestination)) {
        Stop();
        return true;
      }

      doPathRefresh = true;
      allowContinuation = false;
    }
  }

  if (doPathRefresh) {
    UpdatePath(GetVal(), mDestination, allowContinuation);
    CheckCollisions();
  }

  if (mPausedForStateTransition == 0) {
    if (IsUnitState(mOwnerUnit, UNITSTATE_Immobile) || mOwnerUnit->mUnitVarDat.mStunTicks != 0) {
      mPausedForStateTransition = 1;
      Stop();
      return false;
    }
  } else if (!IsUnitState(mOwnerUnit, UNITSTATE_Immobile) && mOwnerUnit->mUnitVarDat.mStunTicks == 0) {
    if (
      IsUnitState(mOwnerUnit, UNITSTATE_Moving) || IsUnitState(mOwnerUnit, UNITSTATE_Patrolling) ||
      IsUnitState(mOwnerUnit, UNITSTATE_Attacking)
    ) {
      UpdatePath(GetVal(), mDestination, true);
      CheckCollisions();
    }
    mPausedForStateTransition = 0;
  }

  if (mPausedForStateTransition == 0) {
    if (mCollisionInfo.mCollisionType == COLLISIONTYPE_5) {
      UpdatePath(4, mDestination, true);
    } else if (
      mCollisionInfo.mCollisionType == COLLISIONTYPE_1 && sim &&
      static_cast<std::int32_t>(sim->mCurTick) >= mCollisionInfo.mTickGate
    ) {
      ResolvePossibleCollisionState(*this);

      switch (mCollisionInfo.mCollisionType) {
      case COLLISIONTYPE_None:
        if (!moho::math::Vector3f::IsInvalid(mDestination)) {
          if (!mPath || mPath->mCurrentNodeIndex >= mPath->mNodeCount) {
            UpdatePath(GetVal(), mDestination, true);
            MotionSetTarget(mUnitMotion, mDestination);
          }
          CheckCollisions();
        }
        break;
      case COLLISIONTYPE_2:
        MotionSetTarget(mUnitMotion, mCollisionAvoidTarget);
        UpdatePath(2, mCollisionAvoidTarget, true);
        mCollisionAvoidTarget = moho::math::Vector3f::Zero();
        break;
      case COLLISIONTYPE_3:
        NotifyNavigatorPathRefresh(mOwnerUnit);
        break;
      // The jump table covers types 0..4 only.
      case COLLISIONTYPE_4:
        UpdatePath(4, mDestination, true);
        break;
      default:
        break;
      }
    }

    UpdateMotionPathPointers(*this);
  }

  return false;
}

bool CAiSteeringImpl::DriveToNextWaypoint()
{
  if (mOwnerUnit && mOwnerUnit->SimulationRef) {
    mOwnerUnit->SimulationRef->Logf(
      "  0x%08x->DriveToNextWaypoint()\n", static_cast<std::uint32_t>(mOwnerUnit->GetEntityId())
    );
  }

  const bool processResult = ProcessSplineMovement();
  const bool refreshPending = mNeedsWaypointRefresh != 0;

  if (!refreshPending) {
    if (processResult) {
      return true;
    }
    if (mPath) {
      return false;
    }
  }

  if (mCurrentWaypointIndex == mWaypointCount) {
    return true;
  }

  if (!refreshPending) {
    return processResult;
  }

  const moho::math::Vector3f currentPos = mOwnerUnit ? mOwnerUnit->GetPosition() : moho::math::Vector3f::Zero();
  mDestination = TrySnapPosToWaypoint(*this, mCurrentWaypointIndex, currentPos, 8.0f);
  mNeedsWaypointRefresh = 0;

  const moho::math::Vector3f waypoint = mWaypoints[mCurrentWaypointIndex];
  if (!mOwnerUnit->IsAtPosition(waypoint)) {
    MotionSetTarget(mUnitMotion, mDestination);
    UpdatePath(GetVal(), mDestination, true);
    CheckCollisions();
    return ProcessSplineMovement();
  }

  return true;
}

bool CAiSteeringImpl::FlyToNextWaypoint()
{
  if (!mOwnerUnit) {
    return true;
  }

  const moho::math::Vector3f currentPos = mOwnerUnit->GetPosition();

  moho::math::Vector3f snapped = moho::math::Vector3f::Zero();
  if (mCurrentWaypointIndex < mWaypointCount) {
    snapped = TrySnapPosToWaypoint(*this, mCurrentWaypointIndex, currentPos, 10.0f);
  } else if (mWaypointCount > 0) {
    snapped = TrySnapPosToWaypoint(*this, mWaypointCount - 1, currentPos, 10.0f);
  } else {
    return true;
  }

  MotionSetTarget(mUnitMotion, snapped, moho::math::Vector3f::Zero(), LAYER_None);

  // `tol*tol > dz*dz + dx*dx`, against the raw con-var value.
  const float airTolerance = ReadSteeringAirTolerance(mOwnerUnit->SimulationRef);
  const float dz = snapped.z - currentPos.z;
  const float dx = snapped.x - currentPos.x;
  return (airTolerance * airTolerance) > ((dz * dz) + (dx * dx));
}

#if SCFA_ARCH_64BIT
namespace
{
  bool sim_SteeringSleep = true;
  TConVar<bool> gTConVar_sim_SteeringSleep(
    "sim_SteeringSleep",
    "With sim_TaskSleep: the steering task of a unit with nowhere to go leaves its stage's walk until a waypoint, a "
    "push, a collision, a stun or an immobile state wakes it (same order, same results). A unit already asleep when "
    "ren_Steering goes on draws no line until then; sim_TaskSleep 0 brings them all back.",
    &sim_SteeringSleep
  );

  /**
   * Whether every run of the task from now on changes nothing until something calls `AI_WakeSteering`.
   */
  [[nodiscard]] bool IsSteeringIdle(
    const CAiSteeringImpl& steering
  ) noexcept
  {
    const Unit* const unit = steering.mOwnerUnit;
    if (
      unit == nullptr || unit->SimulationRef == nullptr || unit->SimulationRef->IsSyncLogOn() || ren_Steering ||
      steering.mCurrentWaypointIndex < steering.mWaypointCount
    ) {
      return false; // the sync log gets a line from each run
    }
    if (steering.mMovementLayer == LAYER_Air || steering.mMovementLayer == LAYER_Orbit) {
      return steering.mWaypointCount <= 0; // one that has flown to its last waypoint still aims there
    }
    return steering.mPath == nullptr && steering.mNeedsWaypointRefresh == 0 &&
      steering.mPausedForStateTransition == 0 && steering.mCollisionInfo.mCollisionType == COLLISIONTYPE_None &&
      (steering.mUnitMotion == nullptr || !steering.mUnitMotion->mIsBeingPushed) &&
      !unit->IsUnitState(UNITSTATE_Immobile) && unit->mUnitVarDat.mStunTicks == 0;
  }

  /**
   * sim_TaskSleepCheck: a task that asked to sleep runs on, and must still have nothing to do unless it was woken.
   */
  [[gnu::noinline]] void CheckSteeringAsleep(
    const CAiSteeringImpl& steering
  ) noexcept
  {
    if (steering_ahead::gPhase == steering_ahead::EPhase::Walk) {
      steering_ahead::TurnBegins(steering);
    }
    CTaskThread* const thread = steering.mOwnerThread;
    if (thread == nullptr || !thread->mCheckAsleep || IsSteeringIdle(steering)) {
      return;
    }
    static int sReported = 0;
    if (++sReported <= 20) {
      scfa::Warnf(
        "TASKSLEEP-CHECK: steering of unit 0x%08x has something to do without a wake",
        static_cast<unsigned>(steering.mOwnerUnit->GetEntityId())
      );
    }
    thread->mCheckAsleep = false;
  }

  /**
   * Never inlined, like the check: `Execute` keeps the shape its stored build profile was recorded with.
   */
  [[gnu::noinline]] void SleepIfIdle(
    const CAiSteeringImpl& steering
  ) noexcept
  {
    if (sim_SteeringSleep && IsSteeringIdle(steering)) {
      TaskSleepRequest(steering.mOwnerThread);
    }
    if (steering_ahead::gPhase == steering_ahead::EPhase::Walk) {
      steering_ahead::TurnEnds(steering);
    }
  }
} // namespace

void moho::AI_WakeSteering(
  const Unit* const unit
) noexcept
{
  if (unit != nullptr && unit->AiSteering != nullptr) {
    TaskSleepWake(static_cast<CAiSteeringImpl*>(unit->AiSteering)->mOwnerThread);
  }
}
#else
namespace
{
  void CheckSteeringAsleep(
    const CAiSteeringImpl&
  ) noexcept
  {}
  void SleepIfIdle(
    const CAiSteeringImpl&
  ) noexcept
  {}
} // namespace

void moho::AI_WakeSteering(
  const Unit*
) noexcept
{}
#endif

int CAiSteeringImpl::Execute()
{
  CheckSteeringAsleep(*this);
  Sim* const sim = (mOwnerUnit != nullptr) ? mOwnerUnit->SimulationRef : nullptr;
  if (sim && mOwnerUnit) {
    sim->Logf("0x%08x's steering tick.\n", static_cast<std::uint32_t>(mOwnerUnit->GetEntityId()));
  }

  const bool reached =
    (mMovementLayer == LAYER_Air || mMovementLayer == LAYER_Orbit) ? FlyToNextWaypoint() : DriveToNextWaypoint();

  if (reached && mCurrentWaypointIndex < mWaypointCount) {
    ++mCurrentWaypointIndex;
    mNeedsWaypointRefresh = 1;
  }

  if (ren_Steering && sim) {
    CDebugCanvas* const debugCanvas = sim->GetDebugCanvas();
    if (debugCanvas) {
      if (mOwnerUnit) {
        // The owner's blueprint is fetched here (`Unit::GetBlueprint`) before the draw passes.
        (void)mOwnerUnit->GetBlueprint();
      }
      DrawPathDebugOverlay(*this, *debugCanvas);
      DrawCollisionDebugOverlay(*this, *debugCanvas);
    }
  }

  SleepIfIdle(*this);
  return 1;
}

IAiSteering* moho::AI_CreateSteering(
  Unit* const unit,
  CUnitMotion* const motion,
  const ELayer layer
)
{
  return new CAiSteeringImpl(unit, motion, layer);
}

namespace moho
{
  struct CAiSteeringImplSerializer : scfa::SerSaveLoadHelper<CAiSteeringImpl>
  {};
} // namespace moho

namespace
{
  moho::CAiSteeringImplSerializer gCAiSteeringImplSerializer;
} // namespace
