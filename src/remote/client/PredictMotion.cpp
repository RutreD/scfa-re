// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/PredictMotion.h"

#include <algorithm>

#include <cmath>
#include <string_view>

#include "moho/command/SSTICommandIssueData.h"
#include "moho/entity/EntityId.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/entity/SSTIEntityVariableData.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/unit/core/IUnit.h"

// Added in our engine implementation, server mode: see PredictMotion.h.

namespace scfa::remote::client
{
  bool IsArmyUnitId(
    const std::uint32_t id,
    const std::int32_t army
  ) noexcept
  {
    return army >= 0 && id < moho::ToRaw(moho::EEntityIdSentinel::FirstNonUnitFamily) &&
      ((id >> 20u) & 0xFFu) == static_cast<std::uint32_t>(army);
  }

  bool HeldInPlace(
    const std::uint64_t unitStates,
    const std::int32_t stunTicks
  ) noexcept
  {
    constexpr std::uint64_t kHeld = (1ull << moho::UNITSTATE_Immobile) | (1ull << moho::UNITSTATE_BlockCommandQueue);
    return (unitStates & kHeld) != 0u || stunTicks != 0;
  }

  SPredictMotion PredictMotionOf(
    const moho::REntityBlueprint* const blueprint,
    const bool isUnit,
    const moho::SSTIEntityVariableData& data,
    const SMotionMults& mults
  )
  {
    SPredictMotion motion;
    if (!isUnit || blueprint == nullptr) {
      return motion;
    }
    const auto& physics = static_cast<const moho::RUnitBlueprint*>(blueprint)->Physics;
    motion.maxSpeed = physics.MaxSpeed;
    motion.acceleration = physics.MaxAcceleration;
    motion.brake = physics.MaxBrake;
    motion.fullSpeed = physics.MaxSpeed;
    motion.hardestBrake = std::max(physics.MaxAcceleration, physics.MaxBrake);
    if (physics.MotionType == moho::RULEUMT_AmphibiousFloating && physics.LayerChangeOffsetHeight < -0.5f) {
      motion.wadesTo = -3.0f * physics.LayerChangeOffsetHeight;
    }
    motion.extent = std::max(blueprint->mSizeX, blueprint->mSizeZ);
    motion.turnRateDegrees = physics.TurnRate;
    motion.steered = physics.MotionType != moho::RULEUMT_None && physics.MotionType != moho::RULEUMT_Air;
    motion.facesSlowly = physics.MotionType == moho::RULEUMT_Hover;
    motion.rotatesOnSpot = physics.RotateOnSpot != 0u;
    motion.rotateOnSpotBelow = physics.RotateOnSpotThreshold;
    motion.wideTurns = physics.TurnRadius > physics.TurnRate;
    motion.maxSpeedReverse = std::max(physics.MaxSpeedReverse, 0.0f);
    motion.steerForce = physics.MaxSteerForce;
    motion.turnFacingDegrees = physics.TurnFacingRate;
    motion.turnRadius = physics.TurnRadius;
    motion.backUpDistance = physics.BackUpDistance;
    const bool alt = data.mUsingAltFootprint != 0u || data.mUsingAltFootprintSecondary != 0u;
    const moho::SFootprint& footprint = alt ? blueprint->mAltFootprint : blueprint->mFootprint;
    motion.sizeX = footprint.mSizeX;
    motion.sizeZ = footprint.mSizeZ;
    motion.groundFollow = physics.MotionType == moho::RULEUMT_Land || physics.MotionType == moho::RULEUMT_Biped;
    motion.onGround = data.mLayerMask == moho::LAYER_Land || data.mLayerMask == moho::LAYER_Seabed;
    motion.floats = physics.MotionType == moho::RULEUMT_Hover || physics.MotionType == moho::RULEUMT_AmphibiousFloating;
    motion.onGround = motion.onGround || (motion.floats && data.mLayerMask == moho::LAYER_Water);
    const bool free = data.mAttachmentParentRef == moho::ToRaw(moho::EEntityIdSentinel::Invalid) &&
      data.mIsBeingBuilt == 0u && data.mIsDead == 0u;
    motion.leads = physics.MotionType != moho::RULEUMT_None && physics.MotionType != moho::RULEUMT_Air &&
      physics.MaxSpeed > 0.0f && free;
    if (physics.MotionType == moho::RULEUMT_Air) {
      // An aircraft that isn't winged (a gunship) flies by the sim's hover rule, with its `Air` numbers. Winged ones
      // and transports (what they carry is drawn where the data has it) are left to the data.
      const auto& unit = *static_cast<const moho::RUnitBlueprint*>(blueprint);
      const auto& air = unit.Air;
      const bool carries = (static_cast<std::uint32_t>(unit.General.CommandCaps) &
                            static_cast<std::uint32_t>(moho::RULEUCC_Transport)) != 0u;
      motion.hover = air.CanFly != 0u && air.Winged == 0u && !carries && air.MaxAirspeed > 0.0f && air.KMove > 0.0f;
      motion.airborne = data.mLayerMask == moho::LAYER_Air;
      motion.maxSpeed = air.MaxAirspeed;
      motion.airMove = air.KMove;
      motion.airDamping = air.KMoveDamping;
      motion.leads = motion.hover && free;
    }
    return ScaleMotion(motion, mults);
  }

