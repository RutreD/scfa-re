// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <atomic>
#include <bit>
#include <vector>

#include "moho/misc/EconomyMath.h"
#include "moho/sim/GroundView.h"
#include "moho/unit/SurfaceMotionMath.h"
#include "moho/core/PartSlab.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/ReconBlip.h"
#include "moho/unit/tasks/CFactoryBuildTask.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SyncWalkChunks.h"
#include "moho/entity/EntityDb.h"
#include "moho/unit/core/TargetGathers.h"
#include "moho/unit/core/UnitPrivate2.h"
#include "moho/collision/AxisAlignedProbe.h"
#include "moho/sim/SimWaterEvents.h"
#include "moho/sim/SimSharedField.h"
#include "moho/console/CConCommand.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
#if SCFA_ARCH_64BIT
  bool sim_UnitLineAlign = true;
  TConVar<bool> gTConVar_sim_UnitLineAlign(
    "sim_UnitLineAlign",
    "64-bit: every unit starts on a cache line and its part block on the line after it, so the members each tick "
    "reads take as few lines as their layout allows (same results). Read at the first unit allocation.",
    &sim_UnitLineAlign
  );

  bool Unit::LineAligned() noexcept
  {
    static const bool active = [] {
      scfa::Logf("sim_UnitLineAlign: %s (read at the first unit allocation)", sim_UnitLineAlign ? "on" : "off");
      return sim_UnitLineAlign;
    }();
    return active;
  }

  bool sim_QueueHint = true;
  TConVar<bool> gTConVar_sim_QueueHint(
    "sim_QueueHint",
    "64-bit: a unit keeps a hint byte that its command and factory queues update when they change, so the movement "
    "update, the formation lookup, the order dispatcher and the sync skip reading an empty or unchanged queue (same "
    "results).",
    &sim_QueueHint
  );

  void Unit::NoteQueueChanged(
    const bool hasCommands
  ) noexcept
  {
    std::atomic_ref<std::uint8_t> hint(mQueueHint);
    if (hasCommands) {
      hint.fetch_or(5u, std::memory_order_relaxed);
    } else {
      hint.fetch_or(1u, std::memory_order_relaxed);
      hint.fetch_and(static_cast<std::uint8_t>(~4u), std::memory_order_relaxed);
    }
  }

  void Unit::NoteFactoryQueueDirty() noexcept
  {
    std::atomic_ref<std::uint8_t>(mQueueHint).fetch_or(2u, std::memory_order_relaxed);
  }

  bool Unit::QueueMayHaveCommands() const noexcept
  {
    if (!sim_QueueHint || (mQueueHint & 4u) != 0u) {
      return true;
    }
    if (sim_SyncUnitDeltaCheck && CommandQueue != nullptr && !CommandQueue->mCommandVec.empty()) {
      static std::uint32_t sMismatches = 0u;
      if (++sMismatches <= 50u) {
        scfa::Warnf(
          "QUEUEHINT mismatch: unit 0x%08x has %u commands, hint says empty",
          static_cast<unsigned>(id_),
          static_cast<unsigned>(CommandQueue->mCommandVec.size())
        );
      }
      return true;
    }
    return false;
  }

  bool Unit::QueueNeedsSyncRefresh() const noexcept
  {
    const std::uint8_t hint = sim_QueueHint ? mQueueHint : 3u;
    return ((hint & 1u) != 0u && CommandQueue != nullptr && CommandQueue->mNeedsRefresh) ||
      ((hint & 2u) != 0u && AiBuilder != nullptr && AiBuilder->BuilderIsFactoryQueueDirty());
  }

  void Unit::ClearQueueSyncHint() noexcept
  {
    std::atomic_ref<std::uint8_t>(mQueueHint).fetch_and(static_cast<std::uint8_t>(~3u), std::memory_order_relaxed);
  }
