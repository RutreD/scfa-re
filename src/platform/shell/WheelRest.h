// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: whole steps from a wheel whose turns can be far smaller than one.

#include <cmath>

namespace platform::shell
{
  /**
   * What a touchpad's small turns left over, in the steps of whoever scrolls: the next turns add to it.
   */
  class WheelRest
  {
  public:
    /**
     * The whole steps that `turned` completes, 0 for none yet. A turn of nothing completes none and changes nothing.
     */
    [[nodiscard]] int Take(
      const float turned
    )
    {
      if (turned == 0.0f) {
        return 0;
      }
      const float steps = turned + mSteps;
      const float whole = std::round(steps);
      mSteps = steps - whole;
      return static_cast<int>(whole);
    }

  private:
    float mSteps = 0.0f;
  };
} // namespace platform::shell
