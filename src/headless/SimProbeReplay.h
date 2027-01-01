// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #779): the recording that the sim-speed probe plays. It holds no commands:
// the map script data/scfa/maps/scfa_probe/scfa_probe_script.lua orders everything, by the settings in the head. The
// game's probe (headless/SimProbe.h) plays it, and so does headless for tools/replays, so nothing here needs the
// engine.

#include <string>
#include <string_view>

namespace scfa::headless
{
  /**
   * The units on the map in each step of the probe.
   */
  inline constexpr int kSimProbeSteps[] = {500, 1500, 3000, 5000, 8000};

  /**
   * The beats that the script needs for all steps, with a margin.
   */
  [[nodiscard]] int PROBE_ReplayBeats();

  /**
   * The bytes of the recording (.scfareplay) with the probe's map at `root`, a folder as the game names it.
   */
  [[nodiscard]] std::string PROBE_Replay(std::string_view root);
} // namespace scfa::headless
