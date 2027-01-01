// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <vector>

// Added in our engine implementation (issue #720): what the players' network and the command intake need from the
// place a player's commands go into the sim's stream.
//
// On the game server that place is a lockstep client of the player's own (remote/ServerClient.h). In a game where
// only some players simulate, a carried player has no client: the simulating player that hosts it puts its commands
// into its own stream under the carried player's source (remote/CarriedSeat.h).

namespace moho
{
  struct CMessage;
}

namespace scfa::remote
{
  /**
   * Which cheat and debug ops the players of a game may send.
   */
  enum class ESeatCheats : std::uint8_t
  {
    Off,
    Units,  // cheats are on: units and props are made, moved and destroyed, and the game goes step by step
    WithLua // the server trusts its players' Lua too: debug commands (SimLua among them) and calls of Lua functions
  };

  class ISeat
  {
  public:
    /**
     * A command from this seat's player. False: refused, as the op isn't allowed or the seat has ended.
     * `beat`, if given: the beat it went in.
     */
    [[nodiscard]] virtual bool ReceiveCommand(moho::CMessage& message, std::int32_t* beat = nullptr) = 0;

    /**
     * Issue #721: false while the player's commands are to wait, as nothing here can put them in.
     */
    [[nodiscard]] virtual bool TakesCommands()
    {
      return true;
    }

    /**
     * Issue #721: a command of this seat's player that didn't go in, refused or dropped: one that has its number.
     */
    virtual void SkipCommand() {}

    /**
     * The player has loaded the game.
     */
    virtual void MarkLoaded() = 0;

    /**
     * The player is out of the game for good.
     */
    virtual void LeaveGame() = 0;

    /**
     * The player's client index in the session, for the roster; below 0: it has none and isn't listed.
     */
    [[nodiscard]] virtual std::int32_t SeatIndex() const = 0;

    /**
     * The command sources the player may issue for, ascending.
     */
    [[nodiscard]] virtual std::vector<std::uint8_t> SeatSources() const = 0;

  protected:
    ~ISeat() = default;
  };
} // namespace scfa::remote
