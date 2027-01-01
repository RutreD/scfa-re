// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (in-game launcher, issue #522): paths for the launcher. Text and paths convert
// only through update/Utf8Path.h (shared with scfa-re-setup, issue #648). Then FAF's client's data folders, where the
// launcher finds its replays and game files.

#include <filesystem>
#include <string>
#include <vector>

#include "update/Utf8Path.h"

namespace moho
{
  /**
   * One of the engine's own folders (USER_GetReplayDir()) as std::filesystem takes it, without a separator at its end.
   * The engine writes those paths with backslashes on every system; on POSIX only the Win32 file calls read them so.
   */
  [[nodiscard]] std::filesystem::path NativeFolder(const std::string& engineFolder);

  /**
   * Makes one of the engine's own folders, and those above it when they are missing. Throws std::runtime_error when the
   * folder can't be made.
   */
  void MakeFolder(const std::string& engineFolder);

  /**
   * On POSIX also the ones the init files' gamedata links into: scfa-launch starts the game with an init file in a
   * folder of its own.
   */
  [[nodiscard]] std::vector<std::filesystem::path> FafDataFolders(const std::vector<std::filesystem::path>& initFiles);
} // namespace moho
