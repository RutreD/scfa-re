// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

#include "moho/math/Vector3.h"

namespace moho
{
  class IWldTerrainRes;
}

namespace moho::lighting
{
  /**
   * Added in our engine implementation (`ren_ModernLighting`, docs/graphics/MODERN_LIGHTING.md): 1 builds mesh.fx and
   * terrain.fx with the modern lighting patch (ModernLightingPatch.h), 0 (the default) keeps FAF's lighting. Direct3D
   * 11, 12 and Vulkan; switching rebuilds both effects.
   */
  extern int ren_ModernLighting;

  /**
   * Whether mesh.fx and terrain.fx should be built with the patch now (the switch, on a backend that takes it).
   */
  bool ModernLightingWanted();

  /**
   * `effect` ("mesh" or "terrain") was built while the switch was `wanted`.
   */
  void SetModernLightingBuilt(const char* effect, bool wanted);

  /**
   * Whether the effect text just prepared ("mesh" or "terrain") took the patch; the wish alone doesn't tell.
   */
  void SetModernLightingPatched(const char* effect, bool patched);

  /**
   * Whether the ground is lit the modern way now: wanted, and terrain.fx took the patch.
   */
  bool ModernGroundLit();

  /**
   * Rebuilds mesh.fx and terrain.fx when the switch no longer matches what they were built with; true when it did.
   */
  bool ApplyModernLightingLive();

  /**
   * Sets this frame's strengths on both effects (call after the HDR frame is begun, before anything is lit).
   */
  void BindModernLightingFrame();

  /**
   * Trees, rocks and the other things a map places draw the snow that lies on them themselves.
   */
  [[nodiscard]] bool PropsCarrySnow();

  /**
   * The map's sun, ambience and shadow fill as the patched `effect` ("mesh" or "terrain") uses them, decoded once
   * here instead of for every pixel. Call it wherever the effect gets those colours.
   */
  void BindModernMapLight(
    const char* effect,
    const moho::math::Vector3f& sun,
    const moho::math::Vector3f& ambience,
    const moho::math::Vector3f& fill,
    float multiplier
  );

  /**
   * The factor a colour in the frame takes when the sun's part of its light goes, `sun` and `sky` being the two parts
   * (linear light). The patched effects store light encoded, to the power of 1 / 2.2.
   */
  [[nodiscard]] inline float FrameFactorInShadow(
    const float sun,
    const float sky
  )
  {
    const float all = std::max(sun, 0.0f) + std::max(sky, 0.0f);
    return all > 1.0e-6f ? std::clamp(std::pow(std::max(sky, 0.0f) / all, 1.0f / 2.2f), 0.05f, 1.0f) : 1.0f;
  }

  /**
   * The sun's shadow on open level ground as the patched terrain.fx lights it: the factor on the frame's colour, per
   * colour (the map's fill and ambient colours and the sky's light stay). False while the ground is lit FAF's way.
   */
  bool ModernGroundShadowFactor(const IWldTerrainRes& terrain, std::array<float, 3>& left);

  /**
   * How much the sun's colour, the ambience and the shadows' fill colour each count in the light the modern
   * lighting gives open level ground on `terrain`, each colour first raised to 2.2.
   */
  void ModernGroundLightWeights(const IWldTerrainRes& terrain, float& sun, float& ambience, float& fill);
} // namespace moho::lighting
