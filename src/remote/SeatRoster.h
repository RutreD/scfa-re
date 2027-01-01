// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "remote/wire/Roster.h"

// Added in our engine implementation, server mode (plan WP11.4): the two seat messages a server game's roster needs,
// shared by the server, the client's network driver and the probe. `Roster`: the session's clients as the server
// knows them, whole, which the client's `CRemoteClientManager` answers the user code's roster questions from. `Chat`:
// one chat message between two clients, through the server (a server client has no peers of its own).

namespace scfa::remote::net
{
  struct ChannelStats;
}

namespace scfa::remote
{
  /**
   * The longest chat payload the server relays; FAF's chat lines are a few hundred bytes.
   */
  inline constexpr std::size_t kMaxChatBytes = 4096;

  /**
   * The `Roster` message (net/GameLinks.h): its kind, then the roster's bits.
   */
  [[nodiscard]] std::vector<std::uint8_t> EncodeRosterMessage(const wire::SRoster& roster);
  /**
   * Empty unless `message` is a whole `Roster`.
   */
  [[nodiscard]] std::optional<wire::SRoster> DecodeRosterMessage(std::span<const std::uint8_t> message);

  /**
   * `SRosterEntry::ping` for a player's connection: whole milliseconds, what changes by less isn't worth a message. A
   * shorter one counts as 1, since 0 says that nothing is measured yet (issue #1478).
   */
  [[nodiscard]] float RosterPing(const net::ChannelStats& stats) noexcept;

  /**
   * The same clients, names, sources, rates, connection and votes; ping and quiet time may differ.
   */
  [[nodiscard]] bool SameBesidesTimes(const wire::SRoster& a, const wire::SRoster& b) noexcept;

  /**
   * What a player is told about another one who fell out of the match, which goes on meanwhile.
   */
  struct SAwayNotice
  {
    enum class EKind : std::uint8_t
    {
      Lost,      ///< `seconds`: how long the seat is kept
      Returning, ///< linked again
      Back,      ///< plays again
      Gone,      ///< out of the match
    };
    std::string name;
    EKind kind = EKind::Lost;
    std::uint32_t seconds = 0;

    [[nodiscard]] bool operator==(const SAwayNotice&) const = default;
  };

  /**
   * The news about the other players in `now`, for one who was told `before`.
   */
  [[nodiscard]] std::vector<SAwayNotice> AwayNotices(const wire::SRoster& before, const wire::SRoster& now);

  /**
   * The `Chat` message: its kind, a varint client index (the addressee from a player, the sender from the server), the
   * payload.
   */
  [[nodiscard]] std::vector<std::uint8_t> EncodeChatMessage(int clientIndex, std::span<const std::uint8_t> payload);
  /**
   * False unless `message` is a whole `Chat` with an index under `wire::SRoster::kMaxEntries` and at most
   * `kMaxChatBytes`.
   */
  [[nodiscard]] bool
  DecodeChatMessage(std::span<const std::uint8_t> message, int& clientIndex, std::span<const std::uint8_t>& payload);

  /**
   * How much chat one player may send through the server: `kBurst` at once, then `kPerSecond`. A player's game sends a
   * line to each addressee, so a line to everyone in a 16-player game is 15 messages.
   */
  class CChatBudget
  {
  public:
    static constexpr double kPerSecond = 40.0;
    static constexpr double kBurst = 80.0;

    /**
     * Takes one message at `nowUs` if the budget has it.
     */
    [[nodiscard]] bool Take(std::uint64_t nowUs) noexcept;

  private:
    double mTokens = kBurst;
    std::uint64_t mLastUs = 0;
    bool mStarted = false;
  };
} // namespace scfa::remote
