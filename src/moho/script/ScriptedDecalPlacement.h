// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: where a scripted decal's quad starts so
// that it is centred on a point at any heading.
#pragma once

#include <cmath>

namespace moho
{
  /**
   * The x/z corner a `CWldTerrainDecal` is placed at (its `mPosition`).
   */
  struct ScriptedDecalCorner
  {
    float x;
    float z;
  };

  /**
   * The corner that centres a decal of `scaleX` by `scaleZ` on (`centreX`, `centreZ`) when it is turned by `heading`
   * radians.
   */
  [[nodiscard]] inline ScriptedDecalCorner ScriptedDecalCornerForCentre(
    const float centreX,
    const float centreZ,
    const float scaleX,
    const float scaleZ,
    const float heading
  ) noexcept
  {
    if (heading == 0.0f) {
      return {centreX - scaleX * 0.5f, centreZ - scaleZ * 0.5f};
    }

    const float cosine = std::cos(heading);
    const float sine = std::sin(heading);
    return {
      centreX - 0.5f * (scaleX * cosine - scaleZ * sine),
      centreZ - 0.5f * (scaleX * sine + scaleZ * cosine),
    };
  }
} // namespace moho
