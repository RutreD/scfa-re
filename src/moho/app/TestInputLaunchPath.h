// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/misc/StartupHelpers.h"

namespace moho
{
  /**
   * @brief Starts a requested script with an empty path when no value follows the option.
   */
  template <typename StartScript>
  void StartTestInputFromLaunchArgs(
    const StartScript& startScript
  )
  {
    constexpr auto kTestInputOption = "/testinput";
    if (!CFG_GetArgOption(kTestInputOption, 0, nullptr)) {
      return;
    }

    fa::vector<fa::string> args;
    const bool hasPath = CFG_GetArgOption(kTestInputOption, 1, &args);
    startScript(hasPath ? args.front().c_str() : "");
  }
} // namespace moho
