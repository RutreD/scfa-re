// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <expected>
#include <string>

#include "editor/doc/EdWater.h"

namespace scfa::editor
{
  /**
   * FAForeverMapEditor's water settings file (`.scmwtr`): Unity's JsonUtility dump of its WaterShader (HasWater,
   * Elevation, ElevationDeep, ElevationAbyss, SurfaceColor {x,y,z}, ColorLerp {x,y}, RefractionScale, FresnelBias,.
   */
  std::string WaterToScmwtr(const WaterState& water);

  /**
   * Reads a `.scmwtr` into `water` (every field it has, the levels and texture names included); the error otherwise.
   */
  [[nodiscard]] std::expected<void, std::string> WaterFromScmwtr(const std::string& text, WaterState& water);

  /**
   * The water-motion presets (FAF Studio's): the normal maps' repeat and movement, the rest of the water kept.
   */
  inline constexpr int kWaterMotionPresetCount = 4;
  [[nodiscard]] const char* WaterMotionPresetName(int preset);
  /**
   * 0 the engine's own (CWaterShaderProperties' defaults), 1 a calm lake (a quarter of the movement), 2
   * choppy (two and a half times, finer ripples), 3 an ocean swell (larger, slower waves).
   */
  void ApplyWaterMotionPreset(WaterNumbers& water, int preset);
} // namespace scfa::editor
