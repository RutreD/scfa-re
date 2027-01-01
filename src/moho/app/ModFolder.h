// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: where a mod or map the game mounts is on this computer, for Share to phone
// (docs/playing/PHONE_SHARE.md) and the files of a LAN game (docs/playing/LAN_FILES.md).

#include <expected>
#include <filesystem>
#include <string>

namespace moho
{
  /**
   * The folder on disk that holds the game's file `file` (/maps/seton/seton_scenario.lua), its name as the disk spells
   * it; or why there is none to give: the file is gone, or it is in an archive.
   */
  [[nodiscard]] std::expected<std::filesystem::path, std::string> FolderOnDisk(const std::string& file);

  /**
   * The folder on disk of the mod mounted at `location` (/mods/hud, as mods.lua gives it), its name as the disk spells
   * it; or why there is none to give: the mod is gone, or it is in an archive.
   */
  [[nodiscard]] std::expected<std::filesystem::path, std::string> ModFolderOnDisk(const std::string& location);
} // namespace moho
