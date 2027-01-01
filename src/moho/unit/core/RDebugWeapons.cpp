// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/core/RDebugWeapons.h"

#include <cstddef>
#include <cmath>
#include <cstdint>

#include "moho/ai/CAiAttackerImpl.h"
#include "moho/debug/RDebugOverlayReflectionHelpers.h"
#include "moho/entity/EntityDb.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CDebugCanvas.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/Sim.h"
#include "moho/ui/SDebugWorldText.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "moho/math/Quaternion.h"
#include "moho/math/Vector3.h"

namespace moho
{
  moho::math::Vector3f*
  MultQuadVec(moho::math::Vector3f* dest, const moho::math::Vector3f* vec, const moho::math::Quaternionf* quat);
}

namespace
{
  constexpr std::uint32_t kWeaponCirclePrecision = 0x20u;
  constexpr float kDefaultWeaponRadius = 1.0f;
  constexpr float kWeaponLabelAngleStep = 0.39269909f;
  constexpr float kWeaponLabelPitch = -0.7853981852531433f;
  constexpr std::int32_t kWeaponLabelStyle = 8;
  constexpr std::uint32_t kWeaponDepthAlpha = 0xAF000000u;
  constexpr std::uint32_t kWeaponDepthMask = 0x00FFFFFFu;

  [[nodiscard]] std::uint32_t ResolveWeaponDebugDepth(
    const moho::Unit& unit
  ) noexcept
  {
    // The unit's army supplies the player color.
    const std::uint32_t raw = unit.ArmyRef->mVarDat.mPlayerColorBgra;
    return (raw & kWeaponDepthMask) | kWeaponDepthAlpha;
  }

  /**
   * It then rotates via `moho::MultQuadVec`, not
   * `moho::math::MultiplyQuaternionVector`.
   */
  [[nodiscard]] moho::math::Vector3f BuildWeaponLabelOffset(
    const float angle,
    const float radius
  ) noexcept
  {
    moho::math::Vector3f orbitOffset{};
    orbitOffset.x = std::cos(angle) * radius;
    orbitOffset.y = std::sin(angle) * radius;
    orbitOffset.z = 0.0f;

    moho::math::Quaternionf labelPitch{};
    labelPitch.w = std::cos(kWeaponLabelPitch);
    labelPitch.x = std::sin(kWeaponLabelPitch);
    labelPitch.y = 0.0f;
    labelPitch.z = 0.0f;

    moho::math::Vector3f out{};
    moho::MultQuadVec(&out, &orbitOffset, &labelPitch);
    return out;
  }

} // namespace

namespace moho
{
  scfa::RType* RDebugWeapons::sType = nullptr;

  /**
   * Initializes the weapons-overlay vtable lane and inherited intrusive
   * debug-overlay links.
   */
  RDebugWeapons::RDebugWeapons() = default;

  scfa::RType* RDebugWeapons::GetClass() const
  {
    return scfa::CachedLookup<moho::RDebugWeapons>(moho::RDebugWeapons::sType);
  }

  scfa::RRef RDebugWeapons::GetDerivedObjectRef()
  {
    return debug_reflection::MakeRef(this, GetClass());
  }

  RDebugWeapons::~RDebugWeapons() = default;

  void RDebugWeapons::Tick(
    Sim* const sim
  )
  {
    if (sim == nullptr || sim->mEntityDB == nullptr) {
      return;
    }

    CDebugCanvas* const debugCanvas = sim->GetDebugCanvas();
    if (debugCanvas == nullptr) {
      return;
    }

    const moho::math::Vector3f upAxis{0.0f, 1.0f, 0.0f};

    CEntityDbAllUnitsNode* node = sim->mEntityDB->AllUnitsEnd(0u);
    CEntityDbAllUnitsNode* const endNode = sim->mEntityDB->AllUnitsEnd();
    while (node != endNode) {
      Unit* const unit = EntityDB::UnitFromAllUnitsNode(node);
      if (unit == nullptr) {
        break;
      }

      CAiAttackerImpl* const attacker = unit->AiAttacker;
      if (attacker != nullptr) {
        const std::uint32_t depth = ResolveWeaponDebugDepth(*unit);
        const int weaponCount = attacker->GetWeaponCount();
        const RUnitBlueprint* const blueprint = unit->GetBlueprint();
        const auto* const weaponBlueprints = blueprint ? blueprint->Weapons.WeaponBlueprints.begin() : nullptr;
        const std::size_t weaponBlueprintCount = blueprint ? blueprint->Weapons.WeaponBlueprints.size() : 0u;

        for (int weaponIndex = 0; weaponIndex < weaponCount; ++weaponIndex) {
          const UnitWeapon* const weapon = attacker->GetWeapon(weaponIndex);
          const float radius = (weapon != nullptr) ? weapon->mAttributes.GetMaxRadius() : kDefaultWeaponRadius;
          const moho::math::Vector3f unitPosition = unit->GetPosition();
          debugCanvas->AddWireCircle(upAxis, unitPosition, radius, depth, kWeaponCirclePrecision);

          if (weaponBlueprints != nullptr && static_cast<std::size_t>(weaponIndex) < weaponBlueprintCount) {
            const RUnitBlueprintWeapon& weaponBlueprint = weaponBlueprints[weaponIndex];

            SDebugWorldText label{};
            label.position =
              unitPosition + BuildWeaponLabelOffset(kWeaponLabelAngleStep * static_cast<float>(weaponIndex), radius);
            label.text.assign_owned(weaponBlueprint.DisplayName.view());
            label.style = kWeaponLabelStyle;
            label.depth = depth;
            debugCanvas->AddWorldText(label);
          }
        }
      }

      node = EntityDB::NextAllUnitsNode(node);
    }
  }
} // namespace moho
