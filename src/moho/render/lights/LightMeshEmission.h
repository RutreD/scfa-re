// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string_view>

#include "moho/render/lights/LightTexture.h"

/**
 * How much a unit mesh glows, and in which colour, read from its textures the way its pixel shader reads them
 * (mesh.fx):
 *
 * (the channels: specular.r metal, .g roughness, .b glow, .a team mask; for the Seraphim the team mask is the albedo
 * alpha). The glow colour of a texel is its albedo, except where the team colour is the source. Pure functions on
 * decoded images (LightTexture.h), no engine headers.
 */
namespace moho::lights
{
  struct MeshGlow
  {
    bool valid = false;
    float area = 0.0f;
    float hue[3] = {1.0f, 1.0f, 1.0f}; // colour of the glow that is not team colour, brightest channel = 1
    float teamShare = 0.0f; // 0..1: the part of the glow that is the army colour (the caller multiplies it with the
                            // instance's team colour)
    bool effect = false; // an effect mesh that is a light by itself (nuke fireball, shield impact): its light may reach
                         // further than a unit's
    bool nuke = false;   // the fireball of a strategic missile detonation
  };

  /**
   * `albedo` is required, `specular` may be null (a mesh without a specular map has no glow except the Seraphim albedo
   * rule). The two images may have different sizes; they are compared by normalised texture coordinate.
   */
  MeshGlow AnalyseMeshGlow(const Rgba8Image& albedo, const Rgba8Image* specular, std::string_view shader);

  /**
   * The strength of the light a glow of this size makes: how much light the unit puts on its surroundings,
   * 0..kMaxMeshIntensity.
   */
  constexpr float kMaxMeshIntensity =
    0.85f; // was 0.8: a Seraphim structure with bright panels lit a white halo wider than itself
  constexpr float kMaxNukeMeshIntensity = 1.2f; // the fireball of a nuke is the brightest light there is
  constexpr float kMaxUnitLightRadius = 60.0f;
  constexpr float kMaxEffectLightRadius = 150.0f; // a nuke fireball is tens of units across
  constexpr float kMinMeshGlowArea = 0.002f;
  float MeshLightIntensity(const MeshGlow& glow);

  /**
   * Its radius, from the radius of the unit's bounding sphere: the glow reaches about one and a half body sizes, never
   * less than 2 units.
   */
  float MeshLightRadius(float sphereRadius, float maxRadius = kMaxUnitLightRadius);
} // namespace moho::lights