#endif

  /**
   * Validates whether `moveUnit` can occupy/move through `*pos` while filtering
   * nearby collision occupants against movement/attachment/formation rules.
   */
  bool COORDS_CanMoveAt(
    SOCellPos* pos,
    COGrid* grid,
    Unit* moveUnit,
    bool disallowAttached,
    Unit* ignoreUnit
  )
  {
    if (moveUnit == nullptr) {
      return false;
    }

    // Movement-rule category sets, resolved once up front (order preserved).
    RRuleGameRules* const rules = moveUnit->SimulationRef->mRules;
    const EntityCategorySet* const catFerryBeacon = rules->GetEntityCategory("FERRYBEACON");
    const EntityCategorySet* const catPodStagingPlatform = rules->GetEntityCategory("PODSTAGINGPLATFORM");

    const SFootprint& footprint = moveUnit->GetFootprint();
    const ELayer moveLayer = moveUnit->mVarDat.mLayerMask;
    const bool moveUnitHasStorage = moveUnit->AiTransport != nullptr;

    // Footprint-sized query box: horizontal side = max(sizeX, sizeZ); Y spans
    // [-1000, 1000] (effectively unbounded vertical), anchored at the cell.
    const int maxFootprintSide = std::max<int>(footprint.mSizeX, footprint.mSizeZ);
    moho::math::AxisAlignedBox3f box{};
    box.Min.x = static_cast<float>(pos->x);
    box.Max.x = static_cast<float>(pos->x + maxFootprintSide);
    box.Min.y = -1000.0f;
    box.Max.y = 1000.0f;
    box.Min.z = static_cast<float>(pos->z);
    box.Max.z = static_cast<float>(pos->z + maxFootprintSide);

    scfa::core::FastVectorN<CollisionResult, 10> into{};
    GatherUnmarkedUnitsInBox(*grid, box, into);

    for (const CollisionResult& hit : into) {
      Entity* const source = hit.sourceEntity;
      Unit* const curUnit = (source != nullptr) ? source->IsUnit() : nullptr;

      // Ignore the requested unit and any non-unit occupant.
      if (curUnit == ignoreUnit || curUnit == nullptr) {
        continue;
      }

      // Dead / under-construction / self never block.
      if (curUnit->IsDead()) {
        continue;
      }
      if (curUnit->IsBeingBuilt()) {
        continue;
      }
      if (curUnit == moveUnit) {
        continue;
      }

      // Layer filter: air occupants never block ground movement, and a sub mover
      // is only blocked by occupants sharing its exact layer.
      const ELayer curLayer = curUnit->mVarDat.mLayerMask;
      if (curLayer == LAYER_Air || (moveLayer != curLayer && moveLayer == LAYER_Sub)) {
        continue;
      }

      // A ferry-beacon we ourselves created does not block us.
      if (EntityCategory::HasBlueprint(curUnit->GetBlueprint(), catFerryBeacon)) {
        if (curUnit->GetCreator() == moveUnit) {
          continue;
        }
      }

      // Transport-style blocker: has an AiTransport and is not a pod-staging
      // platform. Otherwise fall through to the general velocity/attachment
      // logic.
      bool blockedByTransport = false;
      if (curUnit->AiTransport != nullptr) {
        if (!EntityCategory::HasBlueprint(curUnit->GetBlueprint(), catPodStagingPlatform)) {
          blockedByTransport = true;
        }
      }

      // Both the transport-blocker path and the velocity path converge on the
      // same formation/attached decision. `blockOccupant` requests the
      // "this occupant blocks -> return false" outcome (unless it is attached).
      bool blockOccupant = false;

      if (blockedByTransport) {
        if (curUnit->mVarDat.mLayerMask == LAYER_Air) {
          continue;
        }
        if (disallowAttached) {
          blockOccupant = true;
        } else if (!moveUnit->IsSameFormationLayerWith(curUnit)) {
          blockOccupant = true;
        }
        // else same formation layer -> does not block.
      } else {
        // Velocity path: velocity/compare evaluated before the layer test.
        const moho::math::Vector3f curVel = curUnit->GetVelocity();
        const moho::math::Vector3f kZeroVelocity{0.0f, 0.0f, 0.0f};
        const bool isMoving = curVel != kZeroVelocity;

        if (curUnit->mVarDat.mLayerMask == LAYER_Air) {
          continue;
        }

        if (moveUnitHasStorage) {
          // We are a transport: a moving occupant, or one we are not currently
          // trying to load, does not block us here.
          if (isMoving) {
            continue;
          }
          if (moveUnit->IsUnitState(UNITSTATE_TransportLoading)) {
            continue;
          }
        }

        if (disallowAttached) {
          blockOccupant = true;
        } else if (isMoving) {
          continue;
        } else if (!moveUnit->IsSameFormationLayerWith(curUnit)) {
          blockOccupant = true;
        }
        // else stationary same-formation occupant -> does not block.
      }

      // Shared attachment gate: a blocking occupant still does NOT block if it is
      // itself attached (riding something rather than occupying the cell).
      if (blockOccupant && !curUnit->IsUnitState(UNITSTATE_Attached)) {
        return false;
      }
    }

    return true;
  }

  /**
   * Converts `worldPosition` to the unit footprint's origin cell and asks the occupancy grid whether the unit is
   * blocked there under `mode`. The conversion is the same one `SFootprint::ToCellPos` performs.
   */
  bool UnitIsBlockedAt(
    const moho::math::Vector3f& worldPosition,
    Unit* const unit,
    const int mode
  )
  {
    const SFootprint& footprint = unit->GetFootprint();
    const SOCellPos cellPos = footprint.ToCellPos(worldPosition);
    return COGrid::UnitIsBlocked(cellPos, *unit->SimulationRef->mOGrid, unit, mode);
  }

  /**
   * See the header declaration - density folded over the bounding-box volume.
   */
  float BlueprintCollisionMass(
    const RUnitBlueprint& blueprint
  ) noexcept
  {
    return blueprint.mAverageDensity * blueprint.mSizeZ * blueprint.mSizeY * blueprint.mSizeX;
  }

  /**
   * See the header declaration - the footprint-flag gate on receiving an
   * impulse.
   */
  bool CollisionImpulseAllowed(
    const Unit& pushed,
    const Unit& against
  ) noexcept
  {
    const std::uint8_t pushedFlags = static_cast<std::uint8_t>(pushed.GetFootprint().mFlags);
    const std::uint8_t againstFlags = static_cast<std::uint8_t>(against.GetFootprint().mFlags);
    constexpr std::uint8_t kIgnoreStructures = static_cast<std::uint8_t>(EFootprintFlags::FPFLAG_IgnoreStructures);
    return pushedFlags == static_cast<std::uint8_t>(EFootprintFlags::FPFLAG_None) ||
      ((pushedFlags & kIgnoreStructures) != 0u && (againstFlags & kIgnoreStructures) != 0u);
  }

  /**
   * See the header declaration.
   */
  bool UnitCanShoveAside(
    const Unit& mover,
    const Unit& obstacle
  ) noexcept
  {
    if constexpr (!kBumpThroughSpamEnabled) {
      return false;
    } else {
      if (!obstacle.IsMobile() || obstacle.IsUnitState(UNITSTATE_Immobile)) {
        return false;
      }
      if (!CollisionImpulseAllowed(obstacle, mover)) {
        return false;
      }

      const RUnitBlueprint* const moverBlueprint = mover.GetBlueprint();
      const RUnitBlueprint* const obstacleBlueprint = obstacle.GetBlueprint();
      if (moverBlueprint == nullptr || obstacleBlueprint == nullptr) {
        return false;
      }

      return BlueprintCollisionMass(*moverBlueprint) >
        BlueprintCollisionMass(*obstacleBlueprint) * kBumpThroughMassRatio;
    }
  }

  /**
   * Returns true when `unit` cannot place its footprint at `worldPosition`
   * due to map bounds or occupancy-cap fit checks.
   */
  bool UnitWontFitAt(
    const moho::math::Vector3f& worldPosition,
    const Unit* const unit
  )
  {
    const SFootprint& footprint = unit->GetFootprint();
    const Sim& sim = *unit->SimulationRef;
    const STIMap& mapData = *sim.mMapData;
    const bool useWholeMap = (unit->ArmyRef != nullptr) ? unit->ArmyRef->UseWholeMap() : false;
    if (!mapData.IsWithin(worldPosition, 0.0f, useWholeMap)) {
      return true;
    }

    // `SFootprint::ToCellPos` is the same computation and already rounds
    // correctly, so defer to it rather than open-code a second copy.
    const SOCellPos cellPos = footprint.ToCellPos(worldPosition);

    EOccupancyCaps occupancyCaps = OCCUPY_MobileCheck(footprint, mapData, cellPos);
    if (unit->mVarDat.mLayerMask == LAYER_Water) {
      occupancyCaps =
        static_cast<EOccupancyCaps>(std::to_underlying(occupancyCaps) & ~std::to_underlying(EOccupancyCaps::OC_SUB));
    }

    return std::to_underlying(OCCUPY_FootprintFits(*sim.mOGrid, cellPos, footprint, occupancyCaps)) == 0u;
  }
}

