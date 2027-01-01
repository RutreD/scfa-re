// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>

#include "moho/render/lighting/ModernLighting.h"
#include "moho/sim/CWldMap.h"

namespace moho
{
  /**
   * Added in our engine implementation: the factor the sun's shadow puts on the frame's colour of open level ground
   * (0..1 per colour), as the terrain shaders light it: FAF's way, or the modern lighting's while that is on.
   */
  [[nodiscard]] inline std::array<float, 3> GroundLightInShadow(
    const IWldTerrainRes& terrain
  )
  {
    if (std::array<float, 3> modern{}; lighting::ModernGroundShadowFactor(terrain, modern)) {
      return modern;
    }
    moho::math::Vector3f direction = terrain.GetSunDirection();
    direction.Normalize();
    const float height = std::max(direction.Y(), 0.0f);
    const moho::math::Vector3f sun = terrain.GetSunColor();
    const moho::math::Vector3f sky = terrain.GetSunAmbience();
    const moho::math::Vector3f fill = terrain.GetShadowFillColor();
    const float strength = terrain.GetLightingMultiplier();
    const auto share = [&](const float sunPart, const float skyPart, const float fillPart) {
      const auto lit = [&](const float light) {
        return strength * light + fillPart * (1.0f - light);
      };
      const float open = lit(sunPart * height + skyPart);
      return open > 1.0e-3f ? std::clamp(lit(skyPart) / open, 0.05f, 1.0f) : 1.0f;
    };
    return {share(sun.X(), sky.X(), fill.X()), share(sun.Y(), sky.Y(), fill.Y()), share(sun.Z(), sky.Z(), fill.Z())};
  }
} // namespace moho
