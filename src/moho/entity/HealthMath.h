// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cmath>

/**
 * Added in our engine implementation (sim_UnitTicksAhead): `Entity`'s health arithmetic on plain values, shared with
 * the split tick.
 */
namespace moho::health_math
{
  /**
   * The quarter of full health scripts are told about, rounded down.
   */
  [[nodiscard]] inline float Quarter(
    const float invMaxHealth,
    const float health
  ) noexcept
  {
    return std::floor(invMaxHealth * health * 4.0f) * 0.25f;
  }

  /**
   * `health` changed by `delta`, held between zero and `maxHealth`; NaN gives `maxHealth`.
   */
  [[nodiscard]] inline float Adjusted(
    const float health,
    const float maxHealth,
    const float delta
  ) noexcept
  {
    float next = health + delta;
    if (!(maxHealth > next)) {
      next = maxHealth;
    }
    if (next < 0.0f) {
      next = 0.0f;
    }
    return next;
  }
} // namespace moho::health_math