namespace
{
  /**
   * Guard condition from Unit::ToggleScriptBit: state 14 == UNITSTATE_Attached.
   */
  constexpr EUnitState kTransportScriptBitGuardState = UNITSTATE_Attached;
  constexpr std::uint32_t kCommandCapPause = 0x00020000u;  // RULEUCC_Pause
  constexpr std::uint32_t kToggleCapGeneric = 0x00000040u; // RULEUTC_GenericToggle
  constexpr const char* kUnitOnProductionActiveScript = "OnProductionActive";
  constexpr const char* kUnitOnProductionInactiveScript = "OnProductionInActive";

  void ClearGuardFormation(
    Unit* const unit
  )
  {
    if (unit == nullptr) {
      return;
    }

    IFormationInstance* const guardFormation = unit->GuardFormation;
    unit->GuardFormation = nullptr;
    UNIT_NoteSeenInput(*unit); // its guards' ticks read it
    delete guardFormation;
  }

  void AddIntStatCounter(
    StatItem* const statItem,
    const long delta
  ) noexcept
  {
    if (!statItem) {
      return;
    }
    statItem->AddPrimaryBits(static_cast<std::int32_t>(delta));
  }

  /**
   * Resolves one army stat lane by name, synchronizes it as a float, and
   * applies one pointed float delta through `StatItem::AddFloat`.
   */
  std::int32_t AddArmyStatFloatByName(
    CArmyStats* const armyStats,
    float* const deltaValue,
    const char* const statPath
  )
  {
    CArmyStatItem* const statItem = armyStats->TraverseTables(statPath, true);
    statItem->SynchronizeAsFloat();
    return statItem->AddFloat(deltaValue);
  }

