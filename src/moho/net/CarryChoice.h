// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace moho
{
  /**
   * Added in our engine implementation (issue #722): what one player's game announced before launch. The values are
   * whole numbers so every player's game works out the same choice from them.
   */
  struct SCarryPlayer
  {
    std::int32_t uid = 0;
    bool hasMode = false; // its engine can play a game in which some players are carried
    // Game time it simulates per real time late in a game, 1000 = real time; 0: not measured.
    std::uint32_t simSpeedPermille = 0;
    std::uint32_t uploadKbps = 0; // 0: not measured
  };

  /**
   * Added in our engine implementation (issue #722): the limits the choice works with.
   */
  struct SCarryRules
  {
    bool enabled = true;                      // the lobby host's switch
    std::uint32_t neededSpeedPermille = 1000; // a PC at least this fast doesn't slow the game down
    // What one carried player's views take from its host's upload: the busiest 10 seconds of an 8-player server game
    // (docs/measurements/SERVER_NETWORK_MEASUREMENTS.md, "Connection a player needs").
    std::uint32_t kbpsPerCarried = 1700;
    /**
     * The share of its upload a host gives to the players it carries: with 70 % a 10 Mbit/s upload carries four.
     */
    std::uint32_t uploadSharePercent = 70;
    std::uint32_t unmeasuredUploadKbps = 0; // what a host that announced no upload is taken to have
    std::size_t minSimulating = 2;          // so a simulating player leaving doesn't end the game
    // A lobby whose links run through a relay: 0 plays a plain P2P game; 1 plays with carried players and sends the
    // game's datagrams over the lobby's links; 2 sends them that way in every lobby (tests).
    int tunnel = 0;
    bool ownPrograms = false; // a game that carries nobody: each PC simulates in a program beside its window
  };

  /**
   * Added in our engine implementation (issue #722): why the choice came out as it did, for the lobby to show.
   */
  enum class ECarryReason : std::uint8_t
  {
    Split,              // some players simulate and carry the others
    ModeOff,            // the lobby host turned the mode off
    PlayerWithoutMode,  // a player's engine doesn't have the mode
    TooFewPlayers,      // fewer than `minSimulating` + 1 players
    EveryoneFastEnough, // nobody would slow the game down
    TooLittleUpload,    // the simulating players' upload can't carry everyone who would be carried
    TooFewCanSimulate,  // a PC that would have to simulate can't (its game has no simulating part)
    LinksRelayed,       // a player's lobby links run through a relay, so no PC can join it by its address
    OwnPrograms,        // nobody is carried: every PC simulates, in a program of its own (net_OwnPrograms)
  };

  /**
   * One carried player and the simulating player whose game sends its orders and builds its view.
   */
  struct SCarryAssignment
  {
    std::int32_t uid = 0;
    std::int32_t hostUid = 0;

    bool operator==(const SCarryAssignment&) const = default;
  };

  struct SCarryChoice
  {
    ECarryReason reason = ECarryReason::ModeOff;
    std::vector<std::int32_t> simulating;  // fastest first; empty in a plain P2P game
    std::vector<SCarryAssignment> carried; // by uid; empty in a plain P2P game
    // Whether the simulating players left have the upload for every carried player when any one of them leaves.
    bool holdsAfterHostLoss = false;

    [[nodiscard]] bool Plain() const noexcept
    {
      return carried.empty();
    }
  };

  /**
   * Added in our engine implementation (issue #722): who simulates and who carries whom. Plain P2P unless every
   * player has the mode and somebody is too slow; then the fast PCs simulate, at least `minSimulating` of them, and
   * each other player goes to the simulating player with the most upload left for it.
   */
  [[nodiscard]] SCarryChoice ChooseCarryPlan(std::span<const SCarryPlayer> players, const SCarryRules& rules);

  /**
   * The reason as the lobby shows it.
   */
  [[nodiscard]] const char* CarryReasonText(ECarryReason reason) noexcept;
} // namespace moho
