// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1113): what the system tells of a display
// (docs/graphics/RESOLUTION_AND_SIZE.md, "Which display counts, and what kind it is").

#include <optional>
#include <string>

#include "scfa/view/ScreenSpaces.h"

namespace scfa::view
{
  /**
   * @brief How the picture gets to the display.
   */
  enum class Connection
  {
    Unknown, // the system does not tell, or it is one that says nothing of the kind, as HDMI
    BuiltIn,
    DisplayPort, // up to the display itself
  };

  /**
   * @brief One display, as its system describes it. What the system does not tell keeps its value here.
   */
  struct DisplayRecord
  {
    std::string name;
    Extent pixels;
    float scale = 1.0f; // the system's own, 1.5 at 150 %
    double rate = 0.0;  // pictures in a second
    /**
     * @brief The size as the display gives it, 0 x 0 too. Nothing when the system has none from the display or made one
     * up.
     */
    std::optional<Extent> millimetres;
    Connection connection = Connection::Unknown;
    bool systemRunsOnTelevision = false;
    bool gameTakesFingers = false;
  };
} // namespace scfa::view
