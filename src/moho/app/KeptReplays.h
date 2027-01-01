// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "online/FafServerSession.h"

/**
 * Added in our engine implementation: the player's own copy of each FAF game, a .fafreplay file as FAF's client saves
 * it. The engine sends a FAF game's recording to the launcher instead of a file of its own; the launcher passes it on
 * to FAF's replay service and keeps it here as well, because nothing tells it whether FAF kept the game.
 */
namespace moho::kept
{
  /**
   * What the file's header says of a game beside what its recording holds.
   */
  struct Game
  {
    std::string uid;         ///< FAF's game number, digits only
    std::string login;       ///< the player who recorded it
    std::string featuredMod; ///< FAF's name for it, as "fafdevelop": it chooses the files the replay plays on
    bool whole = true;       ///< false when the launcher stopped reading before the game had closed the recording
    /**
     * The game as FAF's lobby last described it, with its age at the end of the recording (WatchedGame::Get).
     */
    std::optional<scfa::online::FafGame> listed;
  };

  /**
   * @brief Writes `recording` to `<folder>/<uid>-<login>.fafreplay`, packed.
   *
   * - A file that is there stays; the new one is `<uid>-<login> (2).fafreplay`, and so on.
   * - The file has its name only once it is whole.
   *
   * @param recording The bytes the game would write to a .SCFAReplay file.
   * @return The file, or why there is none.
   */
  [[nodiscard]] std::expected<std::filesystem::path, std::string>
  Keep(const std::filesystem::path& folder, const Game& game, std::string_view recording);
} // namespace moho::kept
