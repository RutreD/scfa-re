// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "legacy/containers/Map.h"
#include "legacy/containers/Vector.h"
#include "moho/command/CmdDefs.h"
#include "moho/sim/IdPool.h"

namespace moho
{
  struct SSTICommandConstantData;
  struct UserCommandIssueHelper;

  /**
   * The session-wide command manager, reached through
   * `CWldSession::mCommandManager`.
   *
   * Everything below the map is the command-id pool; the source byte the
   * recycler stamps ids with follows it, which is how the issue path reaches them.
   */
  struct CommandManager
  {
    /**
     * Stands up an empty manager for one command source: a fresh id pool, the
     * source byte ids get stamped with, and an empty command map.
     */
    explicit CommandManager(std::uint32_t sourceId);

    /**
     * Recycling pool the manager draws command ids from.
     */
    IdPool mIdPool;
    /**
     * Command-source byte; ids whose source matches are recycled locally.
     */
    std::uint8_t mSourceId;

    /**
     * Live commands by id. Entries are owned by the manager.
     */
    fa::map<CmdId, UserCommandIssueHelper*> mCommands;
  };

  /**
   * Returns the live helper for one command id, constructing and inserting one when the manager does not have it yet
   * and marking a reused helper's variable data dirty.
   */
  [[nodiscard]] UserCommandIssueHelper* FindOrCreateCommandIssueHelper(
    CommandManager& commandManager,
    const SSTICommandConstantData& constantData,
    std::uint8_t deleteWhenDue,
    std::int32_t dueSeqNo
  );

  /**
   * Deletes the command-issue helper for each supplied id and recycles the ids
   * that belong to this manager's source byte.
   */
  void DeleteCommandIssueHelpers(CommandManager& commandManager, const fa::vector<CmdId>& commandIds) noexcept;

  /**
   * Added in our engine implementation (issue #275, and server games): the sim published one of this manager's own
   * commands, so its id is in use: never handed out again until the sim lets it go. A session that started over (a
   * rejoin, a game restarted on our servers) would otherwise issue ids from 0 that the sim still holds, and the sim
   * drops each such order.
   */
  void ReservePublishedCommandId(CommandManager& commandManager, CmdId commandId) noexcept;

  /**
   * Advances every command-issue helper to `beat`, then ticks the manager's
   * id-pool recycle history.
   */
  void AdvanceCommandIssueHelpersToBeat(CommandManager& commandManager, std::int32_t beat) noexcept;
} // namespace moho
