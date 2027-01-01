// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <expected>
#include <string>
#include <vector>

#include "editor/doc/EdSaveFile.h"

namespace scfa::editor
{
  /**
   * What an import of a `.fafmapmarkers` file did.
   */
  struct MarkerImport
  {
    /**
     * The new markers' names, in the file's order.
     */
    std::vector<std::string> names;
    /**
     * Markers of a type the editor doesn't place (weather, effect, objective, auto path node), left out.
     */
    int skipped = 0;
    /**
     * Path-node links made between the new markers.
     */
    int links = 0;
  };

  /**
   * FAForeverMapEditor's marker file (`.fafmapmarkers`, JsonUtility's dump of its ExportMarkers): each marker's type as
   * FAFME's MarkerTypes number, its position in FAFME's world units (x / 10, y / 10, -z / 10).
   */
  std::string MarkersToFafmapmarkers(
    const std::vector<SaveEntry>& markers,
    const std::vector<std::string>& names,
    int mapWidth,
    int mapHeight
  );
  /**
   * Adds a `.fafmapmarkers` file's markers to `markers` under new names (the type's next free one, also clear of
   * `reserved`: the scenario's armies, which a start position is named after), with their links.
   */
  [[nodiscard]] std::expected<void, std::string> MarkersFromFafmapmarkers(
    const std::string& text,
    std::vector<SaveEntry>& markers,
    MarkerImport& result,
    const std::vector<std::string>& reserved = {}
  );

} // namespace scfa::editor
