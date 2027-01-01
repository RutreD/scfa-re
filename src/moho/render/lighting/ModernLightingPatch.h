// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

namespace moho::lighting
{
  /**
   * Added in our engine implementation (`ren_ModernLighting`, docs/graphics/MODERN_LIGHTING.md): the modern lighting of
   * units and ground. FAF's mesh.fx and terrain.fx light in display (gamma) values: the albedo as stored, the sun
   * colour times the map's multiplier, the shadow side filled by tuned ambient terms. The patch lights in linear light
   * instead: the albedo and the map's colours decoded, the sun through a GGX highlight and a Lambert term, the sky from
   * the environment cube (units) or the map's fill and ambient colours (ground), the cube's reflection weighted by an
   * analytic environment response, then exposure, a filmic curve when no HDR pass follows, and the screen's encoding
   * again.
   *
   * The text other patches look for is kept: mesh.fx's PBR() keeps its name and signature (the old body is renamed),
   * terrain.fx's CalculateLighting and PBR() keep every line and get one line before their result, so the shadow
   * filter, the water levels and the dynamic lights patch the result as before; the dynamic lights CalculateLighting
   * adds to its light term are carried into the modern result.
   */
  struct PatchResult
  {
    bool patched = false;
    int sites = 0; // the functions that now light the modern way
    std::string error;
  };

  /**
   * Patches FAF's mesh.fx in `source`: PBR() lights the modern way. Unchanged, with the reason, when an anchor is
   * missing.
   */
  PatchResult PatchMeshLighting(std::string& source);

  /**
   * After PatchMeshLighting: trees, rocks and what else a map places (NormalMappedPS and the far trees'
   * VertexNormalPS_HighFidelity) light the modern way while kPropParameter's x is 1. Unchanged when an anchor is
   * missing.
   */
  PatchResult PatchPropLighting(std::string& source);

  /**
   * Patches FAF's terrain.fx in `source`: CalculateLighting and PBR() light the modern way. Unchanged when an anchor
   * is missing.
   */
  PatchResult PatchTerrainLighting(std::string& source);

  /**
   * The effect parameters the patched effects declare (float4 each); see ModernLighting.cpp for what they hold.
   */
  inline constexpr const char* kLightParameter = "scfaModernLight";
  inline constexpr const char* kLightParameter2 = "scfaModernLight2";
  inline constexpr const char* kSkyParameter = "scfaSkyLight";
  inline constexpr const char* kSunLinearParameter = "scfaSunLinear";
  inline constexpr const char* kFillLinearParameter = "scfaFillLinear";
  inline constexpr const char* kGroundParameter = "scfaGroundLight"; // mesh.fx only
  inline constexpr const char* kPropParameter = "scfaPropLight";     // mesh.fx only, with the three below
  inline constexpr const char* kPropSunParameter = "scfaPropSun";
  inline constexpr const char* kPropUpParameter = "scfaPropUp";
  inline constexpr const char* kPropDownParameter = "scfaPropDown";
} // namespace moho::lighting