  void IncrementArmyBlueprintFloatStat(
    CArmyStats* const armyStats,
    const char* const statPath,
    const RUnitBlueprint* const blueprint,
    const float delta
  )
  {
    if (armyStats == nullptr || statPath == nullptr || blueprint == nullptr) {
      return;
    }

    (void)armyStats->AddBlueprintStatDelta(statPath, blueprint, delta);
  }

  void IncrementArmyIntStatByName(
    CArmyStats* const armyStats,
    const char* const statPath
  )
  {
    if (armyStats == nullptr || statPath == nullptr) {
      return;
    }

    CArmyStatItem* const item = armyStats->GetItem(statPath);
    if (item == nullptr) {
      return;
    }

    item->SynchronizeAsInt();
    AddIntStatCounter(item, 1L);
  }

  [[nodiscard]] bool IsWithinPlayableRectOrNotCommander(
    const Unit& unit
  )
  {
    static const std::string kCommanderCategory = "COMMAND";
    if (!unit.Entity::IsInCategory(kCommanderCategory.c_str())) {
      return true;
    }

    const Sim* const sim = unit.SimulationRef;
    const STIMap* const mapData = (sim != nullptr) ? sim->mMapData : nullptr;
    if (mapData == nullptr) {
      return true;
    }

    const moho::math::Vector3f& position = unit.GetPosition();
    const scfa::Rect2i playableRect = mapData->mPlayableRect;
    return !(
      static_cast<float>(playableRect.x0) > position.x || static_cast<float>(playableRect.z0) > position.z ||
      position.x > static_cast<float>(playableRect.x1) || position.z > static_cast<float>(playableRect.z1)
    );
  }

