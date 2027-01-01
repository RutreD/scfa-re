// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1113): the display that the game is seen on.

#include "scfa/view/DisplayKind.h"
#include "scfa/view/DisplayRecord.h"

namespace moho
{
  struct MainDisplay
  {
    scfa::view::DisplayRecord record;
    scfa::view::DisplayJudgement judgement;
  };

  /**
   * @brief The display that most of the main window is on, the primary one before there is a window.
   *
   * Cheap enough for every frame: the system is asked again only when a display, its scale or the window's place
   * changed. What changed is logged.
   */
  [[nodiscard]] const MainDisplay& APP_MainDisplay();
} // namespace moho
