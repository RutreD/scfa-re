// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <expected>
#include <string>
#include <vector>

#include "editor/doc/EdUnits.h"

namespace scfa::editor
{
  /**
   * FAForeverMapEditor's units file (`.scunits`, JsonUtility's dump of its UnitsStorage): each unit's blueprint id,
   * position in FAFME's world units.
   */
  std::string UnitsToScunits(const std::vector<SaveUnit>& units);
  /**
   * A `.scunits` file's units (no names; game positions and Orientation) and their centre; the error otherwise.
   */
  [[nodiscard]] std::expected<void, std::string>
  UnitsFromScunits(const std::string& text, std::vector<SaveUnit>& units, float (&centre)[3]);
  /**
   * Units from another map moved onto this one (`width` x `height`): when one lies off it, all of them move so their
   * centre is the map's (FAFME moves only the ones off the map, which pulls a group apart). True when they moved.
   */
  bool FitUnitsOnMap(std::vector<SaveUnit>& units, const float (&centre)[3], float width, float height);
} // namespace scfa::editor