  [[nodiscard]] std::int32_t PickUniformIndexFromU32(
    const std::uint32_t randomValue,
    const std::uint32_t count
  ) noexcept
  {
    const std::uint64_t product = static_cast<std::uint64_t>(randomValue) * static_cast<std::uint64_t>(count);
    return static_cast<std::int32_t>(product >> 32u);
  }

  [[nodiscard]] bool HasFootprintFlag(
    const EFootprintFlags value,
    const EFootprintFlags flag
  ) noexcept
  {
    return (static_cast<std::uint8_t>(value) & static_cast<std::uint8_t>(flag)) != 0u;
  }

  /**
   * `VAxes3::vZ` is the scalar-first rotation matrix's row 0 (see `VAxes3::VAxes3`'s doc comment in
   * `MathReflection.cpp` for the constructor fix this depends on).
   */
  [[nodiscard]] moho::math::Vector3f ForwardXZ(
    const Unit& unit
  ) noexcept
  {
    const moho::VAxes3 axes(unit.GetTransform().orient_);
    const moho::math::Vector3f flattened{axes.vZ.x, 0.0f, axes.vZ.z};
    moho::math::Vector3f forward{};
    (void)moho::NormalizeVectorInto(&forward, flattened);
    return forward;
  }

  [[nodiscard]] const moho::math::Vector3f& InvalidBombDropSolutionLane() noexcept
  {
    static bool initialized = false;
    static moho::math::Vector3f invalidVector{};

    if (!initialized) {
      invalidVector = moho::math::Vector3f::NaN();
      initialized = true;
    }

    return invalidVector;
  }

