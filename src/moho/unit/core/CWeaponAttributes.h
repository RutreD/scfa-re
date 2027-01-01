// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "legacy/containers/String.h"
// `GetMaxRadius` below reads `RUnitBlueprintWeapon::MaxRadius` and has to stay
// inline -- so the full blueprint definition is needed here, not a forward
// declaration.
#include "moho/resource/blueprints/RUnitBlueprint.h"

namespace scfa
{
  class RType;
}

namespace moho
{
  /**
   * `CWeaponAttributes` layout.
   */
  struct CWeaponAttributes
  {
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive);

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    RUnitBlueprintWeapon* mBlueprint;
    /**
     * Negative means "not overridden": the getter falls back to the
     * blueprint's own value.
     */
    float mFiringTolerance;
    float mRateOfFire;
    float mMinRadius;
    float mMaxRadius;
    float mMinRadiusSq;
    float mMaxRadiusSq;
    float mMaxHeightDiff;
    fa::string mType;
    float mDamageRadius;
    float mDamage;
    /**
     * Saved and loaded with the object; nothing else reads them.
     */
    float mUnusedSaveFloat0;
    float mUnusedSaveFloat1;

    /**
     * Initializes the weapon attribute lanes and derives radius squares when
     * a blueprint pointer is supplied.
     */
    explicit CWeaponAttributes(RUnitBlueprintWeapon* blueprint);

    /**
     * Replaces the stored type string with the provided value.
     */
    void SetType(fa::string type);

    /**
     * Returns the explicit local type string when present; otherwise returns
     * the backing blueprint damage-type string.
     */
    [[nodiscard]] fa::string GetName() const;

    /**
     * Three independent expansions carry the same three instructions - `CAiAttackerImpl::GetMaxWeaponRange` and again
     * -- once per loop iteration, twice per weapon; - `RDebugWeapons::OnTick`.
     */
    [[nodiscard]] float GetMaxRadius() const noexcept
    {
      return (mMaxRadius < 0.0f) ? mBlueprint->MaxRadius : mMaxRadius;
    }

    /**
     * Returns effective damage (`local` override or blueprint default).
     */
    [[nodiscard]] float GetDamage() const;
  };
} // namespace moho
