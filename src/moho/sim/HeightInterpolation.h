// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "legacy/math/X87Math.h"

/**
 * Added in our engine implementation: the terrain height between four height-field samples, with the bits of the
 * original's x87 routine (`fa::BilinearHeight`) and without its cost.
 */
namespace moho::height
{
  /**
   * Four neighboring heights (16-bit samples over 128) and the position between them.
   */
  struct Sample
  {
    float h00;
    float h01;
    float h10;
    float h11;
    float fracX;
    float fracZ;
  };

  /**
   * True when float operations give the x87's PC24 result: both fractions are zero or in [2^-32, 1]. A height is a
   * multiple of 2^-7 below 512 and such a fraction a multiple of 2^-55, so every nonzero intermediate is a multiple of
   * 2^-117 below 2^11. That is always a normal float, where one float operation rounds as one PC24 operation does.
   */
  [[nodiscard]] inline bool FloatsRoundAlike(
    const Sample& s
  ) noexcept
  {
    const auto inside = [](const float fraction) {
      return fraction == 0.0f || (fraction >= 0x1p-32f && fraction <= 1.0f);
    };
    return inside(s.fracX) && inside(s.fracZ);
  }

  /**
   * `fa::BilinearHeight` step by step in float operations; only where FloatsRoundAlike holds.
   */
  [[nodiscard]] inline float InterpolateInFloat(
    const Sample& s
  ) noexcept
  {
    const float nearRow = s.h00 + (s.h01 - s.h00) * s.fracZ;
    const float farRow = s.h10 + (s.h11 - s.h10) * s.fracZ;
    return nearRow + (farRow - nearRow) * s.fracX;
  }

  [[nodiscard]] inline float Interpolate(
    const Sample& s
  ) noexcept
  {
    if (FloatsRoundAlike(s)) [[likely]] {
      return InterpolateInFloat(s);
    }
    return fa::BilinearHeight(s.h00, s.h01, s.h10, s.h11, s.fracX, s.fracZ);
  }

  /**
   * `top` less the interpolated height. The original keeps that height on the x87 stack; where FloatsRoundAlike holds
   * it is a float already, so storing it changes nothing.
   */
  [[nodiscard]] inline float SubtractFrom(
    const float top,
    const Sample& s
  ) noexcept
  {
    if (FloatsRoundAlike(s)) [[likely]] {
      return top - InterpolateInFloat(s);
    }
    return fa::SubtractBilinearHeight(top, s.h00, s.h01, s.h10, s.h11, s.fracX, s.fracZ);
  }
} // namespace moho::height