  /**
   * Solves one ballistic intercept lane from current/target position, velocity, and gravity; writes NaN-vector lanes
   * when no valid time root exists.
   */
  [[nodiscard]] moho::math::Vector3f* ComputeBombDropAimPoint(
    const moho::math::Vector3f& velocity,
    moho::math::Vector3f* const out,
    const moho::math::Vector3f& gravity,
    const moho::math::Vector3f& targetPosition,
    const moho::math::Vector3f& currentPosition
  ) noexcept
  {
    const float gravityMagnitude =
      std::sqrt((gravity.x * gravity.x) + (gravity.y * gravity.y) + (gravity.z * gravity.z));

    // `-0.0f - g` per lane, then `moho::math::Vector3f::Normalize`.
    moho::math::Vector3f oppositeGravityDirection{
      platform::Minus(gravity.x),
      platform::Minus(gravity.y),
      platform::Minus(gravity.z),
    };
    moho::math::Vector3f::Normalize(&oppositeGravityDirection);
    const moho::math::Vector3f& n = oppositeGravityDirection;

    // Every dot product and squared length below accumulates z first, then x
    // (or y for the squared lengths), then the remaining lane.
    const float velocityAlongGravity = ((velocity.z * n.z) + (velocity.x * n.x)) + (velocity.y * n.y);
    const float projectedSpeedX = n.x * velocityAlongGravity;
    const float projectedSpeedY = velocityAlongGravity * n.y;
    const float projectedSpeedZ = n.z * velocityAlongGravity;
    const float projectedSpeedMagnitude = std::sqrt(
      ((projectedSpeedZ * projectedSpeedZ) + (projectedSpeedY * projectedSpeedY)) + (projectedSpeedX * projectedSpeedX)
    );

    const float deltaX = currentPosition.x - targetPosition.x;
    const float deltaY = currentPosition.y - targetPosition.y;
    const float deltaZ = currentPosition.z - targetPosition.z;
    const float targetDeltaAlongGravity = ((deltaZ * n.z) + (deltaX * n.x)) + (deltaY * n.y);

    const float projectedDistanceX = n.x * targetDeltaAlongGravity;
    const float projectedDistanceY = targetDeltaAlongGravity * n.y;
    const float projectedDistanceZ = n.z * targetDeltaAlongGravity;
    const float projectedDistanceMagnitude = std::sqrt(
      ((projectedDistanceZ * projectedDistanceZ) + (projectedDistanceY * projectedDistanceY)) +
      (projectedDistanceX * projectedDistanceX)
    );

    // `comiss 0, dot` / `jbe` -> +2 unless the dot is strictly negative (an
    // unordered dot picks +2).
    const float projectedDistanceDot =
      ((projectedDistanceZ * n.z) + (projectedDistanceX * n.x)) + (projectedDistanceY * n.y);
    const float signedScale = (0.0f > projectedDistanceDot) ? -2.0f : 2.0f;

    const float rootDiscriminant = ((signedScale * projectedDistanceMagnitude) * gravityMagnitude) +
      (projectedSpeedMagnitude * projectedSpeedMagnitude);

    if (rootDiscriminant < 0.0f) {
      *out = InvalidBombDropSolutionLane();
      return out;
    }

    const float root = std::sqrt(rootDiscriminant);
    const float inverseGravityMagnitude = 1.0f / gravityMagnitude;
    float travelTime = platform::Minus((root - projectedSpeedMagnitude) * inverseGravityMagnitude);
    if (!(travelTime >= 0.0f)) {
      travelTime = platform::Minus((platform::Minus(projectedSpeedMagnitude) - root) * inverseGravityMagnitude);
    }

    if (!(travelTime >= 0.0f)) {
      *out = InvalidBombDropSolutionLane();
      return out;
    }

    // Each gravity lane is `((g * 0.5f) * t) * t`, multiplied left to right,
    // then the `v * t` lane is added to it.
    out->x = targetPosition.x - ((((gravity.x * 0.5f) * travelTime) * travelTime) + (velocity.x * travelTime));
    out->y = targetPosition.y - ((((gravity.y * 0.5f) * travelTime) * travelTime) + (velocity.y * travelTime));
    out->z = targetPosition.z - ((((gravity.z * 0.5f) * travelTime) * travelTime) + (velocity.z * travelTime));
    return out;
  }

  void FillReservedOgridRect(
    Unit& unit,
    const bool occupied
  ) noexcept
  {
    if (!unit.SimulationRef || !unit.SimulationRef->mOGrid) {
      return;
    }

    const scfa::Rect2i ogridRect = unit.mReservedOgridRect;
    if (occupied) {
      unit.SimulationRef->mOGrid->OccupyRect(ogridRect);
    } else {
      unit.SimulationRef->mOGrid->VacateRect(ogridRect);
    }
  }

  /**
   * `addss 0.5`, stored to float, then the inlined floor.
   */
  [[nodiscard]] std::int32_t RoundOccupyRectEdge(
    const float value
  ) noexcept
  {
    return fa::FloorToIntX87(value + 0.5f);
  }

