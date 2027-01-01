// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "CarryPlan.h"

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class CMatchLobby;
  class SPeer;
  struct CMessage;
  struct SSimulateLaunch;

  /**
   * What a lobby's launch is for this PC.
   */
  enum class ECarryLaunch : std::uint8_t
  {
    Plain,   ///< every PC simulates, as in any P2P game; `why` says so when the players should read it
    Carried, ///< this PC's part of a game with carried players was filled in
    Failed,  ///< the game has carried players and this PC can't take its part: `why`
  };

  /**
   * Added in our engine implementation (issue #722, docs/network/CARRIED_PLAYERS_LOBBY.md): a lobby's part of a game in
   * which only the fastest PCs simulate. Every game tells the others its speed, upload and port once their link is up;
   * the host's game chooses who simulates (`MakeCarryPlan`) whenever that changes and tells every player; the game the
   * lobby launches plays by the last plan. All of it is lobby traffic between games that announced
   * `EPeerFeature::CarriedPlayers`: a lobby with any other player plays a plain P2P game. A game server's lobby has
   * none of it: there the server simulates.
   */
  class CMatchLobbyCarry
  {
  public:
    explicit CMatchLobbyCarry(CMatchLobby& lobby);

    /**
     * A link to `peer` was just established: this game tells it its offer.
     */
    void PeerEstablished(const SPeer& peer);

    /**
     * Takes a peer's `LOBMSG_PeerFeatures` when it is an offer or the host's plan. @return Whether it was one.
     */
    [[nodiscard]] bool Receive(const SPeer& peer, CMessage& message);

    /**
     * Each pull of the lobby: the host's game plans anew when its players or what they told changed.
     */
    void Frame();

    /**
     * At launch, with the lobby's game config: this PC's part in a game with carried players, if it is one.
     */
    [[nodiscard]] ECarryLaunch TakeLaunch(const LuaPlus::LuaObject& config, SSimulateLaunch& out, std::string& why);

    [[nodiscard]] const SCarryPlan& Plan() const noexcept
    {
      return mPlan;
    }

    /**
     * The host's choice in the lobby's game options: on turns the mode on for this lobby, as `net_CarriedPlayers`
     * does for every lobby this PC hosts.
     */
    void SetHostChoice(
      bool on
    ) noexcept
    {
      mHostChoice = on;
    }

    /**
     * The host's game option Crash Protection: every PC simulates in a program of its own, also when nobody is
     * carried.
     */
    void SetHostChoiceOwnPrograms(
      const bool on
    ) noexcept
    {
      mHostChoiceOwnPrograms = on;
    }

    /**
     * The plan as the lobby's script reads it (`CLobby:GetCarryPlan`): `on`, `active`, `text`, `reason`, `overLinks`
     * and `players`, by player id: `simulates` with the ids it `carries`, or `carriedBy`.
     */
    [[nodiscard]] LuaPlus::LuaObject PlanToLua(LuaPlus::LuaState* state) const;

  private:
    [[nodiscard]] bool Hosting() const;
    [[nodiscard]] std::vector<SCarryLobbyPlayer> Players() const;
    void Adopt(SCarryPlan plan);
    [[nodiscard]] std::string NameOf(std::int32_t uid) const;
    [[nodiscard]] std::string AddressOf(std::int32_t uid) const;
    [[nodiscard]] bool LinksRelayed() const;
    void RefreshOwnOffer();
    void TellWithoutProgram();

    CMatchLobby& mLobby;
    bool mOff = false; // a game server's lobby
    SCarryOffer mOwnOffer;
    std::map<std::int32_t, SCarryOffer> mOffers; // by player, as each one's game told this game
    std::vector<SCarryLobbyPlayer> mPlannedFor;  // the host: what the last plan was made from
    bool mPlannedEnabled = false;
    bool mPlannedOwnPrograms = false;
    bool mHostChoice = false;            // the host: the lobby's game option turned the mode on
    bool mHostChoiceOwnPrograms = false; // the host: the game option Crash Protection, as net_OwnPrograms
    bool mPlanned = false;
    /**
     * The host: players whose games can't run the Crash Protection it asked for, since when, and whom it told of.
     */
    std::vector<std::int32_t> mWithoutProgram;
    std::chrono::steady_clock::time_point mWithoutProgramSince{};
    std::vector<std::int32_t> mToldWithoutProgram;
    SCarryPlan mPlan;
    /**
     * Link offers of other PCs' simulating programs that came while this game was still in its lobby: (from,
     * number and text). The game takes them over at its own launch.
     */
    std::vector<std::pair<std::int32_t, std::vector<char>>> mEarlySignals;
    std::chrono::steady_clock::time_point mOfferCheckedAt{}; // when this PC's own offer was last read again
  };
} // namespace moho
