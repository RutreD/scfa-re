// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "CarryChoice.h"
#include "platform/PlatformDefines.h"

namespace moho
{
  /**
   * Kinds of `LOBMSG_PeerFeatures` (first payload byte) for a game with carried players: a game's offer, the host's
   * plan, and after launch a link offer of one simulating PC's program for another's {int32 number, text}.
   */
  inline constexpr std::uint8_t kLobbyCarryOffer = 6;
  inline constexpr std::uint8_t kLobbyCarryPlan = 7;
  inline constexpr std::uint8_t kLobbyCarrySignal = 8;
  inline constexpr std::uint8_t kLobbyCarryDatagram = 9; // issue #720: a channel byte, then one datagram of the game

  /**
   * Added in our engine implementation (issue #722, docs/network/CARRIED_PLAYERS_LOBBY.md): what a player's game tells
   * the others in a lobby, once its link to each is up, for the choice of who simulates.
   */
  struct SCarryOffer
  {
    std::uint32_t simSpeedPermille = 0; // game time per real time late in a game, 1000 = real time; 0: not measured
    std::uint32_t uploadKbps = 0;       // 0: not measured
    std::uint16_t port = 0;             // where its simulating program would serve the players it carries
    bool canSimulate = false;           // its game can start a simulating program
    bool relayed = false;               // its lobby links run through a relay: its address there isn't its PC's
    bool overLinks = false;             // its game can send and take a game's datagrams over its lobby links
    bool ownPrograms = false;           // its game knows a plan that carries nobody (ECarryReason::OwnPrograms)
    bool programLinks = false;          // over the lobby links, its simulating program also links to others itself

    bool operator==(const SCarryOffer&) const = default;
  };

  /**
   * One player of a lobby as the host's game knows it for the choice.
   */
  struct SCarryLobbyPlayer
  {
    std::int32_t uid = 0;
    bool announced = false; // its game announced `EPeerFeature::CarriedPlayers` and sent its offer
    SCarryOffer offer;

    bool operator==(const SCarryLobbyPlayer&) const = default;
  };

  /**
   * A simulating player of a plan and the port its program serves at.
   */
  struct SCarryPlanHost
  {
    std::int32_t uid = 0;
    std::uint16_t port = 0;

    bool operator==(const SCarryPlanHost&) const = default;
  };

  /**
   * Added in our engine implementation (issue #722): the host's choice as every game of the lobby holds it. The host's
   * game makes a new one whenever a player comes, goes or tells its speed, and sends it to every player; the game a
   * lobby launches plays by the last one.
   */
  struct SCarryPlan
  {
    std::uint32_t id = 0; // counts up with every plan the host makes
    ECarryReason reason = ECarryReason::ModeOff;
    std::vector<SCarryPlanHost> simulating;     // fastest first; empty in a plain P2P game
    std::vector<SCarryAssignment> carried;      // by uid; empty in a plain P2P game and with OwnPrograms
    std::map<std::int32_t, std::string> tokens; // each player's token for its seat, as far as this game is told
    bool tunnel = false; // issue #720: the PCs reach each other over the lobby's links, not at addresses of their own

    /**
     * Programs beside the games simulate it: the game is not a plain P2P one.
     */
    [[nodiscard]] bool Active() const noexcept
    {
      return !simulating.empty();
    }
    /**
     * Some players are carried.
     */
    [[nodiscard]] bool Carries() const noexcept
    {
      return !carried.empty();
    }
    [[nodiscard]] bool Simulates(std::int32_t uid) const noexcept;
    /**
     * The simulating player that carries `uid`; `uid` itself for a simulating player; 0 for a player not in it.
     */
    [[nodiscard]] std::int32_t HostOf(std::int32_t uid) const noexcept;
    /**
     * Another simulating player than `hostUid`, for a game to go on with when its host ends; 0: none.
     */
    [[nodiscard]] std::int32_t SecondHostOf(std::int32_t uid) const noexcept;
    /**
     * The port `uid`'s program serves at; 0 for a player that doesn't simulate.
     */
    [[nodiscard]] std::uint16_t PortOf(std::int32_t uid) const noexcept;

    bool operator==(const SCarryPlan&) const = default;
  };

  /**
   * The host's plan for `players` (the host's own game among them): `ChooseCarryPlan` over what they announced, with a
   * token for every player from `makeToken`. A player that can't run the simulating program is never chosen to
   * simulate; when that leaves too few, the game is a plain P2P one. A game that carries nobody is one too, unless
   * `rules.ownPrograms` asks for a program on every PC and every PC can do that.
   */
  [[nodiscard]] SCarryPlan MakeCarryPlan(
    std::span<const SCarryLobbyPlayer> players,
    const SCarryRules& rules,
    std::uint32_t id,
    std::string (*makeToken)()
  );

  /**
   * The players whose games keep a game that carries nobody from running in a program on every PC; none: it can.
   */
  [[nodiscard]] std::vector<std::int32_t>
  WithoutOwnProgram(std::span<const SCarryLobbyPlayer> players, const SCarryRules& rules);

  /**
   * Issue #720: `net_CarrySimulateOwnExe` until it is set: 1 where games were played with such a PC simulating.
   */
  inline constexpr std::int32_t kCarrySimulateOwnExeDefault = SCFA_PLATFORM_WINDOWS && sizeof(void*) == 8 ? 1 : 0;
  /**
   * Added in our engine implementation (issue #720): a game with a simulating program offers to simulate; when the
   * program is the game's own exe, only with `net_CarrySimulateOwnExe` (`setting`) on.
   */
  [[nodiscard]] constexpr bool CarryOffersToSimulate(
    const bool hasProgram,
    const bool isOwnExe,
    const std::int32_t setting
  ) noexcept
  {
    return hasProgram && (!isOwnExe || setting != 0);
  }

  /**
   * The payload of an offer message (after the kind byte).
   */
  [[nodiscard]] std::vector<char> WriteCarryOffer(const SCarryOffer& offer);
  [[nodiscard]] bool ReadCarryOffer(const char* payload, std::size_t size, SCarryOffer& out);

  /**
   * The payload of a plan message for player `forUid` (after the kind byte): a simulating player is told every
   * player's token, as its program lets any of them in; a carried player only its own.
   */
  [[nodiscard]] std::vector<char> WriteCarryPlan(const SCarryPlan& plan, std::int32_t forUid);
  [[nodiscard]] bool ReadCarryPlan(const char* payload, std::size_t size, SCarryPlan& out);

  /**
   * One line for the lobby's chat: who simulates and who is carried by whom, or why every PC simulates.
   */
  [[nodiscard]] std::string
  CarryPlanText(const SCarryPlan& plan, std::string (*nameOf)(std::int32_t uid, void* context), void* context);
} // namespace moho
