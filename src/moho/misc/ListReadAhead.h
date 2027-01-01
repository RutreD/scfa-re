// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ui_ListReadAhead`).
//
// The menu lists every map and every mod on the interface's thread: FAF's Lua finds the scenario file of each map (and
// its options and strings, where it has some) and the mod_info.lua of each mod, opens them one after the other and runs
// them. The first time a file is opened after a start of the PC costs far more than any later one, probably for the
// virus scanner: about 5 ms each on Windows 11 with Defender. With hundreds of maps the menu stands still for seconds.
// So when the menu starts, these files are opened once by several threads. They only read, and what they read is thrown
// away: the lists come out the same.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "legacy/containers/Vector.h"

namespace moho
{
  struct SVFSMountPoint;

  /**
   * `ui_ListReadAhead`: 1 (the default) reads the menu's list files ahead.
   */
  extern bool ui_ListReadAhead;

  /**
   * What UI_ReadListFiles has read.
   */
  struct SListFilesRead
  {
    std::size_t files{0};
    std::uint64_t bytes{0};
  };

  /**
   * The mounted folders of the maps and mods: each one's own, or the one that holds them all. Not a whole game folder
   * mounted at `/`, as the original game's own data paths have it.
   */
  [[nodiscard]] std::vector<std::filesystem::path> UI_ListFolders(const fa::vector<SVFSMountPoint>& mountpoints);

  /**
   * Reads the lists' files under the folders with this many threads. One that can't be read isn't counted.
   */
  SListFilesRead UI_ReadListFiles(const std::vector<std::filesystem::path>& folders, std::size_t threads);

  /**
   * The menu starts: reads the lists' files in the background, once in a run of the program. Windows only: elsewhere
   * no scanner stands before a first open, and the mounted folders' names are lowered, which a file system that heeds
   * case doesn't find.
   */
  void UI_StartListReadAhead();
} // namespace moho