  [[nodiscard]] const Unit* UnitMoreInLineToOther(
    const Unit* const a1,
    const Unit* const a2
  ) noexcept
  {
    if (!a1 || !a2) {
      return nullptr;
    }

    // The inlined direction normalise sums the squared lanes as
    // `(dz*dz + dy*dy) + dx*dx`, then multiplies by `1/len` when `len > 0`
    // (zero vector otherwise).
    const auto directionTo = [](const moho::math::Vector3f& from, const moho::math::Vector3f& to) noexcept {
      const moho::math::Vector3f delta{to.x - from.x, to.y - from.y, to.z - from.z};
      const float length = std::sqrt(((delta.z * delta.z) + (delta.y * delta.y)) + (delta.x * delta.x));
      if (!(length > 0.0f)) {
        return moho::math::Vector3f{0.0f, 0.0f, 0.0f};
      }
      const float inverse = 1.0f / length;
      return moho::math::Vector3f{inverse * delta.x, delta.y * inverse, delta.z * inverse};
    };

    const moho::math::Vector3f a2Forward = ForwardXZ(*a2);
    const moho::math::Vector3f a1Forward = ForwardXZ(*a1);
    const moho::math::Vector3f a2ToA1 = directionTo(a2->GetPosition(), a1->GetPosition());
    const moho::math::Vector3f a1ToA2 = directionTo(a1->GetPosition(), a2->GetPosition());

    // Dot products accumulate `(y + z) + x` for the first and `(z + y) + x` for
    // the second.
    const float a2Alignment = ((a2ToA1.y * a2Forward.y) + (a2ToA1.z * a2Forward.z)) + (a2ToA1.x * a2Forward.x);
    const float a1Alignment = ((a1ToA2.z * a1Forward.z) + (a1ToA2.y * a1Forward.y)) + (a1ToA2.x * a1Forward.x);
    if (a2Alignment <= 0.0f && a1Alignment <= 0.0f) {
      return nullptr;
    }
    // a2Alignment > a1Alignment picks a1; an unordered (NaN) compare falls
    // through to a2.
    return (a2Alignment > a1Alignment) ? a1 : a2;
  }
}

/**
 * Public wrapper that mirrors the anonymous-namespace `GetUnitOptional` helper: non-throwing conversion from Lua
 * payload to `Unit*`, returning null when the payload is missing or of a non-unit runtime type.
 */
moho::Unit* moho::SCR_GetUnitOptional(
  const LuaPlus::LuaObject& unitObject
)
{
  static scfa::RType* sUnitType = nullptr;
  if (sUnitType == nullptr) {
    sUnitType = scfa::LookupRType(typeid(Unit));
  }

  CScriptObject* const scriptObject = SCR_GetScriptObjectFromLuaObject(unitObject);
  if (scriptObject == nullptr) {
    return nullptr;
  }

  const scfa::RRef sourceRef = scriptObject->GetDerivedObjectRef();
  const scfa::RRef unitRef = scfa::REF_UpcastPtr(sourceRef, sUnitType);
  return static_cast<Unit*>(unitRef.mObj);
}

CScrLuaMetatableFactory<Unit> CScrLuaMetatableFactory<Unit>::sInstance{};

CScrLuaMetatableFactory<Unit>::CScrLuaMetatableFactory()
  : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
{}

CScrLuaMetatableFactory<Unit>& CScrLuaMetatableFactory<Unit>::Instance()
{
  return sInstance;
}

LuaPlus::LuaObject CScrLuaMetatableFactory<Unit>::Create(
  LuaPlus::LuaState* const state
)
{
  return SCR_CreateSimpleMetatable(state);
}

/**
 * Loads `/lua/armordefinition.lua`, resolves `armordefinition` table rows for
 * one armor type, and returns raw `<damageType multiplier>` string lanes.
 */
fa::list<fa::string> moho::ARMOR_GetArmorDefinations(
  LuaPlus::LuaState* const state,
  const scfa::StrArg armorTypeName
)
{
  fa::list<fa::string> definitions{};

  LuaPlus::LuaObject armorModule = SCR_Import(state, "/lua/armordefinition.lua");
  if (armorModule.IsNil()) {
    scfa::Warnf("unable to load the armordefinition module - no armor then.");
    return definitions;
  }

  LuaPlus::LuaObject armorTable = armorModule.GetByName("armordefinition");
  if (!armorTable.IsTable()) {
    scfa::Warnf("The armor module didn't define any armors.  Strange?");
    return definitions;
  }

  const int armorClassCount = armorTable.GetN();
  for (int armorClassIndex = 1; armorClassIndex <= armorClassCount; ++armorClassIndex) {
    LuaPlus::LuaObject armorClass = armorTable.GetByIndex(armorClassIndex);
    if (!armorClass.IsTable()) {
      continue;
    }

    LuaPlus::LuaObject classNameObject = armorClass.GetByIndex(1);
    const char* const className = classNameObject.GetString();
    if (!className || !armorTypeName || _stricmp(className, armorTypeName) != 0) {
      continue;
    }

    const int definitionCount = armorClass.GetN();
    for (int definitionIndex = 2; definitionIndex <= definitionCount; ++definitionIndex) {
      LuaPlus::LuaObject definitionObject = armorClass.GetByIndex(definitionIndex);
      const char* const definitionText = definitionObject.GetString();
      if (definitionText) {
        definitions.push_back(fa::string(definitionText));
      }
    }

    break;
  }

  // The source line is just this.
  return definitions;
}

