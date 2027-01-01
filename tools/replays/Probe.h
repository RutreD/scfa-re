// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/940

#include "Files.h"

namespace scfa::replays
{
  /**
   * Makes what headless needs to play the probe of the sim-speed model (tools/simspeed/README.md): its recording, and
   * its map in <vault>, a folder of maps and mods as the game reads one. <stock> is the folder of the map SCMP_028.
   */
  void MakeProbe(const fs::path& recording, const fs::path& vault, const fs::path& stock);
} // namespace scfa::replays
