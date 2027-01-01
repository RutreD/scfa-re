// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Where the wave simulation takes a source: only over water, at the level of the place. Pure functions with the map's
 * lookups passed in, so that the game (STIMap::GetWaterElevationAt, the height field) and the headless lab
 * (tools/watersimlab, `gate`) run the same decision.
 */
namespace moho::water
{
  /**
   * The level of a place with no water, as STIMap's GetWaterElevationAt answers there (moho::kWaterBodyNoWater).
   */
  constexpr float kNoWaterLevel = -10000.0f;

  /**
   * Ground within this of the water level counts as land (the margin of the shader's land test).
   */
  constexpr float kLandMargin = 0.1f;

  /**
   * The water level at (x, z) and whether there is any. A map without water bodies has the one level `seaLevel`
   * everywhere (as before water bodies existed); with them `mapLevelAt(x, z)` is the level of the lake.
   */
  template <class MapLevelAt>
  bool LevelAtPlace(
    const bool hasBodies,
    const float seaLevel,
    MapLevelAt&& mapLevelAt,
    const float x,
    const float z,
    float& level
  )
  {
    if (!hasBodies) {
      level = seaLevel;
      return true;
    }
    const float at = mapLevelAt(x, z);
    if (at == kNoWaterLevel) {
      return false;
    }
    level = at;
    return true;
  }

  /**
   * Whether a source at (x, z) is over water: the place has a level and its ground is below it.
   */
  template <class LevelAt, class GroundAt>
  bool SourceOverWater(
    const float x,
    const float z,
    LevelAt&& levelAt,
    GroundAt&& groundAt
  )
  {
    float level = 0.0f;
    if (!levelAt(x, z, level)) {
      return false;
    }
    return !(groundAt(x, z) > level - kLandMargin);
  }
} // namespace moho::water