  bool IsApproachOrder(
    const moho::EUnitCommandType type
  ) noexcept
  {
    using moho::EUnitCommandType;
    switch (type) {
    case EUnitCommandType::UNITCOMMAND_Attack:
    case EUnitCommandType::UNITCOMMAND_FormAttack:
    case EUnitCommandType::UNITCOMMAND_BuildMobile:
    case EUnitCommandType::UNITCOMMAND_Reclaim:
    case EUnitCommandType::UNITCOMMAND_Repair:
    case EUnitCommandType::UNITCOMMAND_Capture:
      return true;
    default:
      return false;
    }
  }

  float PredictReachOf(
    const moho::REntityBlueprint* const blueprint,
    const bool isUnit,
    const moho::EUnitCommandType type,
    const float targetExtent
  )
  {
    using moho::EUnitCommandType;
    if (!isUnit || blueprint == nullptr || !IsApproachOrder(type)) {
      return -1.0f;
    }
    const auto& unit = *static_cast<const moho::RUnitBlueprint*>(blueprint);
    if (type == EUnitCommandType::UNITCOMMAND_Attack || type == EUnitCommandType::UNITCOMMAND_FormAttack) {
      // The longest range of a weapon that fires by itself: nearer than that the unit may already stand where the sim
      // wants it, and a start the sim doesn't make is drawn back.
      float reach = -1.0f;
      for (const moho::RUnitBlueprintWeapon& weapon : unit.Weapons.WeaponBlueprints) {
        if (weapon.ManualFire == 0u && weapon.MaxRadius > 0.0f) {
          reach = std::max(reach, weapon.MaxRadius);
        }
      }
      return reach;
    }
    // The sim refuses these orders for a unit that can't do them (it keeps what it was doing), one by one in a
    // selection: tanks sent to a wreck with the engineers stay where they are.
    const auto can = [&unit](const std::string_view category) {
      return std::ranges::any_of(unit.mCategories, [category](const auto& name) {
        return std::string_view{name.c_str(), name.size()} == category;
      });
    };
    bool able = false;
    switch (type) {
    case EUnitCommandType::UNITCOMMAND_BuildMobile:
      able = can("ENGINEER") || can("FACTORY") || can("NEEDMOBILEBUILD") || can("POD");
      break;
    case EUnitCommandType::UNITCOMMAND_Reclaim:
      able = can("RECLAIM");
      break;
    case EUnitCommandType::UNITCOMMAND_Repair:
      able = can("REPAIR");
      break;
    case EUnitCommandType::UNITCOMMAND_Capture:
      able = can("CAPTURE");
      break;
    default:
      break;
    }
    if (!able || unit.Economy.MaxBuildDistance <= 0.0f) {
      return -1.0f;
    }
    const float own = static_cast<float>(std::max(unit.mFootprint.mSizeX, unit.mFootprint.mSizeZ));
    return unit.Economy.MaxBuildDistance + own + std::max(targetExtent, 0.0f);
  }

  float TargetExtentOf(
    const moho::REntityBlueprint* const blueprint,
    const bool isUnit
  ) noexcept
  {
    if (blueprint == nullptr) {
      return 0.0f;
    }
    float extent = static_cast<float>(std::max(blueprint->mFootprint.mSizeX, blueprint->mFootprint.mSizeZ));
    if (isUnit) {
      const auto& physics = static_cast<const moho::RUnitBlueprint*>(blueprint)->Physics;
      extent = std::max({extent, physics.SkirtSizeX, physics.SkirtSizeZ});
    }
    return extent;
  }
} // namespace scfa::remote::client
