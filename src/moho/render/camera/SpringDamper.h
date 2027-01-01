// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cmath>
#include <numbers>

namespace moho
{
  /**
   * Advances a 1D critically damped oscillator toward `target` over `dt` seconds
   * using the closed-form solution of x'' + 2*omega*x' + omega^2*(x - target) = 0,
   * with omega = 2*ln(2) / halfLife (remaining error at t = halfLife is ~0.597 from rest).
   * Non-positive or non-finite `dt` and non-finite `halfLife` are no-ops;
   * non-positive `halfLife` snaps directly to `target`.
   */
  inline void StepCriticallyDampedSpring(
    float& position,
    float& velocity,
    const float target,
    const float halfLife,
    const float dt
  ) noexcept
  {
    if (!(dt > 0.0f) || !std::isfinite(dt) || !std::isfinite(halfLife)) {
      return;
    }
    if (halfLife <= 0.0f) {
      position = target;
      velocity = 0.0f;
      return;
    }

    const float omega = (2.0f * std::numbers::ln2_v<float>) / halfLife;
    const float offset = position - target;
    const float slope = velocity + (omega * offset);
    const float decay = std::exp(-omega * dt);

    position = target + (decay * (offset + (slope * dt)));
    velocity = decay * (velocity - (omega * slope * dt));
  }
} // namespace moho
