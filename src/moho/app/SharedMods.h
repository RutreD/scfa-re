// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the UI mods the Android app took from a computer's share
// (docs/playing/PHONE_SHARE.md, GameFiles.receiveMods). The app leaves them beside the game's folders, each mod's
// folder and the list of them, as only the engine knows where the player's mods are; the launcher takes them from there
// at its start.

#include <filesystem>
#include <string>
#include <vector>

namespace moho::shared_mods
{
  /**
   * The list beside the mods' folders: a profile file's text (moho/app/ProfileFile.h) with the UI mods alone.
   */
  inline constexpr const char* kListName = "list.json";
  /**
   * What the folder beside `from` is called more, where the player's own folders wait while a new one takes their
   * place. Not in `from`, which the next transfer fills anew.
   */
  inline constexpr const char* kAsideSuffix = ".replaced";

  struct Taken
  {
    /**
     * The list's text; empty when nothing waited.
     */
    std::string list;
    /**
     * The mods' folders where they are now.
     */
    std::vector<std::filesystem::path> folders;
    /**
     * The player's own folders that came back from aside and are theirs still: the game hasn't mounted them yet.
     */
    std::vector<std::filesystem::path> back;
    /**
     * What couldn't be moved, and why.
     */
    std::vector<std::string> problems;
  };

  /**
   * Moves the mods' folders in `from` into `into`, each over one of its name, and removes `from`. One that can't be
   * moved leaves the player's folder of its name as it was. First of all, and also when nothing waits, a folder of the
   * player's that an earlier start left aside comes back.
   */
  [[nodiscard]] Taken Take(const std::filesystem::path& from, const std::filesystem::path& into);
} // namespace moho::shared_mods
