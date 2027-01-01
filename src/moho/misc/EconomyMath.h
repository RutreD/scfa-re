// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>

/**
 * Added in our engine implementation (sim_UnitTicksAhead): a unit's part in the economy on plain values, called by the
 * tick on the sim thread and by the split tick. `Value` is any energy/mass pair.
 */
namespace moho::economy_math
{
  /**
   * The share of a request that was granted, at most 1.
   */
  template <class Value>
  [[nodiscard]] inline float LimitingRate(
    const Value& requested,
    const Value& granted
  ) noexcept
  {
    float limitingRate = 1.0f;

    if (requested.energy > 0.0f) {
      const float energyRatio = granted.energy / requested.energy;
      if (energyRatio <= limitingRate) {
        limitingRate = energyRatio;
      }
    }

    if (requested.mass > 0.0f) {
      const float massRatio = granted.mass / requested.mass;
      if (massRatio <= limitingRate) {
        limitingRate = massRatio;
      }
    }

    return limitingRate;
  }

  /**
   * Takes up to `desired` out of `granted` and returns what was taken.
   */
  template <class Value>
  [[nodiscard]] inline Value Withdraw(
    Value& granted,
    const Value& desired
  ) noexcept
  {
    Value taken{};
    taken.energy = std::min(desired.energy, granted.energy);
    taken.mass = std::min(desired.mass, granted.mass);

    granted.energy = std::max(0.0f, granted.energy - taken.energy);
    granted.mass = std::max(0.0f, granted.mass - taken.mass);
    return taken;
  }

  /**
   * One tick's production of a unit that makes `perSecond` at full rate.
   */
  template <class Value>
  [[nodiscard]] inline Value ProducedThisTick(
    const Value& perSecond,
    const float productionRate
  ) noexcept
  {
    Value produced{};
    produced.energy = perSecond.energy * productionRate;
    produced.mass = perSecond.mass * productionRate;
    produced.energy *= 0.1f;
    produced.mass *= 0.1f;
    return produced;
  }
} // namespace moho::economy_math