/**
 * Rebinds this unit's creator weak-reference lane and marks game-data sync
 * dirty for replication.
 */
void moho::AssignCreatorWeakRefAndMarkSyncDirty(
  Unit* const unit,
  Unit* const creator
)
{
  unit->CreatorRef.Set(creator);
  unit->NeedSyncGameData = true;
}

bool Unit::NeedsKillCleanup() const noexcept
{
  return mNeedsKillCleanup;
}

void Unit::NoteBeatAccumulated() noexcept
{
#if SCFA_ARCH_64BIT // sim_UnitFlagLists
  if (!mInBeatAccumulated && SimulationRef != nullptr) {
    mInBeatAccumulated = true;
    SimulationRef->mBeatAccumulated.push_back(this);
  }
#endif
}

void Unit::NoteKillCleanup() noexcept
{
#if SCFA_ARCH_64BIT // sim_UnitFlagLists
  if (SimulationRef != nullptr) {
    SimulationRef->mKillCleanupIds.push_back(static_cast<std::uint32_t>(id_));
  }
#endif
}

void Unit::ClearBeatResourceAccumulators() noexcept
{
  mUnitVarDat.mProduced = {};
  mUnitVarDat.mResourcesSpent = {};
}

CIntel* Unit::GetIntelManager() noexcept
{
  return mIntelManager;
}

CIntel const* Unit::GetIntelManager() const noexcept
{
  return mIntelManager;
}
namespace
{

  /**
   * Appends the `CmdId` of every live command in `source` (a weak-command vector) onto the `snapshot` lane, in order.
   * Each source slot is resolved through its intrusive weak pointer; dead / cleared slots are skipped.
   */
  void AppendLiveCommandIdsToSnapshot(
    scfa::fastvector_n<moho::CmdId, 8>& snapshot,
    const fa::vector<moho::WeakPtr<moho::CUnitCommand>>& source
  )
  {
    for (const moho::WeakPtr<moho::CUnitCommand>& commandWeakPtr : source) {
      const moho::CUnitCommand* const command = commandWeakPtr.GetObjectPtr();
      if (command == nullptr) {
        continue;
      }
      snapshot.push_back(command->mConstDat.cmd);
    }
  }

  class UnitWeaponInfoTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "UnitWeaponInfo";
    }

    void Init() override
    {
      size_ = sizeof(moho::UnitWeaponInfo);
      scfa::RType::Init();
      Finish();
    }
  };

  class SSTIUnitVariableDataTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "SSTIUnitVariableData";
    }

    void Init() override
    {
      size_ = sizeof(moho::SSTIUnitVariableData);
      scfa::RType::Init();
      Finish();
    }
  };
}

namespace moho
{

  /**
   * Constructs/preregisters RTTI metadata for `UnitWeaponInfo`.
   */
  scfa::RType* preregister_UnitWeaponInfoTypeInfo()
  {
    static UnitWeaponInfoTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(UnitWeaponInfo), &typeInfo);
    return &typeInfo;
  }

#include "UnitReflection.inl"

#include "UnitGuard.inl"

#include "UnitBuildQueries.inl"

#include "UnitCollision.inl"

#include "UnitState.inl"

#include "UnitFormationOccupy.inl"

#include "UnitStats.inl"

#include "UnitDeath.inl"

#include "UnitEconomy.inl"

#include "UnitInterface.inl"
#include "platform/NanSign.h"
#include "platform/NumberText.h"
#include <utility>
