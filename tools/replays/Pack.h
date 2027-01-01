// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Files.h"

#include <cstdint>
#include <set>
#include <string>

namespace scfa::replays
{
  // The game's data cut down to what headless reads. Every other file stays, empty, under its name: headless never
  // reads a texture, but asks whether some of a mesh exist, and what it hears goes into the checksum of the first beat.

  /**
   * The kinds of files whose bytes headless reads.
   */
  [[nodiscard]] const std::set<std::string>& ContentTypes();
  /**
   * ".lua" of A/B.LUA; "(none)" without one.
   */
  [[nodiscard]] std::string TypeOf(std::string_view name);

  struct Kept
  {
    std::int64_t files = 0;
    std::int64_t bytes = 0;
    std::int64_t emptied = 0;
    std::int64_t emptiedBytes = 0;

    [[nodiscard]] std::string Told() const;
  };

  /**
   * Copies a zip file with its entries in their order, with their names and times.
   */
  Kept PackArchive(const fs::path& from, const fs::path& to, const std::set<std::string>& content);
  /**
   * Copies a folder of loose files, with their times.
   */
  Kept PackTree(const fs::path& from, const fs::path& to, const std::set<std::string>& content);

  /**
   * The game version that lua.nx2 in <folder> says it is of; "" when it says none.
   */
  [[nodiscard]] std::string GameVersionIn(const fs::path& folder);

  /**
   * FAF's init file with the vault in the pack.
   */
  [[nodiscard]] std::string InitOfPack(const std::string& init);
  /**
   * Writes bin/init_ci.lua and fa_path.lua, which FAF's client writes elsewhere, with paths from the pack.
   */
  void WriteInits(const std::string& init, const std::string& gameVersion, const fs::path& pack);
} // namespace scfa::replays
