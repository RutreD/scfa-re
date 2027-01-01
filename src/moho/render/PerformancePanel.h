// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the performance panel's own switches. The engine uses PerformanceHooks.h alone.
// How it is used and measured: https://github.com/Draiget/scfa-re/blob/master/docs/playing/PERFORMANCE_PANEL.md

#include "moho/render/PerformanceHooks.h"

#include <string>

namespace moho::perfpanel
{
  /**
   * The open tab, 0 to 4: Overview, Graphics, CPU, Simulation, Network. It stays chosen while the panel is closed.
   */
  extern int ren_PerformancePanelTab;
  /**
   * True: the large window with tabs, bars and graphs. False: the small one, which covers little of the game.
   */
  extern bool ren_PerformancePanelLarge;

  /**
   * Request one reading for this game. Takes paths like ren_InfoDump and reports the result to the console and log.
   */
  void RequestDump(std::string path);
} // namespace moho::perfpanel
