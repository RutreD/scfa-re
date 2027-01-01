// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "remote/wire/BitStream.h"

// Added in our engine implementation, server mode (plan WP11.4): the session's roster as the
// server tells each client, on the reliable stream. A remote client has no peers of its own;
// its client manager (CRemoteClientManager) answers the user code's roster questions
// (SessionGetClients, chat targets, the network stats) from the last roster, which the server
// sends whole whenever it changes.

namespace scfa::remote::wire
{
  struct SRosterEntry
  {
    static constexpr std::size_t kMaxNameBytes = 256;
    static constexpr std::size_t kMaxSources = 32;

    std::uint8_t index = 0;            // the session's client index
    std::string name;                  // nickname
    std::int32_t ownerId = 0;          // the player's id
    std::vector<std::uint8_t> sources; // command sources the client may issue for, ascending
    std::int32_t simRate = 0;          // the speed the client asks for
    float ping = 0.0f;                 // as the server measures it, milliseconds; 0: not measured
    float quiet = 0.0f;                // time since the client was last heard from
    // Seconds the oldest view the server sent this client and hasn't had confirmed has waited (a link that stalls
    // grows it by a second a second). Sent after every entry, where a client from before it stops reading.
    float behind = 0.0f;
    bool connected = true;               // no ejection pending
    std::vector<std::uint8_t> ejectedBy; // the clients asking to eject this one

    /**
     * Whether the player fell out of the match, which goes on and keeps the seat.
     */
    enum class EAway : std::uint8_t
    {
      None,
      Lost,      ///< no link
      Returning, ///< linked again, not playing yet
    };
    EAway away = EAway::None;
    std::uint32_t awaySeconds = 0; // away: how long the seat is still kept. Sent last, like `behind`

    [[nodiscard]] bool operator==(const SRosterEntry& other) const noexcept;
  };

  struct SRoster
  {
    static constexpr std::size_t kMaxEntries = 64;

    std::int32_t localIndex = -1; // the receiving client's own entry (-1: none, an observer of a replay)
    std::vector<SRosterEntry> entries;

    void Encode(BitWriter& writer) const;
    /**
     * Empty when malformed; never reads out of bounds or allocates past the limits.
     */
    [[nodiscard]] static std::optional<SRoster> Decode(BitReader& reader);

    [[nodiscard]] bool operator==(const SRoster& other) const noexcept;
  };
} // namespace scfa::remote::wire
