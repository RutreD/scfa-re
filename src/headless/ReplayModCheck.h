// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Added in our engine implementation: a replay's header names each sim mod by uid and by folder, and the game's
// scripts load whatever that folder holds. A folder with another version of the mod plays out of sync from the first
// beats and reads as a desync of the build under test, so headless compares the two before it loads the game.

namespace scfa::headless
{
  /**
   * One sim mod a replay was recorded with, as its header names it.
   */
  struct SReplayMod
  {
    std::string name;
    std::string uid;
    std::string version;
    std::string location; // the mod's folder in the game's file tree
  };

  /**
   * Gives the text of `<location>/mod_info.lua`; false when that folder has none.
   */
  using ModInfoReader = std::function<bool(const std::string& location, std::string& text)>;

  /**
   * The uid a mod_info.lua assigns at its top level, or empty when it assigns none as a quoted string.
   */
  [[nodiscard]] std::string MODCHECK_UidOf(std::string_view modInfo);

  /**
   * One line per mod whose folder is missing or holds another uid than recorded; empty when none does.
   */
  [[nodiscard]] std::string MODCHECK_Differences(const std::vector<SReplayMod>& mods, const ModInfoReader& read);
} // namespace scfa::headless
