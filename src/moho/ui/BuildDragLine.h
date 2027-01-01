// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The steps of a line of buildings drawn with the mouse, for its preview and for its orders.
#pragma once

#include <cmath>
#include <cstdint>

#include "moho/sim/SOCellPos.h"

namespace moho
{
  /**
   * Rounds to the nearest cell, halfway to the even one, and keeps 16 bits.
   */
  [[nodiscard]] inline std::int16_t BuildDragCellCoord(
    const float value
  ) noexcept
  {
    return static_cast<std::int16_t>(std::lrintf(value));
  }

  struct SBuildDragStep
  {
    float mX;
    float mZ;
    float mXStep;
    float mZStep;
    std::int32_t mStepCount;

    /**
     * The cell this step's building goes to. The preview and the orders both ask here, so a building is ordered where
     * the preview showed it.
     */
    [[nodiscard]] SOCellPos Cell() const noexcept
    {
      return SOCellPos{BuildDragCellCoord(mX), BuildDragCellCoord(mZ)};
    }
  };

  /**
   * Initializes one build-drag stepping lane from start/end world XZ
   * coordinates, deriving normalized per-step deltas and integer step count.
   */
  inline void InitBuildDragStepState(
    SBuildDragStep* const state,
    const float stepLength,
    const float startX,
    const float startZ,
    const float endX,
    const float endZ
  ) noexcept
  {
    const float deltaX = endX - startX;
    const float deltaZ = endZ - startZ;

    state->mX = startX;
    state->mZ = startZ;

    const float absDeltaZ = std::fabs(deltaZ);
    const float absDeltaX = std::fabs(deltaX);
    const float maxAxisDelta = (absDeltaZ <= absDeltaX) ? absDeltaX : absDeltaZ;

    if (maxAxisDelta == 0.0f) {
      state->mXStep = 0.0f;
      state->mZStep = 0.0f;
      state->mStepCount = 1;
      return;
    }

    const float inverseMaxAxisDelta = 1.0f / maxAxisDelta;
    state->mXStep = (inverseMaxAxisDelta * deltaX) * stepLength;
    state->mZStep = (inverseMaxAxisDelta * deltaZ) * stepLength;

    const float rawStepCount = maxAxisDelta / stepLength;
    const float roundedStepCount = std::nearbyintf(rawStepCount);
    std::int32_t carryAdjust = 0;
    if (rawStepCount < roundedStepCount) {
      carryAdjust = -1;
    }

    state->mStepCount = static_cast<std::int32_t>(roundedStepCount) + carryAdjust + 1;
  }
} // namespace moho
