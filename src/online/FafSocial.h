// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <set>
#include <string>

#include "online/Json.h"

namespace scfa::online
{
  /**
   * The player's friends and foes by FAF id: as the lobby's `social` message lists them, and as the player changes
   * them, which the lobby does not answer with a new list.
   */
  class FafSocial
  {
  public:
    /**
     * Takes the lists of a `social` message; one that it leaves out stays as it was.
     */
    void Read(const JsonNode& message);
    /**
     * The player with that id becomes a friend, and no foe any more, or is a friend no longer.
     */
    void SetFriend(const std::string& id, bool on);
    /**
     * The player with that id becomes a foe, and no friend any more, or is a foe no longer.
     */
    void SetFoe(const std::string& id, bool on);

    [[nodiscard]] const std::set<std::string>& Friends() const noexcept
    {
      return mFriends;
    }
    [[nodiscard]] const std::set<std::string>& Foes() const noexcept
    {
      return mFoes;
    }
    /**
     * Another number after each change, for what keeps a copy of who is a friend: the launcher's list of games.
     */
    [[nodiscard]] std::uint64_t Revision() const noexcept
    {
      return mRevision;
    }

  private:
    std::set<std::string> mFriends;
    std::set<std::string> mFoes;
    std::uint64_t mRevision = 0;
  };
} // namespace scfa::online
