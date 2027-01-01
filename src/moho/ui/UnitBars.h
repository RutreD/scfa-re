// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace moho
{
  /**
   * Below this an aircraft is low on fuel, as FAF's selection panel has it (lua/ui/game/construction.lua).
   */
  inline constexpr float kUnitBarsLowFuel = 0.2f;

  /**
   * Added in our engine implementation (`ui_LifebarOnlyDamaged`): whether the bars under a unit tell the player
   * something: it or its shield is damaged, it is working on something, or it is low on fuel. Fuel that is merely in
   * use doesn't count, as every aircraft in the air has used some.
   *
   * `unitsToBuild`: a factory has units left to build. Between two of them its work stands at 0 while the last one
   * rolls out, and its bars would go and come back with every unit.
   *
   * `healthFraction` is 0 to 1. The others are as the sim sends them: `shieldRatio` is 0 without a shield, and
   * `fuelRatio` is -1 for a unit that uses no fuel.
   */
  [[nodiscard]] constexpr bool UnitBarsTellSomething(
    const float healthFraction,
    const float shieldRatio,
    const float fuelRatio,
    const float workProgress,
    const bool unitsToBuild
  ) noexcept
  {
    const bool damaged = healthFraction < 1.0f || (shieldRatio > 0.0f && shieldRatio < 1.0f);
    const bool lowFuel = fuelRatio > -1.0f && fuelRatio < kUnitBarsLowFuel;
    return damaged || workProgress > 0.0f || unitsToBuild || lowFuel;
  }
} // namespace moho
