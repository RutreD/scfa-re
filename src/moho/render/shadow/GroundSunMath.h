// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cmath>

// Added in our engine implementation (ren_GroundSunOnce, moho/render/shadow/GroundSunOnce.h).
//
// The terrain's vertex shaders hand their pixel shaders shadow coordinates: the ground point through the light's
// view-projection, then x' = (x + w) / 2, y' = (w - y) / 2, z' = z - 0.01. The matrix here takes such coordinates back
// to the ground point, so a pixel shader that has only them can find the point's place on the screen. Matrices are
// row-major with row vectors (v * M), as the engine's are.

namespace moho::groundsun
{
  /**
   * The depth the terrain's vertex shaders move their shadow coordinates towards the light.
   */
  inline constexpr float kVertexShaderDepthEpsilon = 0.01f;

  /**
   * Whether every point has w = 1 after `shadowViewProjection`: only then is the vertex shaders' change undone.
   */
  [[nodiscard]] inline bool ParallelLight(
    const float shadowViewProjection[16]
  ) noexcept
  {
    constexpr float kExact = 1.0e-6f;
    return std::fabs(shadowViewProjection[3]) < kExact && std::fabs(shadowViewProjection[7]) < kExact &&
      std::fabs(shadowViewProjection[11]) < kExact && std::fabs(shadowViewProjection[15] - 1.0f) < kExact;
  }

  /**
   * `out` takes (x', y', z', w) to the ground point: the vertex shaders' change undone, then the light's inverse.
   */
  inline void WorldFromShadowCoords(
    const float inverseShadowViewProjection[16],
    float out[16]
  ) noexcept
  {
    const float* const inverse = inverseShadowViewProjection;
    for (int column = 0; column < 4; ++column) {
      out[column] = 2.0f * inverse[column];
      out[4 + column] = -2.0f * inverse[4 + column];
      out[8 + column] = inverse[8 + column];
      out[12 + column] =
        inverse[4 + column] - inverse[column] + kVertexShaderDepthEpsilon * inverse[8 + column] + inverse[12 + column];
    }
  }
} // namespace moho::groundsun
